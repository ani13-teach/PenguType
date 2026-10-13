// SPDX-License-Identifier: LGPL-2.1-or-later
#include "personalization.h"

#include <algorithm>
#include <deque>
#include <istream>
#include <limits>
#include <locale>
#include <map>
#include <ostream>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

namespace fcitx::personalization {
namespace {
// All budgets and scoring thresholds live here; scores use integer thousandths.
struct Limits {
    static constexpr size_t records = 1024, contexts = 1024, lexicon = 1024;
    static constexpr size_t pins = 1024, undo = 64, batch = 256;
    static constexpr size_t input = 256, text = 1024, pinyin = 256;
    static constexpr size_t scheme = 128, context = 128, token = 2048;
    static constexpr size_t whitespace = 64;
    static constexpr unsigned longStep = 2000, longCap = 10000;
    static constexpr unsigned confirmed = 4000, recentBoost = 6000;
    static constexpr unsigned weakDefault = 50, weakPassive = 10, weakCap = 500;
    static constexpr unsigned sharedAlternative = 100, sharedDefault = 10;
    static constexpr unsigned sharedPassive = 2, sharedCap = 500;
    static constexpr unsigned crossInputCap = 8000;
    static constexpr unsigned contextSupport = 3, supportCap = 8;
    static constexpr unsigned contextRecent = 1000, contextCap = 3000;
    static constexpr unsigned contextLowCap = 250, contextLongStep = 500;
    static constexpr unsigned decayNumerator = 7, decayDenominator = 8;
    static constexpr unsigned scoreCap = 16000;
};

using Key = std::tuple<std::string, std::string, std::string, std::string, InputKind>;
using ContextKey = std::pair<Key, std::string>;
using LexicalKey = std::pair<std::string, std::string>;
using PronunciationKey = std::tuple<std::string, std::string, std::string>;
using Pin = std::pair<std::string, std::string>;
struct Record {
    unsigned lasting = 0, recent = 0, weak = 0;
};
struct ContextRecord {
    unsigned support = 0, recent = 0;
};
struct State {
    std::map<Key, Record> records;
    std::map<ContextKey, ContextRecord> contexts;
    std::map<LexicalKey, unsigned> lexicon;
    // Derived from records, never serialized separately or reinforced by reads.
    std::map<PronunciationKey, unsigned> crossInput;
};

bool validKind(InputKind kind) {
    return kind >= InputKind::Full && kind <= InputKind::Correction;
}
bool validContext(const std::string &s) {
    if (s.size() > Limits::context) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == ':' || c == '-' || c == '_';
    });
}
bool validQuery(const Query &q) {
    return !q.input.empty() && q.input.size() <= Limits::input &&
           !q.text.empty() && q.text.size() <= Limits::text &&
           q.encodedPinyin.size() <= Limits::pinyin &&
           q.scheme.size() <= Limits::scheme && validKind(q.kind) &&
           validContext(q.contextKey);
}
Key keyOf(const Query &q) {
    return {q.input, q.text, q.encodedPinyin, q.scheme, q.kind};
}
LexicalKey lexicalOf(const Key &key) {
    return {std::get<1>(key), std::get<2>(key)};
}
bool sharesPronunciation(const Key &key) {
    return std::get<4>(key) != InputKind::Correction &&
           !std::get<2>(key).empty();
}
PronunciationKey pronunciationOf(const Key &key) {
    return {std::get<1>(key), std::get<2>(key), std::get<3>(key)};
}
void rebuildCrossInput(State &s) {
    s.crossInput.clear();
    for (const auto &entry : s.records) {
        if (!sharesPronunciation(entry.first) || entry.second.lasting == 0) {
            continue;
        }
        auto &strength = s.crossInput[pronunciationOf(entry.first)];
        strength = std::max(strength, std::min(Limits::crossInputCap,
            entry.second.lasting + entry.second.recent));
    }
}
unsigned decay(unsigned value) {
    return value * Limits::decayNumerator / Limits::decayDenominator;
}

