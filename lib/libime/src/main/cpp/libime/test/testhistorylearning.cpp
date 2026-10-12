/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <fcitx-utils/log.h>
#include "libime/core/historybigram.h"
#include "../src/libime/core/utils_p.h"
#include "../src/libime/core/zstdfilter.h"

namespace {
using libime::HistoryBigram;
using Word = HistoryBigram::WordWithCode;
using View = HistoryBigram::WordWithCodeView;
using Record = std::vector<Word>;
using Pools = std::vector<std::vector<Record>>;
constexpr std::array<size_t, 8> capacities{91,   218,  528,   1274,
                                           3077, 7428, 17935, 43305};
constexpr size_t totalCapacity = 73856;

void near(float actual, float expected, float tolerance = 1e-6F) {
    FCITX_ASSERT(std::abs(actual - expected) <= tolerance)
        << actual << " != " << expected;
}

std::array<float, 8> weights() {
    std::array<float, 8> result{};
    double age = 0, normalization = 0;
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] =
            std::pow(1.0 + (age + (capacities[i] - 1) / 2.0) / 64, -1.5);
        normalization += capacities[i] * result[i];
        age += capacities[i];
    }
    for (auto &value : result) {
        value /= normalization;
    }
    return result;
}

std::string dump(HistoryBigram &history) {
    std::ostringstream out;
    history.dump(out);
    return out.str();
}
std::string save(HistoryBigram &history) {
    std::ostringstream out;
    history.save(out);
    return out.str();
}
void load(HistoryBigram &history, const std::string &data, bool text = false) {
    std::istringstream in(data);
    if (text) {
        history.loadText(in);
    } else {
        history.load(in);
    }
}

template <typename Writer>
std::string binary(uint32_t version, const Writer &writer) {
    std::ostringstream out;
    libime::marshall(out, uint32_t{0xfc315});
    libime::marshall(out, version);
    if (version <= 2) {
        writer(out);
    } else {
        libime::writeZSTDCompressed(out, writer);
    }
    return out.str();
}

std::string fixture(uint32_t version, const Pools &pools) {
    return binary(version, [&](std::ostream &out) {
        if (version == 5) {
            libime::marshall(out, uint32_t(pools.size()));
        }
        // On disk: recent pools first, but old records first inside a pool.
        for (const auto &pool : pools) {
            libime::marshall(out, uint32_t(pool.size()));
            for (const auto &record : pool) {
                libime::marshall(out, uint32_t(record.size()));
                for (const auto &[word, code] : record) {
                    libime::marshallString(
                        out, word + (code.empty() ? "" : "\x02" + code));
                }
            }
        }
    });
}

void sameRoundTrip(HistoryBigram &history, View prev, View cur) {
    const auto before = dump(history);
    const auto score = history.scoreWithCode(prev, cur);
    const auto support = history.recordFrequency(cur);
    const auto bytes = save(history);
    std::istringstream header(bytes);
    uint32_t magic = 0, version = 0;
    libime::unmarshall(header, magic);
    libime::unmarshall(header, version);
    FCITX_ASSERT(magic == 0xfc315 && version == 5);
    HistoryBigram restored;
    load(restored, bytes);
    FCITX_ASSERT(dump(restored) == before);
    near(restored.scoreWithCode(prev, cur), score);
    near(restored.recordFrequency(cur), support);
    near(restored.unigramFrequency(cur), history.unigramFrequency(cur));
    near(restored.bigramFrequency(prev, cur),
         history.bigramFrequency(prev, cur));
}

