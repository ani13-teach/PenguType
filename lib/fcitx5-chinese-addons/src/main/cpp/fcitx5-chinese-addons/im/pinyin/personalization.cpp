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
// Bounded storage and legacy-format validation limits.
struct Limits {
    static constexpr size_t records = 1024, contexts = 1024, lexicon = 1024;
    static constexpr size_t pins = 1024, undo = 64, batch = 256;
    static constexpr size_t input = 256, text = 1024, pinyin = 256;
    static constexpr size_t scheme = 128, context = 128, token = 2048;
    static constexpr size_t whitespace = 64;
    static constexpr unsigned longStep = 2000, longCap = 10000;
    static constexpr unsigned recentBoost = 6000, weakCap = 500;
    static constexpr unsigned sharedCap = 500, supportCap = 8;
    static constexpr unsigned contextRecent = 1000;
};

using Key = std::tuple<std::string, std::string, std::string, std::string, InputKind>;
using ContextKey = std::pair<Key, std::string>;
using SharedKey = std::tuple<std::string, std::string, std::string>;
using Pin = std::pair<std::string, std::string>;
using Group = std::tuple<std::string, std::string, InputKind>;
struct Record {
    unsigned weak = 0, count = 0, shortRank = 0;
    uint64_t sequence = 0;
    unsigned units = 0, age = 8, derived = 0;
    unsigned normalShort = 0, normalAge = 8;
    uint64_t normalSequence = 0;
};
struct ContextRecord { unsigned support = 0, recent = 0; };
struct SharedFrequency {
    unsigned count = 0;
    uint64_t sequence = 0;
};
struct Competition { Key last; unsigned streak = 0; };
struct Composition { unsigned support = 0; bool learned = false; uint64_t sequence = 0; };
struct State {
    uint64_t sequence = 0;
    std::map<Group, Competition> groups;
    std::map<Key, Record> records;
    std::map<ContextKey, ContextRecord> contexts;
    std::map<SharedKey, unsigned> shared;
    std::map<SharedKey, SharedFrequency> frequencies;
    std::map<Key, Composition> compositions;
};
Group groupOf(const Key &k) { return {std::get<0>(k), std::get<3>(k), std::get<4>(k)}; }
bool validKind(InputKind kind) {
    return kind >= InputKind::Full && kind <= InputKind::Correction;
}
bool validContext(const std::string &s) {
    return s.size() <= Limits::context &&
        std::all_of(s.begin(), s.end(), [](unsigned char c) {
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
Query queryOf(const Key &k) {
    return {std::get<0>(k), std::get<1>(k), std::get<2>(k),
            std::get<3>(k), std::get<4>(k), {}};
}
bool shareable(const Key &k) {
    return std::get<4>(k) != InputKind::Correction && !std::get<2>(k).empty();
}
SharedKey sharedOf(const Key &k) {
    return {std::get<1>(k), std::get<2>(k), std::get<3>(k)};
}
unsigned totalCount(const Record &r) { return std::min(15U, r.count + r.derived); }
bool pinned(const std::set<Pin> &pins, const Key &k) {
    return pins.count({std::get<0>(k), std::get<1>(k)}) != 0;
}
void rebuildShared(State &s) {
    s.shared.clear();
    s.frequencies.clear();
    for (const auto &[k, r] : s.records) {
        if (shareable(k)) {
            auto &units = s.shared[sharedOf(k)];
            units = std::min(64U, units + r.units + r.derived * 8);
            auto &frequency = s.frequencies[sharedOf(k)];
            frequency.count = std::min(15U, frequency.count + totalCount(r));
            if (totalCount(r)) { frequency.sequence = std::max(frequency.sequence, r.sequence); }
        }
    }
}
void prune(State &s) {
    for (auto it = s.groups.begin(); it != s.groups.end();) {
        if (!s.records.count(it->second.last)) { it = s.groups.erase(it); }
        else {
            if (!totalCount(s.records.at(it->second.last))) { it->second.streak = 0; }
            ++it;
        }
    }
    for (auto it = s.contexts.begin(); it != s.contexts.end();) {
        if (!s.records.count(it->first.first)) { it = s.contexts.erase(it); }
        else { ++it; }
    }
    rebuildShared(s);
}
void removeDerived(Record &r) {
    r.derived = 0;
    r.shortRank = r.normalShort;
    r.age = r.normalAge;
    if (r.count) { r.sequence = r.normalSequence; }
}
void eraseRecord(State &s, const Key &key) {
    s.records.erase(key);
    s.compositions.erase(key);
    prune(s);
}
bool active(Intent intent) {
    return intent == Intent::Alternative || intent == Intent::ActiveDefault;
}
std::vector<Observation> normalize(const std::vector<Observation> &batch) {
    std::map<Key, Observation> unique;
    for (const auto &o : batch) {
        if (!validQuery(o.query) || (!active(o.intent) && o.intent != Intent::Default)) { continue; }
        auto it = unique.find(keyOf(o.query));
        if (it == unique.end() || (active(o.intent) && !active(it->second.intent))) {
            unique[keyOf(o.query)] = o;
        }
    }
    std::vector<Observation> result;
    for (auto &entry : unique) { result.push_back(std::move(entry.second)); }
    return result;
}
std::vector<CompositionObservation> normalizeCompositions(
    const std::vector<CompositionObservation> &batch) {
    std::map<Key, CompositionObservation> unique;
    for (const auto &o : batch) {
        if (!validQuery(o.query) || !shareable(keyOf(o.query)) ||
            (o.origin != CompositionOrigin::SameComposition &&
             o.origin != CompositionOrigin::AdjacentCommits)) { continue; }
        auto it = unique.find(keyOf(o.query));
        if (it == unique.end() || o.origin == CompositionOrigin::SameComposition) {
            unique[keyOf(o.query)] = o;
        }
    }
    std::vector<CompositionObservation> result;
    for (auto &entry : unique) { result.push_back(std::move(entry.second)); }
    return result;
}
bool applyEvent(State &s, const std::vector<Observation> &original,
                const std::vector<CompositionObservation> &compositions,
                const std::set<Pin> &pins) {
    if ((original.empty() && compositions.empty()) ||
        s.sequence == std::numeric_limits<uint64_t>::max()) { return false; }
    std::map<Key, Observation> batch;
    std::set<Key> protectedKeys, derived;
    for (const auto &o : original) { batch.emplace(keyOf(o.query), o); protectedKeys.insert(keyOf(o.query)); }
    for (const auto &o : compositions) { protectedKeys.insert(keyOf(o.query)); }
    bool effective = false;
    for (const auto &o : compositions) {
        const auto key = keyOf(o.query);
        auto it = s.compositions.find(key);
        if (it == s.compositions.end()) {
            if (s.compositions.size() >= Limits::lexicon) {
                auto victim = s.compositions.end();
                for (auto v = s.compositions.begin(); v != s.compositions.end(); ++v) {
                    if (pinned(pins, v->first) || protectedKeys.count(v->first)) { continue; }
                    if (victim == s.compositions.end() ||
                        std::tie(v->second.support, v->second.sequence, v->first) <
                        std::tie(victim->second.support, victim->second.sequence, victim->first)) { victim = v; }
                }
                if (victim == s.compositions.end()) { continue; }
                auto record = s.records.find(victim->first);
                if (record != s.records.end()) {
                    removeDerived(record->second);
                    auto competition = s.groups.find(groupOf(victim->first));
                    if (competition != s.groups.end() && competition->second.last == victim->first) {
                        competition->second.streak = 0;
                    }
                    if (!record->second.count && !record->second.units && !record->second.weak) {
                        s.records.erase(record);
                    }
                }
                s.compositions.erase(victim);
            }
            it = s.compositions.emplace(key, Composition{}).first;
        }
        auto &c = it->second;
        c.support = std::min(3U, c.support + 1);
        c.sequence = s.sequence + 1;
        effective = true;
        if (o.origin == CompositionOrigin::SameComposition || (!c.learned && c.support >= 3)) {
            c.learned = true;
            auto normal = batch.find(key);
            if (normal == batch.end() || !active(normal->second.intent)) {
                batch[key] = {o.query, Intent::Alternative};
                derived.insert(key);
            }
        }
    }
    std::map<Group, std::vector<Key>> accepted;
    for (const auto &[key, o] : batch) {
        (void)o;
        auto it = s.records.find(key);
        if (it == s.records.end()) {
            if (s.records.size() >= Limits::records) {
                auto victim = s.records.end();
                for (auto v = s.records.begin(); v != s.records.end(); ++v) {
                    if (pinned(pins, v->first) || protectedKeys.count(v->first)) { continue; }
                    if (victim == s.records.end() ||
                        std::make_tuple(totalCount(v->second), v->second.units, v->second.sequence, v->first) <
                        std::make_tuple(totalCount(victim->second), victim->second.units, victim->second.sequence, victim->first)) { victim = v; }
                }
                if (victim == s.records.end()) {
                    // A learned phrase must always have its exact rank record.
                    auto phrase = s.compositions.find(key);
                    if (phrase != s.compositions.end()) { phrase->second.learned = false; }
                    continue;
                }
                const auto removed = victim->first;
                eraseRecord(s, removed);
            }
            s.records.emplace(key, Record{});
        }
        accepted[groupOf(key)].push_back(key);
    }
    if (accepted.empty() && !effective) { return false; }
    ++s.sequence;
    for (const auto &[group, keys] : accepted) {
        for (auto &[key, r] : s.records) {
            if (groupOf(key) == group) {
                r.age = std::min(8U, r.age + 1);
                r.normalAge = std::min(8U, r.normalAge + 1);
            }
        }
        auto &competition = s.groups[group];
        const bool singleActive = keys.size() == 1 && active(batch.at(keys.front()).intent);
        competition.streak = singleActive ?
            (competition.last == keys.front() ? std::min(2U, competition.streak + 1) : 1U) : 0U;
        competition.last = keys.front();
        for (const auto &key : keys) {
            const auto &o = batch.at(key);
            auto &r = s.records.at(key);
            if (active(o.intent)) {
                if (derived.count(key)) { r.derived = std::min(15U, r.derived + 1); }
                else { r.count = std::min(15U, r.count + 1); r.units = std::min(64U, r.units + 8); }
                r.shortRank = singleActive && competition.streak >= 2 ? 1U : 3U;
                r.age = 0;
                r.sequence = s.sequence;
                if (!derived.count(key)) {
                    r.normalShort = r.shortRank;
                    r.normalAge = 0;
                    r.normalSequence = s.sequence;
                }
            } else {
                r.units = std::min(64U, r.units + 1);
                if (!totalCount(r)) { r.sequence = s.sequence; }
            }
            if (!o.query.contextKey.empty()) {
                const ContextKey ck{key, o.query.contextKey};
                if (!s.contexts.count(ck) && s.contexts.size() >= Limits::contexts) {
                    auto victim = s.contexts.end();
                    for (auto v = s.contexts.begin(); v != s.contexts.end(); ++v) {
                        if (pinned(pins, v->first.first)) { continue; }
                        if (victim == s.contexts.end() ||
                            std::tie(v->second.support, v->first) <
                            std::tie(victim->second.support, victim->first)) { victim = v; }
                    }
                    if (victim != s.contexts.end()) { s.contexts.erase(victim); }
                }
                if (s.contexts.count(ck) || s.contexts.size() < Limits::contexts) {
                    auto &ctx = s.contexts[ck];
                    ctx.support = std::min(8U, ctx.support + 1);
                }
            }
        }
    }
    prune(s);
    return true;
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
        std::vector<CompositionObservation> compositions;
        std::set<Pin> pins;
    };
    State state, base;
    std::deque<Event> events;
    std::set<Pin> pins;
    LearningId nextId = 1;
    bool dirty = false;
    bool legacy = false;
    unsigned loadedVersion = 0;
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
    if (!validQuery(q)) { return 0; }
    auto it = impl_->state.records.find(keyOf(q));
    return it == impl_->state.records.end() ? 0.0F
        : static_cast<float>(std::min(500U, it->second.weak)) / 1000.0F;
}
Rank PreferenceStore::rank(const Query &q) const {
    if (!validQuery(q)) { return {}; }
    const auto key = keyOf(q);
    const auto &s = impl_->state;
    Rank result;
    auto it = s.records.find(key);
    auto frequency = shareable(key) ? s.frequencies.find(sharedOf(key)) : s.frequencies.end();
    // Aggregate real counts without copying observations into other spellings.
    // Exact spelling keeps its own recent-choice streak and expiration.
    if (frequency != s.frequencies.end()) {
        result.count = frequency->second.count;
        result.sequence = frequency->second.sequence;
    } else if (it != s.records.end()) {
        result.count = totalCount(it->second);
    }
    result.target = result.count >= 4 ? 1 : result.count == 3 ? 3 :
                    result.count == 2 ? 5 : result.count == 1 ? 8 : 0;
    if (result.target) { result.priority = 2; }
    if (it != s.records.end()) {
        const auto &r = it->second;
        result.sequence = std::max(result.sequence, r.sequence);
        if (r.shortRank && r.age < 8) {
            result.target = result.target ? std::min(result.target, r.shortRank) : r.shortRank;
            result.priority = r.shortRank == 1 ? 4U : 3U;
            result.sequence = r.sequence;
        }
        if (!result.target && r.units >= 8) {
            result.target = r.units >= 16 ? 8U : 10U;
            result.priority = 1;
        }
    }
    if (!result.target && shareable(key)) {
        auto shared = s.shared.find(sharedOf(key));
        if (shared != s.shared.end() && shared->second >= 8) {
            result.target = 8; result.priority = 1;
        }
    }
    // Context can only improve an already weak preference, never create a
    // strong alternative or outrank any exact active choice.
    if (result.priority == 1 && !q.contextKey.empty()) {
        auto ctx = s.contexts.find({key, q.contextKey});
        if (ctx != s.contexts.end() && ctx->second.support >= 2) {
            result.target = std::min(result.target, 8U);
        }
    }
    return result;
}
bool PreferenceStore::needsLegacyBackup() const { return impl_->legacy; }
unsigned PreferenceStore::loadedVersion() const { return impl_->loadedVersion; }
std::vector<size_t> rankCandidates(const std::vector<RankCandidate> &items,
                                 const PreferenceStore &store) {
    const size_t n = items.size();
    std::vector<size_t> result(n, n);
    std::vector<bool> used(n, false);
    using Domain = std::pair<Group, size_t>;
    std::map<Domain, std::vector<size_t>> groups;
    for (size_t i = 0; i < n; ++i) {
        if (items[i].fixed) { result[i] = i; used[i] = true; }
        else { groups[{groupOf(keyOf(items[i].query)), items[i].boundary}].push_back(i); }
    }
    for (const auto &[domain, slots] : groups) {
        (void)domain;
        auto priority = slots;
        std::stable_sort(priority.begin(), priority.end(), [&](size_t a, size_t b) {
            const auto ra = store.rank(items[a].query), rb = store.rank(items[b].query);
            if (ra.priority != rb.priority) { return ra.priority > rb.priority; }
            if (ra.priority >= 3 && ra.sequence != rb.sequence) { return ra.sequence > rb.sequence; }
            const auto ga = std::min(ra.count, 4U), gb = std::min(rb.count, 4U);
            if (ga != gb) { return ga > gb; }
            if (ra.sequence != rb.sequence) { return ra.sequence > rb.sequence; }
            return keyOf(items[a].query) < keyOf(items[b].query);
        });
        for (const auto i : priority) {
            const auto rank = store.rank(items[i].query);
            if (!rank.target) { continue; }
            size_t chosen = n;
            // An already achieved rank keeps its slot if a higher priority
            // preference has not reserved it.
            if (i < rank.target && result[i] == n) { chosen = i; }
            else {
                for (auto slot : slots) {
                    if (slot < rank.target && result[slot] == n) { chosen = slot; }
                }
            }
            // Strong choices spill into the earliest domain slot, not their
            // native slot, so unlearned candidates cannot fill priority holes.
            if (chosen == n && rank.priority < 2 && result[i] == n) { chosen = i; }
            if (chosen == n) {
                auto free = std::find_if(slots.begin(), slots.end(),
                    [&](size_t slot) { return result[slot] == n; });
                if (free != slots.end()) { chosen = *free; }
            }
            if (chosen != n) { result[chosen] = i; used[i] = true; }
        }
        // Reservation establishes the protected resources, not their priority.
        // Later, weaker choices may add earlier slots but never push a stronger
        // choice behind them. Unlearned natives keep their stable fill order.
        auto preferred = priority.begin();
        for (auto slot : slots) {
            if (result[slot] == n) { continue; }
            while (preferred != priority.end() && !used[*preferred]) { ++preferred; }
            result[slot] = *preferred++;
        }
        auto next = slots.begin();
        for (auto slot : slots) {
            if (result[slot] != n) { continue; }
            while (next != slots.end() && used[*next]) { ++next; }
            result[slot] = *next++;
            used[result[slot]] = true;
        }
    }
    return result;
}
LearningId PreferenceStore::observe(const std::vector<Observation> &batch,
                                   const std::vector<CompositionObservation> &compositions) {
    if (batch.size() > Limits::batch || compositions.size() > Limits::batch ||
        batch.size() + compositions.size() > Limits::batch ||
        impl_->nextId == std::numeric_limits<LearningId>::max()) { return 0; }
    auto observations = normalize(batch);
    auto phrases = normalizeCompositions(compositions);
    State updated = impl_->state;
    if (!applyEvent(updated, observations, phrases, impl_->pins)) { return 0; }
    if (impl_->events.size() == Limits::undo) {
        applyEvent(impl_->base, impl_->events.front().batch,
                   impl_->events.front().compositions, impl_->events.front().pins);
        impl_->events.pop_front();
    }
    const auto id = impl_->nextId++;
    impl_->state = std::move(updated);
    impl_->events.push_back({id, std::move(observations), std::move(phrases), impl_->pins});
    impl_->dirty = true;
    return id;
}
bool PreferenceStore::undo(LearningId id) {
    auto it = std::find_if(impl_->events.begin(), impl_->events.end(),
                           [id](const Impl::Event &e) { return e.id == id; });
    if (it == impl_->events.end()) { return false; }
    impl_->events.erase(it);
    impl_->state = impl_->base;
    for (const auto &event : impl_->events) {
        applyEvent(impl_->state, event.batch, event.compositions, event.pins);
    }
    impl_->dirty = true;
    return true;
}
void PreferenceStore::forget(const Query &q) {
    if (!validQuery(q)) { return; }
    const auto before = impl_->state.records.size() + impl_->state.compositions.size();
    eraseRecord(impl_->state, keyOf(q));
    impl_->dirty = impl_->dirty ||
        before != impl_->state.records.size() + impl_->state.compositions.size();
    impl_->checkpoint();
}
std::vector<Query> PreferenceStore::learnedPhrases() const {
    std::vector<Query> result;
    for (const auto &[key, composition] : impl_->state.compositions) {
        if (composition.learned) { result.push_back(queryOf(key)); }
    }
    return result;
}
void PreferenceStore::clearPhrases() {
    auto &s = impl_->state;
    const bool changed = !s.compositions.empty();
    for (const auto &[key, composition] : s.compositions) {
        (void)composition;
        auto r = s.records.find(key);
        if (r == s.records.end() || !r->second.derived) { continue; }
        removeDerived(r->second);
        auto competition = s.groups.find(groupOf(key));
        if (competition != s.groups.end() && competition->second.last == key) {
            competition->second.streak = 0;
        }
        if (!r->second.count && !r->second.units && !r->second.weak) { s.records.erase(r); }
    }
    s.compositions.clear();
    prune(s);
    impl_->checkpoint();
    impl_->dirty = impl_->dirty || changed;
}
void PreferenceStore::clearLearned() {
    const auto &s = impl_->state;
    const bool changed = s.sequence || !s.records.empty() || !s.compositions.empty();
    impl_->state = State{};
    impl_->checkpoint();
    impl_->dirty = impl_->dirty || changed;
}
void PreferenceStore::setManualPin(const std::string &input,
                                   const std::string &text, bool pinned) {
    if (input.empty() || input.size() > Limits::input || text.empty() ||
        text.size() > Limits::text) {
        return;
    }
    bool changed = false;
    if (pinned) {
        if (impl_->pins.size() < Limits::pins) {
            changed = impl_->pins.emplace(input, text).second;
        }
    } else { changed = impl_->pins.erase({input, text}) != 0; }
    if (changed) { impl_->dirty = true; }
}
bool PreferenceStore::isManualPinned(const std::string &input,
                                     const std::string &text) const {
    return impl_->pins.count({input, text}) != 0;
}
bool PreferenceStore::dirty() const { return impl_->dirty; }
void PreferenceStore::markSaved() { impl_->dirty = false; impl_->legacy = false; }

bool PreferenceStore::save(std::ostream &destination) const {
    try {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        const auto &s = impl_->state;
        out << "FCITX_PREFERENCES 3\nS " << s.sequence << "\nR " << s.records.size() << '\n';
        for (const auto &[key, r] : s.records) {
            writeKey(out, key);
            out << ' ' << r.count << ' ' << r.shortRank << ' ' << r.sequence
                << ' ' << r.weak << ' ' << r.units << ' ' << r.age << ' ' << r.derived
                << ' ' << r.normalShort << ' ' << r.normalAge << ' ' << r.normalSequence << '\n';
        }
        out << "G " << s.groups.size() << '\n';
        for (const auto &[group, competition] : s.groups) {
            (void)group;
            writeKey(out, competition.last);
            out << ' ' << competition.streak << '\n';
        }
        out << "C " << s.contexts.size() << '\n';
        for (const auto &[key, c] : s.contexts) {
            writeKey(out, key.first);
            out << ' ' << hex(key.second) << ' ' << c.support << ' ' << c.recent << '\n';
        }
        out << "L " << s.shared.size() << '\n';
        for (const auto &[key, units] : s.shared) {
            out << hex(std::get<0>(key)) << ' ' << hex(std::get<1>(key))
                << ' ' << hex(std::get<2>(key)) << ' ' << units << '\n';
        }
        out << "A " << s.compositions.size() << '\n';
        for (const auto &[key, c] : s.compositions) {
            writeKey(out, key);
            out << ' ' << c.support << ' ' << static_cast<unsigned>(c.learned) << ' ' << c.sequence << '\n';
        }
        out << "P " << impl_->pins.size() << '\n';
        for (const auto &pin : impl_->pins) { out << hex(pin.first) << ' ' << hex(pin.second) << '\n'; }
        out << "END\n";
        const auto bytes = out.str();
        destination.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(destination);
    } catch (const std::ios_base::failure &) { return false; }
}
bool PreferenceStore::load(std::istream &in) {
    try {
        auto fresh = std::make_unique<Impl>();
        auto &s = fresh->state;
        uint64_t count, a, b, c, version;
        if (!marker(in, "FCITX_PREFERENCES") || !number(in, version, 3) || version < 1) { return false; }
        fresh->legacy = version < 3;
        fresh->loadedVersion = static_cast<unsigned>(version);
        if (version >= 2 && (!marker(in, "S") ||
            !number(in, s.sequence, std::numeric_limits<uint64_t>::max()))) { return false; }
        if (!marker(in, "R") || !number(in, count, Limits::records)) { return false; }
        for (uint64_t i = 0; i < count; ++i) {
            Key key; Record r;
            if (!readKey(in, key)) { return false; }
            if (version == 1) {
                if (!number(in, a, Limits::longCap) || !number(in, b, Limits::recentBoost) ||
                    !number(in, c, Limits::weakCap) || a % Limits::longStep ||
                    (!a && b) || (!a && !b && !c)) { return false; }
                r.weak = static_cast<unsigned>(std::min(uint64_t{500}, a + c));
            } else {
                uint64_t weak;
                if (!number(in, a, 15) || !number(in, b, 8) ||
                    (b != 0 && b != 1 && b != 3 && b != 5 && b != 8) ||
                    (version == 2 && b != 0 && b != 5 && b != 8) ||
                    !number(in, c, s.sequence) || !number(in, weak, Limits::weakCap)) { return false; }
                r.count = static_cast<unsigned>(a); r.shortRank = static_cast<unsigned>(b);
                r.sequence = c; r.weak = static_cast<unsigned>(weak);
                if (version == 2) {
                    if ((!a && (b || c)) || (a && !c)) { return false; }
                    r.units = std::min(64U, r.count * 8);
                    // Preserve the old persisted target; subsequent effective
                    // selections in this group provide the new expiry clock.
                    r.age = r.shortRank ? 0U : 8U;
                    r.normalShort = r.shortRank;
                    r.normalAge = r.age;
                    r.normalSequence = r.sequence;
                } else {
                    uint64_t units, age, derived;
                    if (!number(in, units, 64) || !number(in, age, 8) || !number(in, derived, 15)) { return false; }
                    r.units = static_cast<unsigned>(units); r.age = static_cast<unsigned>(age);
                    r.derived = static_cast<unsigned>(derived);
                    if ((a || units || derived || b) && !c) { return false; }
                    if (b && !totalCount(r)) { return false; }
                    if (!r.count && !r.units && !r.derived && !r.weak) { return false; }
                    uint64_t normalShort, normalAge, normalSequence;
                    if (!number(in, normalShort, 8) ||
                        (normalShort != 0 && normalShort != 1 && normalShort != 3 && normalShort != 5 && normalShort != 8) ||
                        !number(in, normalAge, 8) || !number(in, normalSequence, c) ||
                        (!r.count && (normalShort || normalSequence)) ||
                        (r.count && !normalSequence)) { return false; }
                    r.normalShort = static_cast<unsigned>(normalShort);
                    r.normalAge = static_cast<unsigned>(normalAge);
                    r.normalSequence = normalSequence;
                }
            }
            if (!s.records.emplace(key, r).second) { return false; }
        }
        if (version >= 2) {
            if (!marker(in, "G") || !number(in, count, Limits::records)) { return false; }
            for (uint64_t i = 0; i < count; ++i) {
                Key key;
                if (!readKey(in, key) || !number(in, a, 2) || !s.records.count(key) ||
                    (a && !totalCount(s.records.at(key))) ||
                    (version == 2 && !s.records.at(key).count) ||
                    !s.groups.emplace(groupOf(key), Competition{key, static_cast<unsigned>(a)}).second) { return false; }
            }
        }
        if (!marker(in, "C") || !number(in, count, Limits::contexts)) { return false; }
        for (uint64_t i = 0; i < count; ++i) {
            Key key; std::string context;
            if (!readKey(in, key) || !stringField(in, context, Limits::context) ||
                context.empty() || !validContext(context) ||
                !number(in, a, Limits::supportCap) || !a ||
                !number(in, b, Limits::contextRecent) ||
                !s.contexts.emplace(ContextKey{key, context},
                    ContextRecord{static_cast<unsigned>(a), static_cast<unsigned>(b)}).second) { return false; }
            if (version >= 3 && !s.records.count(key)) { return false; }
        }
        if (!marker(in, "L") || !number(in, count, Limits::lexicon)) { return false; }
        std::set<std::pair<std::string, std::string>> oldLexicon;
        for (uint64_t i = 0; i < count; ++i) {
            std::string text, pinyin, scheme;
            if (!stringField(in, text, Limits::text) || text.empty() ||
                !stringField(in, pinyin, Limits::pinyin)) { return false; }
            if (version >= 3 && (!stringField(in, scheme, Limits::scheme) || pinyin.empty())) { return false; }
            if (!number(in, a, version >= 3 ? 64 : Limits::sharedCap) || (version < 3 && !a)) { return false; }
            if (version >= 3) {
                if (!s.shared.emplace(SharedKey{text, pinyin, scheme}, static_cast<unsigned>(a)).second) { return false; }
            } else if (!oldLexicon.emplace(text, pinyin).second) { return false; }
        }
        if (version >= 3) {
            auto expected = s.shared;
            rebuildShared(s);
            if (expected != s.shared) { return false; }
            if (!marker(in, "A") || !number(in, count, Limits::lexicon)) { return false; }
            for (uint64_t i = 0; i < count; ++i) {
                Key key;
                if (!readKey(in, key) || !shareable(key) ||
                    !number(in, a, 3) || !a || !number(in, b, 1) ||
                    !number(in, c, s.sequence) || !c ||
                    (b && (!s.records.count(key) || !totalCount(s.records.at(key)))) ||
                    !s.compositions.emplace(key, Composition{static_cast<unsigned>(a), b != 0, c}).second) { return false; }
            }
            for (const auto &[key, r] : s.records) {
                if (r.derived && (!s.compositions.count(key) || !s.compositions.at(key).learned)) { return false; }
            }
        }
        if (!marker(in, "P") || !number(in, count, Limits::pins)) { return false; }
        for (uint64_t i = 0; i < count; ++i) {
            std::string input, text;
            if (!stringField(in, input, Limits::input) || input.empty() ||
                !stringField(in, text, Limits::text) || text.empty() ||
                !fresh->pins.emplace(input, text).second) { return false; }
        }
        if (!marker(in, "END")) { return false; }
        size_t trailing = 0;
        while (true) {
            const int next = peekCharacter(in);
            if (next == std::char_traits<char>::eof()) {
                if (in.bad()) { return false; }
                break;
            }
            if ((next != ' ' && next != '\n' && next != '\r' && next != '\t') ||
                ++trailing > Limits::whitespace) { return false; }
            in.get();
        }
        prune(s);
        fresh->checkpoint();
        fresh->nextId = impl_->nextId;
        impl_ = std::move(fresh);
        return true;
    } catch (const std::ios_base::failure &) { return false; }
}
} // namespace fcitx::personalization
