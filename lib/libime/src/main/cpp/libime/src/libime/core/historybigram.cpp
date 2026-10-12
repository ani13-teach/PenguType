/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "historybigram.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <ostream>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <fcitx-utils/macros.h>
#include <fcitx-utils/stringutils.h>
#include "constants.h"
#include "datrie.h"
#include "lattice.h"
#include "utils_p.h"
#include "zstdfilter.h"

namespace libime {

namespace {

using WordWithCode = HistoryBigram::WordWithCode;
using WordWithCodeView = HistoryBigram::WordWithCodeView;

constexpr uint32_t historyBinaryFormatMagic = 0x000fc315;
constexpr uint32_t historyBinaryFormatVersion = 0x5;
// Geometrically spaced record-age intervals. Total capacity remains 73856.
constexpr std::array<size_t, 8> historyPoolSizes = {91,   218,  528,   1274,
                                                    3077, 7428, 17935, 43305};
constexpr size_t maxSentenceWords = 256;
constexpr size_t maxSentenceBytes = 16 * 1024;
constexpr size_t maxImportBytes = 64 * 1024 * 1024;
// Text escaping can double payload size; keep its encoded budget separate.
constexpr size_t maxTextImportBytes = 2 * maxImportBytes;
constexpr size_t maxImportWords = 1024 * 1024;
constexpr size_t maxImportRecords = 100000;
constexpr size_t maxCacheEntries = 2048;
constexpr size_t maxCacheKeyBytes = 128 * 1024;
constexpr char bigramSeparator = '\x01';
constexpr char wordCodeSeparator = '\x02';

size_t sentenceBytes(const std::vector<WordWithCode> &sentence) {
    size_t bytes = 0;
    for (const auto &[word, code] : sentence) {
        bytes += word.size() + code.size();
    }
    return bytes;
}

bool validSentence(const std::vector<WordWithCode> &sentence) {
    if (sentence.empty() || sentence.size() > maxImportWords) {
        return false;
    }
    size_t bytes = 0;
    for (const auto &[word, code] : sentence) {
        // Reserved separators cannot be allowed to alias other lookup keys.
        if (word.empty() || word == "<s>" || word == "</s>" ||
            word.find_first_of(std::string_view("\0\x01\x02", 3)) !=
                std::string::npos ||
            code.find_first_of(std::string_view("\0\x01\x02", 3)) !=
                std::string::npos ||
            word.size() > maxSentenceBytes ||
            code.size() > maxSentenceBytes - word.size()) {
            return false;
        }
        const auto itemBytes = word.size() + code.size();
        if (itemBytes > maxImportBytes - bytes) {
            return false;
        }
        bytes += itemBytes;
    }
    return true;
}

struct ImportBudget {
    size_t bytes = 0;
    size_t words = 0;
    size_t records = 0;

    std::string readString(std::istream &in) {
        uint32_t length = 0;
        throw_if_io_fail(unmarshall(in, length));
        // Check before allocation. One extra byte is the word/code separator.
        if (length > maxSentenceBytes + 1 || length > maxImportBytes - bytes) {
            throw std::invalid_argument("History string exceeds budget.");
        }
        bytes += length;
        std::string buffer(length, '\0');
        throw_if_io_fail(in.read(buffer.data(), length));
        return buffer;
    }

    std::vector<WordWithCode> readSentence(std::istream &in) {
        uint32_t count = 0;
        throw_if_io_fail(unmarshall(in, count));
        if (++records > maxImportRecords || count > maxImportWords - words) {
            throw std::invalid_argument("History record exceeds budget.");
        }
        words += count;
        std::vector<WordWithCode> sentence;
        for (uint32_t i = 0; i < count; ++i) {
            auto buffer = readString(in);
            auto separator = buffer.find(wordCodeSeparator);
            if (separator == std::string::npos) {
                sentence.emplace_back(std::move(buffer), "");
            } else {
                sentence.emplace_back(buffer.substr(0, separator),
                                      buffer.substr(separator + 1));
            }
        }
        if (!validSentence(sentence)) {
            throw std::invalid_argument("Invalid history record.");
        }
        return sentence;
    }
};

std::string wordWithCodeToString(WordWithCodeView wordAndCode) {
    std::string s{std::get<0>(wordAndCode)};
    if (s.empty()) {
        return s;
    }
    auto code = std::get<1>(wordAndCode);
    if (!code.empty()) {
        s += wordCodeSeparator;
        s += code;
    }
    return s;
}

std::string bigramWordWithCodeToString(WordWithCodeView prev,
                                       WordWithCodeView cur) {
    std::string s;
    const auto &word1 = std::get<0>(prev);
    const auto &word2 = std::get<0>(cur);
    const auto &code1 = std::get<1>(prev);
    const auto &code2 = std::get<1>(cur);
    const bool hasCode = !code1.empty() || !code2.empty();
    s.reserve(word1.size() + word2.size() + code1.size() + code2.size() + 1 +
              (hasCode ? 2 : 0));
    s += word1;
    s += bigramSeparator;
    s += word2;

    if (hasCode) {
        s += wordCodeSeparator;
        s += code1;
        s += bigramSeparator;
        s += code2;
    }
    return s;
}

struct WeightedTrie {
    using TrieType = DATrie<int32_t>;

public:
    WeightedTrie() = default;