void testLegacyMigration() {
    for (uint32_t version : {1U, 2U, 3U, 4U}) {
        Pools pools(version == 1 ? 2 : 3);
        std::string expected;
        for (size_t p = 0; p < pools.size(); ++p) {
            for (int r = 0; r < 2; ++r) {
                const auto word =
                    "pool" + std::to_string(p) + "record" + std::to_string(r);
                pools[p].push_back(
                    {{word, version == 4 ? "code" : ""}, {"common", ""}});
            }
            for (int r = 1; r >= 0; --r) {
                expected += pools[p][r][0].first;
                expected += version == 4 ? "\tcode common\t\n" : " common\n";
            }
        }
        HistoryBigram history;
        load(history, fixture(version, pools));
        FCITX_ASSERT(dump(history) == expected);
        FCITX_ASSERT(history.rawUnigramFrequency(
                         {pools.front().back()[0].first, ""}) == 1);
        FCITX_ASSERT(history.rawUnigramFrequency(
                         {pools.back().front()[0].first, ""}) == 1);
        FCITX_ASSERT(history.rawUnigramFrequency({"common", ""}) ==
                     int(pools.size() * 2));
        if (version == 4) {
            FCITX_ASSERT(
                history.rawUnigramFrequency({"pool0record1", "code"}) == 1);
            FCITX_ASSERT(
                history.rawUnigramFrequency({"pool0record1", "wrong"}) == 0);
        }
        sameRoundTrip(history, {"pool0record1", ""}, {"common", ""});
        HistoryBigram text;
        load(text, expected, true);
        FCITX_ASSERT(dump(text) == expected);
        near(text.score("pool0record1", "common"),
             history.score("pool0record1", "common"));
    }
}

void testTierSmoothing() {
    const auto w = weights();
    double sum = 0;
    for (size_t i = 0; i < w.size(); ++i) {
        sum += capacities[i] * w[i];
    }
    FCITX_ASSERT(std::abs(sum - 1.0) < 1e-5);
    HistoryBigram history;
    history.add({"marker"});
    size_t tier = 0, boundary = capacities[0];
    float previousProbability = 0;
    for (size_t age = 0; age <= 837; ++age) {
        const auto before = history.unigramFrequency({"marker", ""});
        const float probability = std::pow(10.0F, history.score("", "marker"));
        if (age == boundary) {
            ++tier;
            boundary += capacities[tier];
            FCITX_ASSERT(w[tier - 1] / before <= 4.0F);
            FCITX_ASSERT(previousProbability / probability <= 4.0F);
        }
        previousProbability = probability;
        near(before, w[tier], 1e-9F);
        if (age < 837) {
            history.add({"filler"});
        }
    }
    // Exercise exact total retention with a v5 fixture, not another 100k-add
    // loop.
    Pools full(8);
    size_t serial = 0;
    for (size_t i = 0; i < full.size(); ++i) {
        for (size_t r = 0; r < capacities[i]; ++r) {
            full[i].push_back(
                {{i == 7 && r == 0 ? "oldest"
                                   : "item" + std::to_string(serial++),
                  ""}});
        }
    }
    load(history, fixture(5, full));
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) ==
                 int(totalCapacity));
    near(history.unigramFrequency({"<s>", ""}), 1.0F, 1e-5F);
    sameRoundTrip(history, {"", ""}, {"oldest", ""});
    history.add({"newest"});
    FCITX_ASSERT(history.rawUnigramFrequency({"oldest", ""}) == 0);
    FCITX_ASSERT(history.rawUnigramFrequency({"newest", ""}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) ==
                 int(totalCapacity));
}

void checkFormula(HistoryBigram &history, View prev, View cur) {
    const float w0 = weights()[0];
    const float u = history.unigramFrequency(cur) / (1.0F + w0 / 2);
    const float b = history.bigramFrequency(prev, cur) /
                    (history.unigramFrequency(prev) + w0 / 2);
    const float n = history.recordFrequency(prev) / w0;
    const float p = std::pow(10.0F, history.scoreWithCode(prev, cur));
    near(p, 0.8F * n / (n + 2) * b + 0.2F * u, 1e-5F);
    FCITX_ASSERT(p <= 0.8F * b + 0.2F * u + 1e-5F);
    history.setUseOnlyUnigram(true);
    near(std::pow(10.0F, history.scoreWithCode(prev, cur)), u, 1e-5F);
    history.setUseOnlyUnigram(false);
}