// Deterministically evict the weakest unconfirmed record. If every record is
// confirmed, reject a new identity; never discard a confirmed preference.
auto recordFor(State &s, const Key &key) {
    auto found = s.records.find(key);
    if (found != s.records.end()) {
        return found;
    }
    if (s.records.size() >= Limits::records) {
        auto weakest = s.records.end();
        for (auto it = s.records.begin(); it != s.records.end(); ++it) {
            if (it->second.lasting >= Limits::confirmed) {
                continue;
            }
            if (weakest == s.records.end() ||
                std::tie(it->second.lasting, it->second.recent, it->second.weak) <
                    std::tie(weakest->second.lasting, weakest->second.recent,
                             weakest->second.weak)) {
                weakest = it;
            }
        }
        if (weakest == s.records.end()) {
            return weakest;
        }
        s.records.erase(weakest);
    }
    return s.records.emplace(key, Record{}).first;
}
auto contextFor(State &s, const ContextKey &key) {
    auto found = s.contexts.find(key);
    if (found != s.contexts.end()) {
        return found;
    }
    if (s.contexts.size() >= Limits::contexts) {
        auto weakest = s.contexts.end();
        for (auto it = s.contexts.begin(); it != s.contexts.end(); ++it) {
            if (it->second.support >= Limits::contextSupport) {
                continue;
            }
            if (weakest == s.contexts.end() ||
                std::tie(it->second.support, it->second.recent) <
                    std::tie(weakest->second.support, weakest->second.recent)) {
                weakest = it;
            }
        }
        if (weakest == s.contexts.end()) {
            return weakest;
        }
        s.contexts.erase(weakest);
    }
    return s.contexts.emplace(key, ContextRecord{}).first;
}
void addShared(State &s, const Key &key, Intent intent) {
    auto lexical = lexicalOf(key);
    auto it = s.lexicon.find(lexical);
    if (it == s.lexicon.end()) {
        if (s.lexicon.size() >= Limits::lexicon) {
            auto weakest = std::min_element(
                s.lexicon.begin(), s.lexicon.end(),
                [](const auto &a, const auto &b) { return a.second < b.second; });
            s.lexicon.erase(weakest);
        }
        it = s.lexicon.emplace(std::move(lexical), 0).first;
    }
    unsigned step = intent == Intent::Alternative ? Limits::sharedAlternative
                    : intent == Intent::Default ? Limits::sharedDefault
                                                : Limits::sharedPassive;
    it->second = std::min(Limits::sharedCap, it->second + step);
}

std::vector<Observation> normalize(const std::vector<Observation> &batch) {
    // A submission must not reinforce an identity several times just because
    // several learning spans describe it. Keep the strongest available intent.
    std::map<ContextKey, Observation> unique;
    for (const auto &o : batch) {
        if (!validQuery(o.query) || o.intent < Intent::Passive ||
            o.intent > Intent::Alternative) {
            continue;
        }
        ContextKey key{keyOf(o.query), o.query.contextKey};
        auto result = unique.emplace(std::move(key), o);
        if (!result.second && o.intent > result.first->second.intent) {
            result.first->second.intent = o.intent;
        }
    }
    std::vector<Observation> result;
    for (auto &entry : unique) {
        result.push_back(std::move(entry.second));
    }
    return result;
}
void applyEvent(State &s, const std::vector<Observation> &batch) {
    for (auto &entry : s.records) {
        entry.second.recent = decay(entry.second.recent);
    }
    for (auto &entry : s.contexts) {
        entry.second.recent = decay(entry.second.recent);
    }
    // Different context observations of the same identity still count only
    // once for input-specific strength and the shared lexical frequency.
    std::map<Key, Intent> inputIntents;
    for (const auto &o : batch) {
        const auto key = keyOf(o.query);
        auto result = inputIntents.emplace(key, o.intent);
        if (!result.second && o.intent > result.first->second) {
            result.first->second = o.intent;
        }
        if (o.intent == Intent::Alternative && !o.query.contextKey.empty()) {
            auto it = contextFor(s, {key, o.query.contextKey});
            if (it != s.contexts.end()) {
                it->second.support = std::min(Limits::supportCap,
                                              it->second.support + 1);
                it->second.recent = Limits::contextRecent;
            }
        }
    }
    // Sharing must not multiply by the number of input codes in a submission.
    std::map<LexicalKey, std::pair<Key, Intent>> lexicalIntents;
    for (const auto &entry : inputIntents) {
        auto it = recordFor(s, entry.first);
        if (it != s.records.end()) {
            auto &r = it->second;
            if (entry.second == Intent::Alternative) {
                r.lasting = std::min(Limits::longCap,
                                     r.lasting + Limits::longStep);
                r.recent = Limits::recentBoost;
            } else {
                r.weak = std::min(Limits::weakCap,
                                 r.weak + (entry.second == Intent::Default
                                               ? Limits::weakDefault
                                               : Limits::weakPassive));
            }
        }
        auto result = lexicalIntents.emplace(
            lexicalOf(entry.first), std::make_pair(entry.first, entry.second));
        if (!result.second && entry.second > result.first->second.second) {
            result.first->second.second = entry.second;
        }
    }
    for (const auto &entry : lexicalIntents) {
        addShared(s, entry.second.first, entry.second.second);
    }
    rebuildCrossInput(s);
}