    void clear() { trie_.clear(); }

    const TrieType &trie() const { return trie_; }

    int32_t freq(WordWithCodeView wordAndCode) const {
        // If query with code, the match will be {word, ""} + {word, code}.
        // If query without code, the match will be {word, ""} + {word,
        // separator}.
        TrieType::position_type pos = 0;
        auto result = 0;
        auto v = trie_.traverse(wordAndCode.first, pos);
        if (TrieType::isValid(v)) {
            result += v;
        } else if (TrieType::isNoPath(v)) {
            return 0;
        }
        const char separator[] = {wordCodeSeparator, '\0'};
        v = trie_.traverse(separator, pos);
        if (!TrieType::isNoPath(v)) {
            if (!wordAndCode.second.empty()) {
                v = trie_.traverse(wordAndCode.second, pos);
                if (TrieType::isValid(v)) {
                    result += v;
                }
            } else {
                trie_.foreach(
                    [&result](TrieType::value_type value, size_t len,
                              TrieType::position_type /*pos*/) {
                        if (len == 0) {
                            return true;
                        }
                        result += value;
                        return true;
                    },
                    pos);
            }
        }
        return result;
    }

    int32_t freq(WordWithCodeView prev, WordWithCodeView next) const {
        const char bigramSeparatorString[] = {bigramSeparator, '\0'};
        TrieType::position_type pos = 0;
        auto result = 0;
        auto v =
            trie_.traverse(pos, prev.first, bigramSeparatorString, next.first);
        if (TrieType::isValid(v)) {
            result += v;
        } else if (TrieType::isNoPath(v)) {
            return 0;
        }
        const char separator[] = {wordCodeSeparator, '\0'};
        v = trie_.traverse(separator, pos);
        if (!TrieType::isNoPath(v)) {
            if (!prev.second.empty() && !next.second.empty()) {
                v = trie_.traverse(pos, prev.second, bigramSeparatorString,
                                   next.second);
                if (TrieType::isValid(v)) {
                    result += v;
                }
            } else {
                if (!prev.second.empty()) {
                    v = trie_.traverse(pos, prev.second, bigramSeparatorString);
                    if (TrieType::isNoPath(v)) {
                        return result;
                    }
                }
                if (!next.second.empty()) {
                    trie_.foreach(
                        [this, &result, &next](TrieType::value_type value,
                                               size_t len,
                                               TrieType::position_type pos) {
                            if (len <= next.second.size()) {
                                return true;
                            }
                            std::string codeInTrie;
                            trie().suffix(codeInTrie, len, pos);
                            const auto separatorPos =
                                codeInTrie.find(bigramSeparator);
                            if (separatorPos != std::string::npos &&
                                std::string_view(codeInTrie)
                                        .substr(separatorPos + 1) ==
                                    next.second) {
                                result += value;
                            }
                            return true;
                        },
                        pos);
                } else {
                    trie_.foreach(
                        [&result](TrieType::value_type value, size_t /*len*/,
                                  TrieType::position_type /*pos*/) {
                            result += value;
                            return true;
                        },
                        pos);
                }
            }
        }
        return result;
    }

    void incFreqImpl(const std::string &s, int32_t delta) {
        trie_.update(s.data(), s.size(),
                     [delta](int32_t v) { return v + delta; });
    }

    void incFreq(WordWithCodeView wordAndCode, int32_t delta) {
        incFreqImpl(wordWithCodeToString(wordAndCode), delta);
    }

    void incFreq(WordWithCodeView prev, WordWithCodeView next, int32_t delta) {
        incFreqImpl(bigramWordWithCodeToString(prev, next), delta);
    }