void testRecordSupport() {
    const float w0 = weights()[0];
    HistoryBigram history;
    history.setUnknownPenalty(-7.0F);
    FCITX_ASSERT(history.score("", "missing") == -7.0F);
    FCITX_ASSERT(history.score("", "") == -7.0F);
    history.add(std::vector<std::string>(32, "repeat"));
    FCITX_ASSERT(history.rawUnigramFrequency({"repeat", ""}) == 32);
    FCITX_ASSERT(history.rawBigramFrequency({"repeat", ""}, {"repeat", ""}) ==
                 31);
    near(history.unigramFrequency({"repeat", ""}), 32 * w0);
    near(history.recordFrequency({"repeat", ""}), w0);
    checkFormula(history, {"repeat", ""}, {"repeat", ""});
    history.add({"repeat", "repeat"});
    near(history.recordFrequency({"repeat", ""}), 2 * w0);
    checkFormula(history, {"repeat", ""}, {"repeat", ""});
    history.clear();
    history.addWithCode({{"word", "a"}, {"word", "b"}});
    for (const auto *code : {"", "a", "b"}) {
        near(history.recordFrequency({"word", code}), w0);
    }
    near(history.recordFrequency({"word", "c"}), 0);
    history.addWithContext({{"word", "b"}}, {{"word", "c"}});
    near(history.recordFrequency({"word", "c"}), w0);
    near(history.recordFrequency({"word", ""}), w0);
    history.addWithContext({{"word", "c"}}, {{"word", ""}});
    for (const auto *code : {"", "a", "b", "c", "arbitrary"}) {
        near(history.recordFrequency({"word", code}), w0);
    }
    FCITX_ASSERT(history.rawUnigramFrequency({"word", ""}) == 4);
    FCITX_ASSERT(history.rawUnigramFrequency({"word", "a"}) == 2);
    history.forget("word", "b"); // Exact code forget removes the entire record.
    FCITX_ASSERT(dump(history).empty());
    near(history.recordFrequency({"word", "a"}), 0);
    history.addWithCode({{"word", ""}, {"word", "a"}, {"other", ""}});
    near(history.recordFrequency({"word", "a"}), w0);
    history.addWithCode({{"word", "a"}, {"other", ""}});
    near(history.recordFrequency({"word", "a"}), 2 * w0);
    checkFormula(history, {"word", "a"}, {"other", ""});
    history.clear();
    near(history.recordFrequency({"word", ""}), 0);
    history.setUseOnlyUnigram(true);
    FCITX_ASSERT(history.score("ignored", "") == -7.0F);
}

void expectFirstTier(HistoryBigram &history, View prev, View cur, int unigram,
                     int bigram, int support) {
    const float w0 = weights()[0];
    // Each call warms all three independent cache kinds.
    near(history.unigramFrequency(cur), unigram * w0);
    near(history.bigramFrequency(prev, cur), bigram * w0);
    near(history.recordFrequency(cur), support * w0);
}

void testFrequencyCache() {
    HistoryBigram history;
    const View p{"p", "a"}, q{"q", "b"};
    expectFirstTier(history, p, q, 0, 0, 0);
    history.addWithCode({{"p", "a"}, {"q", "b"}});
    expectFirstTier(history, p, q, 1, 1, 1);
    history.addWithCode({{"p", "a"}, {"q", "b"}});
    expectFirstTier(history, p, q, 2, 2, 2);
    history.addWithContext({{"q", "b"}}, {{"p", "a"}, {"q", "b"}});
    expectFirstTier(history, p, q, 3, 3, 2);
    history.forget("p", "a");
    expectFirstTier(history, p, q, 0, 0, 0);
    history.addWithCode({{"p", "a"}, {"q", "b"}});
    expectFirstTier(history, p, q, 1, 1, 1);
    const auto saved = save(history);
    history.clear();
    expectFirstTier(history, p, q, 0, 0, 0);
    load(history, saved);
    expectFirstTier(history, p, q, 1, 1, 1);
    load(history, "p\ta q\tb\np\ta q\tb\n", true);
    expectFirstTier(history, p, q, 2, 2, 2);
    history.clear();
    history.addWithCode({{"ab", "c"}, {"x", "yz"}});
    history.addWithCode({{"a", "bc"}, {"xy", "z"}});
    history.addWithCode(
        {{"a", "bc"}, {"xy", "z"}}); // Unequal counts expose key aliases.
    history.addWithCode({{"ab", "d"}, {"x", "y"}});
    expectFirstTier(history, {"ab", "c"}, {"x", "yz"}, 1, 1, 1);
    expectFirstTier(history, {"a", "bc"}, {"xy", "z"}, 2, 2, 2);
    expectFirstTier(history, {"ab", "d"}, {"x", "y"}, 1, 1, 1);
    expectFirstTier(history, {"ab", "d"}, {"x", "yz"}, 1, 0, 1);
    expectFirstTier(history, {"ab", "c"}, {"x", "y"}, 1, 0, 1);
    near(history.unigramFrequency({"ab", ""}), 2 * weights()[0]);
    near(history.unigramFrequency({"ab", "bc"}), 0);
    std::string mutableWord = "ab";
    near(history.recordFrequency({mutableWord, "c"}), weights()[0]);
    mutableWord = "a";
    near(history.recordFrequency({mutableWord, "c"}), 0);
    for (int i = 0; i < 2300; ++i) {
        const auto key = "absent" + std::to_string(i);
        expectFirstTier(history, {key, "a"}, {key, "b"}, 0, 0, 0);
    }
    expectFirstTier(history, {"ab", "c"}, {"x", "yz"}, 1, 1, 1);
    expectFirstTier(history, {"a", "bc"}, {"xy", "z"}, 2, 2, 2);
}