// Tokens are read with a hard allocation bound. Strings are hex-encoded, so
// encodedPinyin may contain NULs without ambiguous delimiters.
int peekCharacter(std::istream &in) {
    try {
        return in.peek();
    } catch (const std::ios_base::failure &) {
        if (in.eof() && !in.bad()) {
            return std::char_traits<char>::eof();
        }
        throw;
    }
}
bool token(std::istream &in, std::string &out) {
    out.clear();
    size_t whitespace = 0;
    while (true) {
        auto c = peekCharacter(in);
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
            break;
        }
        if (++whitespace > Limits::whitespace) {
            return false;
        }
        in.get();
    }
    while (true) {
        auto c = peekCharacter(in);
        if (c == std::char_traits<char>::eof() || c == ' ' || c == '\n' ||
            c == '\r' || c == '\t') {
            return !out.empty();
        }
        if (out.size() >= Limits::token) {
            return false;
        }
        out.push_back(static_cast<char>(in.get()));
    }
}
bool number(std::istream &in, uint64_t &out, uint64_t max) {
    std::string value;
    if (!token(in, value) || value.size() > 20 ||
        (value.size() > 1 && value.front() == '0')) {
        return false;
    }
    out = 0;
    for (unsigned char c : value) {
        if (c < '0' || c > '9' || out > max / 10 ||
            (out == max / 10 && static_cast<uint64_t>(c - '0') > max % 10)) {
            return false;
        }
        out = out * 10 + c - '0';
    }
    return true;
}
std::string hex(const std::string &s) {
    if (s.empty()) {
        return "-";
    }
    const char *digits = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}