    void decFreqImpl(const std::string &s, int32_t delta) {
        auto v = trie_.exactMatchSearch(s.data(), s.size());
        if (TrieType::isNoValue(v)) {
            return;
        }
        if (v <= delta) {
            trie_.erase(s.data(), s.size());
        } else {
            v -= delta;
            trie_.set(s.data(), s.size(), v);
        }
    }

    void decFreq(WordWithCodeView wordAndCode, int32_t delta) {
        decFreqImpl(wordWithCodeToString(wordAndCode), delta);
    }

    void decFreq(WordWithCodeView prev, WordWithCodeView next, int32_t delta) {
        decFreqImpl(bigramWordWithCodeToString(prev, next), delta);
    }

    void fillPredict(std::unordered_set<std::string> &words,
                     std::string_view word, size_t maxSize) const {
        trie_.foreach(word,
                      [this, &words, maxSize](TrieType::value_type, size_t len,
                                              TrieType::position_type pos) {
                          std::string buf;
                          trie().suffix(buf, len, pos);
                          auto separatorPos = buf.find(wordCodeSeparator);
                          if (separatorPos != std::string::npos) {
                              buf.erase(separatorPos);
                          }
                          // Skip special word.
                          if (buf == "<s>" || buf == "</s>") {
                              return true;
                          }
                          words.emplace(std::move(buf));

                          return maxSize <= 0 || words.size() < maxSize;
                      });
    }

private:
    TrieType trie_;
};

class HistoryBigramPool {
public:
    explicit HistoryBigramPool(size_t maxSize) : maxSize_(maxSize) {}

    const auto &sentences() const { return recent_; }
    size_t realSize() const { return recent_.size(); }
    size_t maxSize() const { return maxSize_; }

    void save(std::ostream &out) const {
        throw_if_io_fail(marshall(out, static_cast<uint32_t>(recent_.size())));
        for (const auto &sentence : recent_ | std::views::reverse) {
            throw_if_io_fail(
                marshall(out, static_cast<uint32_t>(sentence.size())));
            for (const auto &word : sentence) {
                throw_if_io_fail(
                    marshallString(out, wordWithCodeToString(word)));
            }
        }
    }

    void dump(std::ostream &out) const {
        for (const auto &sentence : recent_) {
            const bool withCode =
                std::ranges::any_of(sentence, [](const auto &item) {
                    return !item.second.empty() ||
                           item.first.find('\t') != std::string::npos;
                });
            bool first = true;
            for (const auto &[word, code] : sentence) {
                if (!first) {
                    out << " ";
                }
                first = false;
                out << fcitx::stringutils::escapeForValue(word);
                if (withCode) {
                    out << "\t" << fcitx::stringutils::escapeForValue(code);
                }
            }
            out << '\n';
        }
    }

    void clear() {
        recent_.clear();
        unigram_.clear();
        bigram_.clear();
        supportAll_.clear();
        supportCodes_.clear();
        words_ = bytes_ = 0;
    }

    std::list<std::vector<WordWithCode>>
    add(const std::vector<WordWithCode> &sentence) {
        std::list<std::vector<WordWithCode>> displaced;
        const auto bytes = sentenceBytes(sentence);
        // All callers supply prevalidated, bounded physical records.
        assert(!sentence.empty() && sentence.size() <= maxSentenceWords &&
               bytes <= maxSentenceBytes);
        while (!recent_.empty() && (recent_.size() >= maxSize_ ||
                                    words_ + sentence.size() > wordBudget() ||
                                    bytes_ + bytes > byteBudget())) {
            remove(recent_.back());
            displaced.splice(displaced.end(), recent_,
                             std::prev(recent_.end()));
        }
        for (size_t i = 0; i < sentence.size(); ++i) {
            unigram_.incFreq(sentence[i], 1);
            if (i + 1 < sentence.size()) {
                bigram_.incFreq(sentence[i], sentence[i + 1], 1);
            }
        }
        unigram_.incFreq({"<s>", ""}, 1);
        unigram_.incFreq({"</s>", ""}, 1);
        bigram_.incFreq({"<s>", ""}, sentence.front(), 1);
        bigram_.incFreq(sentence.back(), {"</s>", ""}, 1);
        updateSupport(sentence, 1);
        words_ += sentence.size();
        bytes_ += bytes;
        recent_.push_front(sentence);
        return displaced;
    }