size_t boundedLines(HistoryBigram &history) {
    std::istringstream in(dump(history));
    std::string line;
    size_t lines = 0;
    while (std::getline(in, line)) {
        FCITX_ASSERT(!line.empty());
        FCITX_ASSERT(1 + std::count(line.begin(), line.end(), ' ') <= 256);
        ++lines;
    }
    return lines;
}

void testChunkingAndRejection() {
    HistoryBigram history;
    Record words;
    for (int i = 0; i < 257; ++i) {
        words.emplace_back("w" + std::to_string(i), "");
    }
    history.addWithCode(words);
    FCITX_ASSERT(boundedLines(history) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == 2);
    for (const auto &word : words) {
        FCITX_ASSERT(history.rawUnigramFrequency(word) == 1);
    }
    FCITX_ASSERT(history.rawBigramFrequency({"w255", ""}, {"w256", ""}) == 0);
    FCITX_ASSERT(history.rawBigramFrequency({"<s>", ""}, {"w256", ""}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"w255", ""}, {"</s>", ""}) == 1);
    sameRoundTrip(history, {"w0", ""}, {"w1", ""});
    HistoryBigram contextFallback;
    contextFallback.add({"context"});
    contextFallback.addWithContext({{"context", ""}}, words);
    FCITX_ASSERT(boundedLines(contextFallback) == 3);
    FCITX_ASSERT(contextFallback.rawUnigramFrequency({"context", ""}) == 1);
    FCITX_ASSERT(
        contextFallback.rawBigramFrequency({"context", ""}, {"w0", ""}) == 0);
    FCITX_ASSERT(
        contextFallback.rawBigramFrequency({"w255", ""}, {"w256", ""}) == 0);
    HistoryBigram appending;
    appending.add({"unit"});
    for (int i = 1; i < 4097; ++i) {
        appending.addWithContext({{"unit", ""}}, {{"unit", ""}});
    }
    FCITX_ASSERT(boundedLines(appending) >= 17);
    FCITX_ASSERT(appending.rawUnigramFrequency({"unit", ""}) <= 4097);
    FCITX_ASSERT(appending.unigramFrequency({"unit", ""}) <=
                 4097 * weights()[0] + 1e-5F);
    // Three 256-word records exceed the first tier's 728-word budget.
    HistoryBigram budget;
    for (const auto *word : {"old", "middle", "new"}) {
        budget.add(std::vector<std::string>(256, word));
    }
    near(budget.recordFrequency({"old", ""}), weights()[1]);
    near(budget.recordFrequency({"new", ""}), weights()[0]);
    history.clear();
    const std::string large(8192, 'L');
    history.addWithCode({{large, ""}, {large, ""}, {"tail", ""}});
    FCITX_ASSERT(boundedLines(history) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({large, ""}) == 2);
    FCITX_ASSERT(history.rawBigramFrequency({large, ""}, {"tail", ""}) == 0);
    HistoryBigram payloadAppend;
    payloadAppend.addWithCode({{large, large}}); // Word+code exactly 16 KiB.
    payloadAppend.addWithContext({{large, large}}, {{"next", ""}});
    FCITX_ASSERT(boundedLines(payloadAppend) == 2);
    FCITX_ASSERT(payloadAppend.rawUnigramFrequency({large, large}) == 1);
    FCITX_ASSERT(
        payloadAppend.rawBigramFrequency({large, large}, {"next", ""}) == 0);
    const auto before = dump(history);
    const auto score = history.score("", "tail");
    std::vector<Word> invalid{{"", ""},
                              {"<s>", ""},
                              {"</s>", ""},
                              {std::string(16385, 'x'), ""},
                              {"x", std::string(16384, 'c')}};
    for (char ch : {'\0', '\x01', '\x02'}) {
        invalid.emplace_back(std::string("bad") + ch, "");
        invalid.emplace_back("bad", std::string("code") + ch);
    }
    for (const auto &bad : invalid) {
        auto submission = words;
        submission.push_back(bad); // Invalid at the end.
        history.addWithCode(submission);
        FCITX_ASSERT(dump(history) == before);
        history.addWithContext({{"tail", ""}}, submission);
        FCITX_ASSERT(dump(history) == before);
        near(history.score("", "tail"), score);
    }
}