bool stringField(std::istream &in, std::string &out, size_t max) {
    std::string value;
    if (!token(in, value)) {
        return false;
    }
    out.clear();
    if (value == "-") {
        return true;
    }
    if (value.size() % 2 || value.size() / 2 > max) {
        return false;
    }
    auto digit = [](unsigned char c) -> int {
        return c >= '0' && c <= '9' ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (size_t i = 0; i < value.size(); i += 2) {
        int hi = digit(value[i]), lo = digit(value[i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out.push_back(static_cast<char>(hi * 16 + lo));
    }
    return true;
}
void writeKey(std::ostream &out, const Key &key) {
    out << hex(std::get<0>(key)) << ' ' << hex(std::get<1>(key)) << ' '
        << hex(std::get<2>(key)) << ' ' << hex(std::get<3>(key)) << ' '
        << static_cast<unsigned>(std::get<4>(key));
}
bool readKey(std::istream &in, Key &key) {
    Query q;
    uint64_t kind;
    if (!stringField(in, q.input, Limits::input) ||
        !stringField(in, q.text, Limits::text) ||
        !stringField(in, q.encodedPinyin, Limits::pinyin) ||
        !stringField(in, q.scheme, Limits::scheme) || !number(in, kind, 3)) {
        return false;
    }
    q.kind = static_cast<InputKind>(kind);
    if (!validQuery(q)) {
        return false;
    }
    key = keyOf(q);
    return true;
}
bool marker(std::istream &in, const char *expected) {
    std::string value;
    return token(in, value) && value == expected;
}
} // namespace

struct PreferenceStore::Impl {
    struct Event {
        LearningId id;
        std::vector<Observation> batch;
    };
    State state, base;
    std::deque<Event> events;
    std::set<Pin> pins;
    LearningId nextId = 1;
    bool dirty = false;
    void checkpoint() {
        base = state;
        events.clear();
    }
};
PreferenceStore::PreferenceStore() : impl_(std::make_unique<Impl>()) {}
PreferenceStore::~PreferenceStore() = default;
PreferenceStore::PreferenceStore(const PreferenceStore &other)
    : impl_(std::make_unique<Impl>(*other.impl_)) {}
PreferenceStore &PreferenceStore::operator=(const PreferenceStore &other) {
    if (this != &other) {
        impl_ = std::make_unique<Impl>(*other.impl_);
    }
    return *this;
}
PreferenceStore::PreferenceStore(PreferenceStore &&) noexcept = default;
PreferenceStore &PreferenceStore::operator=(PreferenceStore &&) noexcept = default;

float PreferenceStore::score(const Query &q) const {
    if (!validQuery(q)) {
        return 0;
    }
    const auto key = keyOf(q);
    unsigned total = 0, weak = 0;
    auto it = impl_->state.records.find(key);
    if (it != impl_->state.records.end()) {
        total = it->second.lasting + it->second.recent;
        weak = it->second.weak;
    }
    if (sharesPronunciation(key)) {
        auto cross = impl_->state.crossInput.find(pronunciationOf(key));
        if (cross != impl_->state.crossInput.end()) {
            // Use the strongest evidence once, not a sum over input spellings.
            total = std::max(total, cross->second);
        }
    }
    total += weak;
    auto shared = impl_->state.lexicon.find(lexicalOf(key));
    if (shared != impl_->state.lexicon.end()) {
        total += shared->second;
    }
    if (!q.contextKey.empty()) {
        auto context = impl_->state.contexts.find({key, q.contextKey});
        if (context != impl_->state.contexts.end()) {
            const auto &c = context->second;
            if (c.support < Limits::contextSupport) {
                total += std::min(c.recent, c.support * Limits::contextLowCap);
            } else {
                total += std::min(Limits::contextCap,
                                  (c.support - (Limits::contextSupport - 1)) *
                                      Limits::contextLongStep + c.recent);
            }
        }
    }
    return static_cast<float>(std::min(total, Limits::scoreCap)) / 1000.0f;
}
LearningId PreferenceStore::observe(const std::vector<Observation> &batch) {
    if (batch.size() > Limits::batch ||
        impl_->nextId == std::numeric_limits<LearningId>::max()) {
        return 0;
    }
    auto observations = normalize(batch);
    if (impl_->events.size() == Limits::undo) {
        applyEvent(impl_->base, impl_->events.front().batch);
        impl_->events.pop_front();
    }
    const auto id = impl_->nextId++;
    applyEvent(impl_->state, observations);
    impl_->events.push_back({id, std::move(observations)});
    impl_->dirty = true;
    return id;
}
bool PreferenceStore::undo(LearningId id) {
    auto it = std::find_if(impl_->events.begin(), impl_->events.end(),
                           [id](const Impl::Event &e) { return e.id == id; });
    if (it == impl_->events.end()) {
        return false;
    }
    impl_->events.erase(it);
    impl_->state = impl_->base;
    for (const auto &event : impl_->events) {
        applyEvent(impl_->state, event.batch);
    }
    impl_->dirty = true;
    return true;
}
void PreferenceStore::forget(const Query &q) {
    if (!validQuery(q)) {
        return;
    }
    const auto key = keyOf(q);
    // Forgetting from a shorthand must also remove the full-input source, or
    // the next query would immediately inherit the supposedly deleted reward.
    const auto matches = [&key](const Key &other) {
        return other == key || (sharesPronunciation(key) &&
            sharesPronunciation(other) &&
            pronunciationOf(other) == pronunciationOf(key));
    };
    bool changed = false;
    for (auto it = impl_->state.records.begin(); it != impl_->state.records.end();) {
        if (matches(it->first)) {
            it = impl_->state.records.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    changed = impl_->state.lexicon.erase(lexicalOf(key)) != 0 || changed;
    for (auto it = impl_->state.contexts.begin(); it != impl_->state.contexts.end();) {
        if (matches(it->first.first)) {
            it = impl_->state.contexts.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    rebuildCrossInput(impl_->state);
    // Even a no-op forget is a boundary: replay must not resurrect this key.
    impl_->checkpoint();
    impl_->dirty = impl_->dirty || changed;
}
void PreferenceStore::setManualPin(const std::string &input,
                                   const std::string &text, bool pinned) {
    if (input.empty() || input.size() > Limits::input || text.empty() ||
        text.size() > Limits::text) {
        return;
    }
    if (pinned) {
        if (impl_->pins.size() < Limits::pins) {
            impl_->dirty = impl_->pins.emplace(input, text).second || impl_->dirty;
        }
    } else {
        impl_->dirty = impl_->pins.erase({input, text}) != 0 || impl_->dirty;
    }
}
bool PreferenceStore::isManualPinned(const std::string &input,
                                     const std::string &text) const {
    return impl_->pins.count({input, text}) != 0;
}
bool PreferenceStore::dirty() const { return impl_->dirty; }
void PreferenceStore::markSaved() { impl_->dirty = false; }

bool PreferenceStore::save(std::ostream &destination) const {
    try {
        // The caller's locale/base/width must not change the wire format.
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "FCITX_PREFERENCES 1\nR " << impl_->state.records.size() << '\n';
        for (const auto &entry : impl_->state.records) {
            writeKey(out, entry.first);
            out << ' ' << entry.second.lasting << ' ' << entry.second.recent
                << ' ' << entry.second.weak << '\n';
        }
        out << "C " << impl_->state.contexts.size() << '\n';
        for (const auto &entry : impl_->state.contexts) {
            writeKey(out, entry.first.first);
            out << ' ' << hex(entry.first.second) << ' ' << entry.second.support
                << ' ' << entry.second.recent << '\n';
        }
        out << "L " << impl_->state.lexicon.size() << '\n';
        for (const auto &entry : impl_->state.lexicon) {
            out << hex(entry.first.first) << ' ' << hex(entry.first.second) << ' '
                << entry.second << '\n';
        }
        out << "P " << impl_->pins.size() << '\n';
        for (const auto &pin : impl_->pins) {
            out << hex(pin.first) << ' ' << hex(pin.second) << '\n';
        }
        out << "END\n";
        const auto bytes = out.str();
        destination.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(destination);
    } catch (const std::ios_base::failure &) {
        return false;
    }
}
bool PreferenceStore::load(std::istream &in) {
    try {
        auto fresh = std::make_unique<Impl>();
        uint64_t count, a, b, c;
        if (!marker(in, "FCITX_PREFERENCES") || !number(in, a, 1) || a != 1 ||
            !marker(in, "R") || !number(in, count, Limits::records)) {
            return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            Key key;
            if (!readKey(in, key) || !number(in, a, Limits::longCap) ||
                !number(in, b, Limits::recentBoost) ||
                !number(in, c, Limits::weakCap) ||
                a % Limits::longStep != 0 || (a == 0 && b != 0) ||
                (a == 0 && b == 0 && c == 0) ||
                !fresh->state.records.emplace(std::move(key),
                    Record{static_cast<unsigned>(a), static_cast<unsigned>(b),
                           static_cast<unsigned>(c)}).second) {
                return false;
            }
        }
        if (!marker(in, "C") || !number(in, count, Limits::contexts)) {
            return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            Key key;
            std::string context;
            if (!readKey(in, key) ||
                !stringField(in, context, Limits::context) || context.empty() ||
                !validContext(context) || !number(in, a, Limits::supportCap) ||
                a == 0 || !number(in, b, Limits::contextRecent) ||
                !fresh->state.contexts.emplace(ContextKey{std::move(key),
                    std::move(context)}, ContextRecord{static_cast<unsigned>(a),
                                                      static_cast<unsigned>(b)}).second) {
                return false;
            }
        }
        if (!marker(in, "L") || !number(in, count, Limits::lexicon)) {
            return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            std::string text, pinyin;
            if (!stringField(in, text, Limits::text) || text.empty() ||
                !stringField(in, pinyin, Limits::pinyin) ||
                !number(in, a, Limits::sharedCap) || a == 0 ||
                !fresh->state.lexicon.emplace(LexicalKey{std::move(text),
                    std::move(pinyin)}, static_cast<unsigned>(a)).second) {
                return false;
            }
        }
        if (!marker(in, "P") || !number(in, count, Limits::pins)) {
            return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            std::string input, text;
            if (!stringField(in, input, Limits::input) || input.empty() ||
                !stringField(in, text, Limits::text) || text.empty() ||
                !fresh->pins.emplace(std::move(input), std::move(text)).second) {
                return false;
            }
        }
        if (!marker(in, "END")) {
            return false;
        }
        // Accept only bounded trailing ASCII whitespace, not another file.
        size_t trailingWhitespace = 0;
        while (true) {
            int next = peekCharacter(in);
            if (next == std::char_traits<char>::eof()) {
                if (in.bad()) {
                    return false;
                }
                break;
            }
            if ((next != ' ' && next != '\n' && next != '\r' && next != '\t') ||
                ++trailingWhitespace > Limits::whitespace) {
                return false;
            }
            in.get();
        }
        rebuildCrossInput(fresh->state);
        fresh->checkpoint();
        fresh->nextId = impl_->nextId;
        impl_ = std::move(fresh);
        return true;
    } catch (const std::ios_base::failure &) {
        return false;
    }
}
} // namespace fcitx::personalization