    int32_t unigramFreq(WordWithCodeView word) const {
        return unigram_.freq(word);
    }
    int32_t bigramFreq(WordWithCodeView prev, WordWithCodeView cur) const {
        return bigram_.freq(prev, cur);
    }
    int32_t supportFreq(WordWithCodeView word) const {
        if (word.second.empty()) {
            auto value = supportAll_.exactMatchSearch(word.first);
            return DATrie<int32_t>::isValid(value) ? value : 0;
        }
        // Wildcard records and exact-code records are disjoint per word.
        return supportCodes_.freq(word);
    }
    bool isUnknown(WordWithCodeView word) const {
        return unigramFreq(word) == 0;
    }

    void forget(std::string_view word, std::string_view code) {
        auto iter = recent_.begin();
        while (iter != recent_.end()) {
            if (std::ranges::any_of(*iter, [word, code](const auto &item) {
                    return item.first == word &&
                           (code.empty() || item.second == code);
                })) {
                remove(*iter);
                iter = recent_.erase(iter);
            } else {
                ++iter;
            }
        }
    }

    void fillPredict(std::unordered_set<std::string> &words,
                     std::string_view word, size_t maxSize) const {
        bigram_.fillPredict(words, word, maxSize);
    }

    bool maybeAppendToLatestSentence(const std::vector<WordWithCode> &context,
                                     std::vector<WordWithCode> &sentence) {
        if (recent_.empty() || sentence.empty()) {
            return false;
        }
        auto &latest = recent_.front();
        const auto bytes = sentenceBytes(sentence);
        if (latest.size() < context.size() ||
            latest.size() + sentence.size() > maxSentenceWords ||
            sentenceBytes(latest) + bytes > maxSentenceBytes ||
            words_ + sentence.size() > wordBudget() ||
            bytes_ + bytes > byteBudget() ||
            !std::ranges::equal(
                context,
                std::views::drop(latest, latest.size() - context.size()))) {
            return false;
        }
        // Rebuild only this record's support, not its occurrence counts.
        updateSupport(latest, -1);
        bigram_.decFreq(latest.back(), {"</s>", ""}, 1);
        for (auto &item : sentence) {
            unigram_.incFreq(item, 1);
            bigram_.incFreq(latest.back(), item, 1);
            latest.push_back(std::move(item));
        }
        bigram_.incFreq(latest.back(), {"</s>", ""}, 1);
        updateSupport(latest, 1);
        words_ += sentence.size();
        bytes_ += bytes;
        return true;
    }

private:
    size_t wordBudget() const {
        return std::max(maxSentenceWords, maxSize_ * 8);
    }
    size_t byteBudget() const {
        return std::max(maxSentenceBytes, maxSize_ * 512);
    }

    void updateSupport(const std::vector<WordWithCode> &sentence, int delta) {
        std::unordered_map<std::string, std::unordered_set<std::string>> codes;
        codes["<s>"].insert("");
        codes["</s>"].insert("");
        for (const auto &[word, code] : sentence) {
            codes[word].insert(code);
        }
        for (const auto &[word, values] : codes) {
            if (delta > 0) {
                supportAll_.update(word,
                                   [](int32_t value) { return value + 1; });
            } else {
                auto count = supportAll_.exactMatchSearch(word);
                if (DATrie<int32_t>::isValid(count)) {
                    if (count <= 1) {
                        supportAll_.erase(word);
                    } else {
                        supportAll_.set(word, count - 1);
                    }
                }
            }
            auto update = [this, delta, &word](const std::string &code) {
                if (delta > 0) {
                    supportCodes_.incFreq({word, code}, 1);
                } else {
                    supportCodes_.decFreq({word, code}, 1);
                }
            };
            if (values.contains("")) {
                update("");
            } else {
                for (const auto &code : values) {
                    update(code);
                }
            }
        }
    }

    void remove(const std::vector<WordWithCode> &sentence) {
        for (size_t i = 0; i < sentence.size(); ++i) {
            unigram_.decFreq(sentence[i], 1);
            if (i + 1 < sentence.size()) {
                bigram_.decFreq(sentence[i], sentence[i + 1], 1);
            }
        }
        unigram_.decFreq({"<s>", ""}, 1);
        unigram_.decFreq({"</s>", ""}, 1);
        bigram_.decFreq({"<s>", ""}, sentence.front(), 1);
        bigram_.decFreq(sentence.back(), {"</s>", ""}, 1);
        updateSupport(sentence, -1);
        words_ -= sentence.size();
        bytes_ -= sentenceBytes(sentence);
    }