void testEscapedTextRoundTrip() {
    HistoryBigram history;
    history.addWithCode({{"space word", "code space"},
                         {"tab\tword", ""},
                         {"newline\nword", "code\tline\nnext"},
                         {"quote\"word", "\\code"}});
    const auto encoded = dump(history);
    HistoryBigram text;
    load(text, encoded, true);
    FCITX_ASSERT(dump(text) == encoded);
    FCITX_ASSERT(text.rawUnigramFrequency({"tab\tword", ""}) == 1);
    FCITX_ASSERT(
        text.rawUnigramFrequency({"newline\nword", "code\tline\nnext"}) == 1);
    history.clear();
    history.add(
        {"tab\tword"}); // No nonempty code: dump must still be unambiguous.
    load(text, dump(history), true);
    FCITX_ASSERT(dump(text) == dump(history));
    load(text, "\"legacy\\tcode\"\n", true);
    FCITX_ASSERT(text.rawUnigramFrequency({"legacy", "code"}) == 1);

    // A valid payload at every tier's byte budget can expand past 64 MiB
    // when escaped. Encoded and decoded text budgets must be distinct.
    history.clear();
    const std::string escapedWord(512, '\\');
    for (size_t i = 0; i < totalCapacity; ++i) {
        history.add({escapedWord});
    }
    const auto expanded = dump(history);
    FCITX_ASSERT(expanded.size() > 64 * 1024 * 1024);
    history.clear();
    load(history, expanded, true);
    FCITX_ASSERT(history.rawUnigramFrequency({escapedWord, ""}) ==
                 int(totalCapacity));
    FCITX_ASSERT(dump(history) == expanded);
}

class FooterFailBuffer : public std::streambuf {
public:
    explicit FooterFailBuffer(size_t budget) : remaining_(budget) {}

private:
    std::streamsize xsputn(const char *, std::streamsize count) override {
        const auto written = std::min(remaining_, static_cast<size_t>(count));
        remaining_ -= written;
        return static_cast<std::streamsize>(written);
    }
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
            return traits_type::not_eof(ch);
        }
        if (!remaining_) {
            return traits_type::eof();
        }
        --remaining_;
        return ch;
    }
    size_t remaining_;
};

class SyncFailBuffer : public std::stringbuf {
    int sync() override { return -1; }
};

void testCompressedWriterFailure() {
    std::ostringstream good;
    libime::writeZSTDCompressed(
        good, [](std::ostream &out) { out << "short payload"; });
    for (size_t budget : {size_t{0}, good.str().size() - 1}) {
        FooterFailBuffer buffer(budget);
        std::ostream output(&buffer);
        bool callbackCompleted = false, threw = false;
        try {
            libime::writeZSTDCompressed(output, [&](std::ostream &out) {
                out << "short payload";
                callbackCompleted = true;
            });
        } catch (const std::exception &) {
            threw = true;
        }
        FCITX_ASSERT(
            callbackCompleted); // Fails on final frame, not payload input.
        FCITX_ASSERT(threw);
    }
    for (bool outerExceptions : {false, true}) {
        SyncFailBuffer buffer;
        std::ostream output(&buffer);
        if (outerExceptions) {
            output.exceptions(std::ios::badbit | std::ios::failbit);
        }
        bool threw = false;
        try {
            libime::writeZSTDCompressed(output, [](std::ostream &out) {
                out << "payload before sync failure";
            });
        } catch (const std::exception &) {
            threw = true;
        }
        FCITX_ASSERT(threw);
    }
    bool callbackThrew = false;
    std::ostringstream interrupted;
    try {
        libime::writeZSTDCompressed(interrupted, [](std::ostream &out) {
            out << "partial payload";
            throw std::runtime_error("test callback interruption");
        });
    } catch (const std::runtime_error &error) {
        callbackThrew =
            std::string(error.what()) == "test callback interruption";
    }
    FCITX_ASSERT(callbackThrew);
}