    const size_t maxSize_;
    size_t words_ = 0;
    size_t bytes_ = 0;
    std::list<std::vector<WordWithCode>> recent_;
    WeightedTrie unigram_;
    WeightedTrie bigram_;
    DATrie<int32_t> supportAll_;
    WeightedTrie supportCodes_;
};

} // namespace

// Each pool approximates a short range of record ages. Budgets can make a
// pool partially filled, so these are retention tiers, not exact timestamps.
class HistoryBigramPrivate {
public:
    HistoryBigramPrivate() {
        pools_.reserve(historyPoolSizes.size());
        double age = 0, normalization = 0;
        for (auto size : historyPoolSizes) {
            pools_.emplace_back(size);
            const double midpoint = age + (size - 1) / 2.0;
            const float weight = std::pow(1.0 + midpoint / 64.0, -1.5);
            poolWeight_.push_back(weight);
            normalization += size * weight;
            age += size;
        }
        for (auto &weight : poolWeight_) {
            weight /= normalization;
        }
    }

    void invalidateCache() const {
        std::lock_guard lock(cacheMutex_);
        cache_.clear();
        cacheBytes_ = 0;
    }

    void populateSentence(std::list<std::vector<WordWithCode>> displaced) {
        for (size_t i = 1; !displaced.empty() && i < pools_.size(); ++i) {
            std::list<std::vector<WordWithCode>> next;
            while (!displaced.empty()) {
                auto evicted = pools_[i].add(displaced.front());
                displaced.pop_front();
                next.splice(next.end(), evicted);
            }
            displaced = std::move(next);
        }
    }

    void addSentence(const std::vector<WordWithCode> &sentence) {
        if (!validSentence(sentence)) {
            return;
        }
        invalidateCache();
        std::vector<WordWithCode> chunk;
        size_t bytes = 0;
        for (const auto &item : sentence) {
            const auto itemBytes = item.first.size() + item.second.size();
            if (!chunk.empty() && (chunk.size() == maxSentenceWords ||
                                   bytes + itemBytes > maxSentenceBytes)) {
                populateSentence(pools_[0].add(chunk));
                chunk.clear();
                bytes = 0;
            }
            chunk.push_back(item);
            bytes += itemBytes;
        }
        if (!chunk.empty()) {
            populateSentence(pools_[0].add(chunk));
        }
        // Physical chunk boundaries deliberately end a context. No copied
        // context tokens, artificial cross-boundary pair, or duplicate counts.
    }

    float cachedFrequency(char kind, WordWithCodeView word,
                          WordWithCodeView next = {"", ""}) const {
        std::string key(1, kind);
        auto append = [&key](std::string_view value) {
            const auto size = static_cast<uint64_t>(value.size());
            key.append(reinterpret_cast<const char *>(&size), sizeof(size));
            key.append(value);
        };
        append(word.first);
        append(word.second);
        if (kind == 'b') {
            append(next.first);
            append(next.second);
        }
        std::lock_guard lock(cacheMutex_);
        if (auto entry = cache_.find(key); entry != cache_.end()) {
            return entry->second;
        }
        float frequency = 0;
        for (size_t i = 0; i < pools_.size(); ++i) {
            const int32_t value = kind == 'b' ? pools_[i].bigramFreq(word, next)
                                  : kind == 's' ? pools_[i].supportFreq(word)
                                                : pools_[i].unigramFreq(word);
            frequency += value * poolWeight_[i];
        }
        if (key.size() <= maxCacheKeyBytes) {
            // A bounded batch cache avoids an extra LRU allocation per query.
            if (cache_.size() >= maxCacheEntries ||
                key.size() > maxCacheKeyBytes - cacheBytes_) {
                cache_.clear();
                cacheBytes_ = 0;
            }
            cacheBytes_ += key.size();
            cache_.emplace(std::move(key), frequency);
        }
        return frequency;
    }

    float unigramFreq(WordWithCodeView word) const {
        return cachedFrequency('u', word);
    }
    float bigramFreq(WordWithCodeView prev, WordWithCodeView cur) const {
        return cachedFrequency('b', prev, cur);
    }
    float supportFreq(WordWithCodeView word) const {
        return cachedFrequency('s', word);
    }

    float unigramSize() const {
        float size = 0;
        for (size_t i = 0; i < pools_.size(); ++i) {
            size += pools_[i].maxSize() * poolWeight_[i];
        }
        return size;
    }

    float unknown_ =
        std::log10(DEFAULT_LANGUAGE_MODEL_UNKNOWN_PROBABILITY_PENALTY);
    bool useOnlyUnigram_ = false;
    std::vector<HistoryBigramPool> pools_;
    std::vector<float> poolWeight_;
    // Frequencies only: mode and unknown penalty do not affect these values.
    // As before, mutation must not run concurrently with history reads.
    mutable std::mutex cacheMutex_;
    mutable std::unordered_map<std::string, float> cache_;
    mutable size_t cacheBytes_ = 0;
};

HistoryBigram::HistoryBigram()
    : d_ptr(std::make_unique<HistoryBigramPrivate>()) {}

FCITX_DEFINE_DEFAULT_DTOR_AND_MOVE(HistoryBigram)

void HistoryBigram::setUnknownPenalty(float unknown) {
    FCITX_D();
    d->unknown_ = unknown;
}

float HistoryBigram::unknownPenalty() const {
    FCITX_D();
    return d->unknown_;
}

void HistoryBigram::setUseOnlyUnigram(bool useOnlyUnigram) {
    FCITX_D();
    d->useOnlyUnigram_ = useOnlyUnigram;
}

bool HistoryBigram::useOnlyUnigram() const {
    FCITX_D();
    return d->useOnlyUnigram_;
}

void HistoryBigram::add(const libime::SentenceResult &sentence) {
    addWithCode(sentence, nullptr);
}

void HistoryBigram::addWithCode(
    const libime::SentenceResult &sentence,
    const ValidationCodeExtractor &validationCodeExtractor) {
    FCITX_D();
    std::vector<WordWithCode> words;
    for (const auto *node : sentence.sentence()) {
        words.emplace_back(node->word(), validationCodeExtractor
                                             ? validationCodeExtractor(node)
                                             : "");
    }
    d->addSentence(words);
}

void HistoryBigram::add(const std::vector<std::string> &sentence) {
    FCITX_D();
    std::vector<WordWithCode> words;
    words.reserve(sentence.size());
    for (const auto &word : sentence) {
        words.emplace_back(word, "");
    }
    d->addSentence(words);
}

void HistoryBigram::addWithCode(
    const std::vector<WordWithCode> &sentenceWithValidationCode) {
    FCITX_D();
    d->addSentence(sentenceWithValidationCode);
}

bool HistoryBigram::isUnknown(std::string_view v) const {
    FCITX_D();
    return std::ranges::all_of(d->pools_, [v](const HistoryBigramPool &pool) {
        return pool.isUnknown({v, ""});
    });
}

float HistoryBigram::score(std::string_view prev, std::string_view cur) const {
    return scoreWithCode({prev, ""}, {cur, ""});
}

float HistoryBigram::scoreWithCode(WordWithCodeView prev,
                                   WordWithCodeView cur) const {
    FCITX_D();
    if (prev.first.empty()) {
        prev.first = "<s>";
    }
    if (cur.first.empty()) {
        cur.first = "<unk>";
    }

    const auto uf1 = d->unigramFreq(cur);
    const float smoothing = d->poolWeight_[0] / 2.0F;
    const float unigram = uf1 / (d->unigramSize() + smoothing);
    float pr;
    if (d->useOnlyUnigram_) {
        // Do not query the previous word or any bigram in frequency-only mode.
        pr = unigram;
    } else {
        const auto uf0 = d->unigramFreq(prev);
        const auto bf = d->bigramFreq(prev, cur);
        const float effectiveRecords = d->supportFreq(prev) / d->poolWeight_[0];
        const float confidence = effectiveRecords / (effectiveRecords + 2.0F);
        // Only damp association evidence. Redistributing the missing weight
        // to unigram would strengthen words with a large occurrence count.
        pr = 0.8F * confidence * bf / (uf0 + smoothing) + 0.2F * unigram;
    }

    pr = std::min<float>(pr, 1.0F);
    if (pr == 0) {
        return d->unknown_;
    }

    return std::log10(pr);
}

void HistoryBigram::load(std::istream &in) {
    FCITX_D();
    uint32_t magic = 0, version = 0;
    throw_if_io_fail(unmarshall(in, magic));
    throw_if_io_fail(unmarshall(in, version));
    if (magic != historyBinaryFormatMagic || version < 1 ||
        version > historyBinaryFormatVersion) {
        throw std::invalid_argument("Invalid history header.");
    }
    // Commit only after the entire input, including its compressed footer,
    // passes validation. Direct HistoryBigram loads are also transactional.
    auto replacement = std::make_unique<HistoryBigramPrivate>();
    replacement->unknown_ = d->unknown_;
    replacement->useOnlyUnigram_ = d->useOnlyUnigram_;
    ImportBudget budget;
    auto read = [&](std::istream &data) {
        if (version == historyBinaryFormatVersion) {
            uint32_t poolCount = 0;
            throw_if_io_fail(unmarshall(data, poolCount));
            if (poolCount != historyPoolSizes.size()) {
                throw std::invalid_argument("Invalid history tier count.");
            }
            for (auto &pool : replacement->pools_) {
                uint32_t count = 0;
                throw_if_io_fail(unmarshall(data, count));
                if (count > pool.maxSize()) {
                    throw std::invalid_argument(
                        "History tier exceeds capacity.");
                }
                for (uint32_t i = 0; i < count; ++i) {
                    auto sentence = budget.readSentence(data);
                    if (sentence.size() > maxSentenceWords ||
                        sentenceBytes(sentence) > maxSentenceBytes ||
                        !pool.add(sentence).empty()) {
                        throw std::invalid_argument(
                            "History tier exceeds budget.");
                    }
                }
            }
        } else {
            const size_t legacyPoolCount = version == 1 ? 2 : 3;
            std::vector<std::vector<std::vector<WordWithCode>>> pools(
                legacyPoolCount);
            for (auto &pool : pools) {
                uint32_t count = 0;
                throw_if_io_fail(unmarshall(data, count));
                if (count > maxImportRecords - budget.records) {
                    throw std::invalid_argument(
                        "Legacy history exceeds capacity.");
                }
                for (uint32_t i = 0; i < count; ++i) {
                    pool.push_back(budget.readSentence(data));
                }
            }
            // Binary pool order is recent->old; each pool stores old->recent.
            for (const auto &pool : pools | std::views::reverse) {
                for (const auto &sentence : pool) {
                    replacement->addSentence(sentence);
                }
            }
        }
        if (data.peek() != std::char_traits<char>::eof()) {
            throw std::invalid_argument("Unexpected history trailing data.");
        }
        if (data.bad()) {
            throw std::invalid_argument("Failed to read history.");
        }
    };
    if (version <= 2) {
        read(in);
    } else {
        readZSTDCompressed(in, read, maxImportBytes);
    }
    d_ptr = std::move(replacement);
}

void HistoryBigram::loadText(std::istream &in) {
    FCITX_D();
    auto replacement = std::make_unique<HistoryBigramPrivate>();
    replacement->unknown_ = d->unknown_;
    replacement->useOnlyUnigram_ = d->useOnlyUnigram_;
    std::vector<std::vector<WordWithCode>> records;
    size_t bytes = 0, payloadBytes = 0, words = 0, lines = 0;
    for (;;) {
        std::string line;
        char ch;
        bool received = false;
        while (in.get(ch)) {
            received = true;
            if (++bytes > maxTextImportBytes ||
                line.size() >= maxSentenceBytes * 8) {
                throw std::invalid_argument("Text history exceeds budget.");
            }
            if (ch == '\n') {
                break;
            }
            line.push_back(ch);
        }
        if (in.bad() || (in.fail() && !in.eof())) {
            throw std::invalid_argument("Failed to read text history.");
        }
        if (!received) {
            break;
        }
        if (++lines > maxImportRecords) {
            throw std::invalid_argument("Text history has too many records.");
        }
        std::string_view view(line);
        std::vector<WordWithCode> sentence;
        while (!view.empty()) {
            std::string word, code;
            auto consumed = fcitx::stringutils::consumeMaybeEscapedValue(
                view, FCITX_WHITESPACE, &word);
            if (consumed.empty()) {
                break;
            }
            if (!view.empty() && view.front() == '\t') {
                // The tab is structural. An empty code is valid and must not
                // consume the next word after a space (or CRLF terminator).
                view.remove_prefix(1);
                if (!view.empty() &&
                    std::string_view(FCITX_WHITESPACE).find(view.front()) ==
                        std::string_view::npos) {
                    fcitx::stringutils::consumeMaybeEscapedValue(
                        view, FCITX_WHITESPACE, &code);
                }
            } else if (auto separator = word.find('\t');
                       separator != std::string::npos) {
                // Compatibility with old escaped word\tcode tokens.
                code = word.substr(separator + 1);
                word.resize(separator);
            }
            sentence.emplace_back(std::move(word), std::move(code));
        }
        if (sentence.size() > maxImportWords - words) {
            throw std::invalid_argument("Text history has too many words.");
        }
        words += sentence.size();
        const auto payload = sentenceBytes(sentence);
        if (payload > maxImportBytes - payloadBytes) {
            throw std::invalid_argument("Text history payload exceeds budget.");
        }
        payloadBytes += payload;
        if (validSentence(sentence)) {
            records.push_back(std::move(sentence));
        }
    }
    // Text dumps have globally recent->old order, unlike binary pool records.
    for (const auto &sentence : records | std::views::reverse) {
        replacement->addSentence(sentence);
    }
    d_ptr = std::move(replacement);
}

void HistoryBigram::save(std::ostream &out) {
    FCITX_D();
    throw_if_io_fail(marshall(out, historyBinaryFormatMagic));
    throw_if_io_fail(marshall(out, historyBinaryFormatVersion));
    writeZSTDCompressed(out, [d](std::ostream &data) {
        throw_if_io_fail(
            marshall(data, static_cast<uint32_t>(d->pools_.size())));
        for (const auto &pool : d->pools_) {
            pool.save(data);
        }
    });
    throw_if_io_fail(out);
}

void HistoryBigram::dump(std::ostream &out) {
    FCITX_D();
    std::ranges::for_each(d->pools_,
                          [&out](const auto &pool) { pool.dump(out); });
}

void HistoryBigram::clear() {
    FCITX_D();
    d->invalidateCache();
    std::ranges::for_each(d->pools_, std::mem_fn(&HistoryBigramPool::clear));
}

void HistoryBigram::forget(std::string_view word) { forget(word, ""); }

void HistoryBigram::forget(std::string_view word, std::string_view code) {
    FCITX_D();
    d->invalidateCache();
    std::ranges::for_each(
        d->pools_, [word, code](auto &pool) { pool.forget(word, code); });
}

void HistoryBigram::fillPredict(std::unordered_set<std::string> &words,
                                const std::vector<std::string> &sentence,
                                size_t maxSize) const {
    FCITX_D();
    if (maxSize > 0 && words.size() >= maxSize) {
        return;
    }
    std::string lookup;
    if (!sentence.empty()) {
        lookup = sentence.back();
    } else {
        lookup = "<s>";
    }
    lookup += bigramSeparator;
    for (const auto &pool : d->pools_) {
        if (maxSize > 0 && words.size() >= maxSize) {
            break;
        }
        pool.fillPredict(words, lookup, maxSize);
    }
}

bool HistoryBigram::containsBigram(std::string_view prev,
                                   std::string_view cur) const {
    FCITX_D();
    return std::ranges::any_of(
        d->pools_, [&prev, &cur](const HistoryBigramPool &pool) {
            return pool.bigramFreq({prev, ""}, {cur, ""}) > 0;
        });
}

float HistoryBigram::unigramFrequency(WordWithCodeView word) const {
    FCITX_D();
    return d->unigramFreq(word);
}

float HistoryBigram::recordFrequency(WordWithCodeView word) const {
    FCITX_D();
    return d->supportFreq(word);
}

float HistoryBigram::bigramFrequency(WordWithCodeView prev,
                                     WordWithCodeView cur) const {
    FCITX_D();
    return d->bigramFreq(prev, cur);
}

int32_t HistoryBigram::rawUnigramFrequency(WordWithCodeView word) const {
    FCITX_D();
    int32_t freq = 0;
    for (const auto &pool : d->pools_) {
        freq += pool.unigramFreq(word);
    }
    return freq;
}

int32_t HistoryBigram::rawBigramFrequency(WordWithCodeView prev,
                                          WordWithCodeView cur) const {
    FCITX_D();
    int32_t freq = 0;
    for (const auto &pool : d->pools_) {
        freq += pool.bigramFreq(prev, cur);
    }
    return freq;
}

float HistoryBigram::score(const WordNode *prev, const WordNode *cur) const {
    return scoreWithCode(prev, cur, nullptr);
}

float HistoryBigram::scoreWithCode(
    const WordNode *prev, const WordNode *cur,
    const ValidationCodeExtractor &extractor) const {
    return scoreWithCode(
        {prev ? prev->word() : "", extractor && prev ? extractor(prev) : ""},
        {cur ? cur->word() : "", extractor && cur ? extractor(cur) : ""});
}

void HistoryBigram::addWithContext(const std::vector<WordWithCode> &context,
                                   std::vector<WordWithCode> newSentence) {
    FCITX_D();
    if (!validSentence(newSentence)) {
        return;
    }
    d->invalidateCache();
    if (context.empty() ||
        !d->pools_[0].maybeAppendToLatestSentence(context, newSentence)) {
        d->addSentence(newSentence);
    }
}

} // namespace libime