void testTransactionalLoads() {
    HistoryBigram history;
    history.add({"keep", "value"});
    history.setUnknownPenalty(-7.0F);
    const auto good = save(history);
    auto corruptCRC = good;
    corruptCRC.back() ^= 0x40;
    auto malformed = [](uint32_t records, uint32_t words, uint32_t length) {
        return binary(1, [&](std::ostream &out) {
            libime::marshall(out, records);
            libime::marshall(out, words);
            libime::marshall(out, length);
        });
    };
    Pools overWords(8), overBytes(8), oversizedRecord(8);
    oversizedRecord[0] = {Record(257, {"x", ""})};
    overWords[0] = std::vector<Record>(3, Record(256, {"x", ""}));
    overBytes[0] =
        std::vector<Record>(3, Record{{std::string(16384, 'x'), ""}});
    const std::vector<std::string> invalid{
        "badheader",
        good.substr(0, 8),
        good.substr(0, good.size() - 4),
        good.substr(0, good.size() / 2),
        corruptCRC,
        good + "extra",
        malformed(1, 1, 0xffffffffU),
        malformed(1, 1048577, 0),
        malformed(100001, 0, 0),
        binary(5,
               [](std::ostream &out) { libime::marshall(out, uint32_t{7}); }),
        fixture(5, overWords),
        fixture(5, overBytes),
        fixture(5, oversizedRecord),
        binary(5,
               [](std::ostream &out) {
                   libime::marshall(out, uint32_t{8});
                   libime::marshall(out, uint32_t{92});
               }),
        binary(5, [](std::ostream &out) {
            libime::marshall(out, uint32_t{8});
            for (int i = 0; i < 8; ++i) {
                libime::marshall(out, uint32_t{0});
            }
            out << "trailing decompressed data";
        })};
    for (bool onlyUnigram : {false, true}) {
        history.setUseOnlyUnigram(onlyUnigram);
        const auto before = dump(history);
        const auto score = history.score("keep", "value");
        auto reject = [&](const std::string &data, bool text = false) {
            bool threw = false;
            try {
                load(history, data, text);
            } catch (const std::exception &) {
                threw = true;
            }
            FCITX_ASSERT(threw);
            FCITX_ASSERT(dump(history) == before);
            near(history.score("keep", "value"), score);
            near(history.recordFrequency({"value", ""}), weights()[0]);
            FCITX_ASSERT(history.useOnlyUnigram() == onlyUnigram);
            FCITX_ASSERT(history.unknownPenalty() == -7.0F);
        };
        for (const auto &data : invalid) {
            reject(data);
        }
        reject(std::string(128 * 1024 + 1, 'x'), true);
    }
    std::ostringstream compressed;
    libime::writeZSTDCompressed(
        compressed, [](std::ostream &out) { out << std::string(8192, 'z'); });
    std::istringstream in(compressed.str());
    bool threw = false;
    try {
        libime::readZSTDCompressed(
            in, [](std::istream &data) { data.get(); }, 1024);
    } catch (const std::exception &) {
        threw = true;
    }
    FCITX_ASSERT(
        threw); // Even an early-stopping callback must enforce the budget.
}
} // namespace

int main() {
    testLegacyMigration();
    std::cout << "legacy migration PASS\n";
    testTierSmoothing();
    std::cout << "tier smoothing and capacity PASS\n";
    testRecordSupport();
    std::cout << "record support and confidence PASS\n";
    testFrequencyCache();
    std::cout << "frequency cache PASS\n";
    testChunkingAndRejection();
    std::cout << "chunking and rejection PASS\n";
    testEscapedTextRoundTrip();
    std::cout << "escaped text round trip PASS\n";
    testCompressedWriterFailure();
    std::cout << "compressed writer failures PASS\n";
    testTransactionalLoads();
    std::cout << "transactional loads PASS\n";
    return 0;
}
