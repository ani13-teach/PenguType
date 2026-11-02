// SPDX-License-Identifier: LGPL-2.1-or-later
#include "personalization.h"
#include "candidateorder.h"
#include <iomanip>
#include <stdexcept>
#include <streambuf>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <vector>
using namespace fcitx::personalization;
namespace {
int checks = 0;
void check(bool ok, int line) {
    ++checks;
    if (!ok) { std::cerr << "FAILED at line " << line << '\n'; std::exit(1); }
}
#define CHECK(x) check((x), __LINE__)
Query query(std::string text = "A", std::string input = "nihao") {
    return {std::move(input), std::move(text), std::string("\1\0\2\0", 4), "", InputKind::Full, ""};
}
LearningId learn(PreferenceStore &s, const Query &q) {
    auto id = s.observe({{q, Intent::Alternative}});
    CHECK(id != 0);
    return id;
}
std::string dump(const PreferenceStore &s) {
    std::ostringstream out; CHECK(s.save(out)); return out.str();
}
void badLoad(PreferenceStore &s, const std::string &bytes) {
    auto before = dump(s); auto dirty = s.dirty();
    const auto version = s.loadedVersion(); const auto backup = s.needsLegacyBackup();
    std::istringstream in(bytes); CHECK(!s.load(in));
    CHECK(dump(s) == before && dirty == s.dirty());
    CHECK(s.loadedVersion() == version && s.needsLegacyBackup() == backup);
}
void countsAndCompetition() {
    static_assert(static_cast<int>(Intent::Passive) == 0 &&
                  static_cast<int>(Intent::Alternative) == 2 &&
                  static_cast<int>(Intent::ActiveDefault) == 3);
    PreferenceStore s; auto a = query(), b = query("B");
    CHECK(s.observe({}) == 0 && s.observe({{a, Intent::Passive}}) == 0);
    CHECK(!s.dirty());
    CHECK(s.observe({{a, Intent::ActiveDefault}}) != 0);
    CHECK(s.rank(a).count == 1 && s.rank(a).target == 3);
    for (int i = 0; i < 20; ++i) { learn(s, query("unrelated", "another")); }
    CHECK(s.rank(a).target == 3);
    learn(s, a); CHECK(s.rank(a).count == 2 && s.rank(a).target == 1);
    for (int i = 0; i < 7; ++i) { CHECK(s.observe({{b, Intent::Default}}) != 0); }
    CHECK(s.rank(a).target == 1);
    CHECK(s.observe({{b, Intent::Default}}) != 0);
    CHECK(s.rank(a).target == 5);
    for (int i = 0; i < 30; ++i) { learn(s, a); }
    CHECK(s.rank(a).count == 15);
    auto contextual = a; contextual.contextKey = "hash:duplicate";
    CHECK(s.observe({{a, Intent::Default}, {contextual, Intent::ActiveDefault},
                     {a, Intent::Alternative}}) != 0);
    CHECK(s.rank(a).count == 15);
    PreferenceStore weak;
    for (int i = 0; i < 7; ++i) { CHECK(weak.observe({{a, Intent::Default}}) != 0); }
    CHECK(weak.rank(a).target == 0 && weak.rank(a).count == 0);
    CHECK(weak.observe({{a, Intent::Default}}) != 0);
    CHECK(weak.rank(a).target == 10 && weak.rank(a).count == 0);
    for (int i = 0; i < 40; ++i) { CHECK(weak.observe({{a, Intent::Default}}) != 0); }
    CHECK(weak.rank(a).target == 8 && weak.rank(a).count == 0);
}

void isolation() {
    PreferenceStore s; auto a = query(); learn(s, a);
    for (int field = 0; field < 6; ++field) {
        auto other = a;
        if (field == 0) { other.input = "nh"; other.kind = InputKind::Abbreviated; }
        if (field == 1) { other.input = "nih"; other.kind = InputKind::Mixed; }
        if (field == 2) { other.kind = InputKind::Correction; }
        if (field == 3) { other.scheme = "other"; }
        if (field == 4) { other.encodedPinyin = "different"; }
        if (field == 5) { other.encodedPinyin.clear(); }
        CHECK(s.rank(other).count == (field < 2 ? 1U : 0U));
        CHECK(s.rank(other).target == (field < 2 ? 8U : 0U));
    }
    auto english = query("hello", "hello"); english.encodedPinyin.clear();
    learn(s, english); CHECK(s.rank(english).count == 1 && s.rank(english).target == 3);
    auto otherEnglish = english; otherEnglish.input = "hel";
    CHECK(s.rank(otherEnglish).target == 0);
    auto correction = a; correction.kind = InputKind::Correction;
    PreferenceStore c; learn(c, correction);
    CHECK(c.rank(a).target == 0);
    auto contextual = a; contextual.contextKey = "hash:01";
    PreferenceStore context; learn(context, contextual); learn(context, contextual);
    auto bytes = dump(context); CHECK(bytes.find("hash:01") == std::string::npos);
    CHECK(context.rank(a).count == 2);
    s.forget(a); CHECK(s.rank(a).count == 0 && s.rank(a).target == 0);
}

void sharedSpellingFrequency() {
    PreferenceStore s;
    auto full = query("的", "de");
    full.encodedPinyin = std::string("\x05\x06", 2);
    auto abbreviated = full;
    abbreviated.input = "d";
    abbreviated.kind = InputKind::Abbreviated;
    auto mixed = full;
    mixed.kind = InputKind::Mixed;
    const unsigned targets[] = {0, 8, 5, 3, 1};
    std::vector<LearningId> ids;
    for (unsigned count = 1; count <= 4; ++count) {
        ids.push_back(learn(s, full));
        CHECK(s.rank(full).count == count);
        CHECK(s.rank(abbreviated).count == count);
        CHECK(s.rank(abbreviated).target == targets[count]);
        CHECK(s.rank(abbreviated).priority == 2);
        CHECK(s.rank(mixed).count == count);
    }
    // Shared frequency moves the real abbreviated candidate, but cannot
    // displace a recent explicit choice or a fixed slot.
    std::vector<RankCandidate> items;
    for (int i = 0; i < 12; ++i) {
        auto q = abbreviated; q.text = std::to_string(i);
        items.push_back({q, false, 0});
    }
    items[11].query = abbreviated;
    CHECK(rankCandidates(items, s).front() == 11);
    learn(s, items[10].query);
    CHECK(rankCandidates(items, s).front() == 10);
    items[0].fixed = true;
    CHECK(rankCandidates(items, s).front() == 0);
    PreferenceStore loaded; std::istringstream in(dump(s));
    CHECK(loaded.load(in));
    CHECK(loaded.rank(abbreviated).count == 4);
    CHECK(rankCandidates(items, loaded) == rankCandidates(items, s));
    CHECK(s.undo(ids.back()));
    CHECK(s.rank(abbreviated).count == 3 && s.rank(abbreviated).target == 3);
    learn(s, abbreviated);
    CHECK(s.rank(full).count == 4 && s.rank(mixed).count == 4);
    s.forget(full);
    CHECK(s.rank(abbreviated).count == 1 && s.rank(full).count == 1);
    s.forget(abbreviated);
    CHECK(s.rank(full).count == 0 && s.rank(abbreviated).target == 0);
    s.clearLearned();
    CHECK(s.rank(mixed).count == 0);
    PreferenceStore weak;
    for (int i = 0; i < 8; ++i) {
        CHECK(weak.observe({{full, Intent::Default}}) != 0);
    }
    CHECK(weak.rank(abbreviated).count == 0 && weak.rank(abbreviated).priority == 1);
    PreferenceStore saturated;
    for (int i = 0; i < 10; ++i) {
        learn(saturated, full); learn(saturated, abbreviated); learn(saturated, mixed);
    }
    CHECK(saturated.rank(full).count == 15 && saturated.rank(abbreviated).count == 15);
}

void ranking() {
    PreferenceStore s; std::vector<RankCandidate> items;
    for (int i = 0; i < 20; ++i) { items.push_back({query(std::to_string(i)), false, 0}); }
    auto identity = rankCandidates(items, s);
    for (size_t i = 0; i < items.size(); ++i) { CHECK(identity[i] == i); }
    learn(s, items[15].query);
    auto order = rankCandidates(items, s); CHECK(order[2] == 15);
    for (int i = 0; i < 14; ++i) { learn(s, items[15].query); }
    CHECK(rankCandidates(items, s)[0] == 15);
    learn(s, items[17].query); learn(s, items[17].query);
    order = rankCandidates(items, s); CHECK(order[0] == 17);
    CHECK(s.rank(items[15].query).count == 15);
    CHECK(s.observe({{items[15].query, Intent::Default}}) != 0);
    CHECK(rankCandidates(items, s)[0] == 17);
    // No amount of default evidence displaces a strong active alternative.
    for (int i = 0; i < 100; ++i) { CHECK(s.observe({{items[19].query, Intent::Default}}) != 0); }
    order = rankCandidates(items, s);
    CHECK(std::find(order.begin(), order.end(), 17) < std::find(order.begin(), order.end(), 19));
    CHECK(std::find(order.begin(), order.end(), 15) < std::find(order.begin(), order.end(), 19));
    items[0].fixed = true; items[1].fixed = true;
    items[18].boundary = 1;
    for (int i = 0; i < 4; ++i) { learn(s, items[18].query); }
    order = rankCandidates(items, s);
    CHECK(order[0] == 0 && order[1] == 1 && order[18] == 18);
    auto sorted = order; std::sort(sorted.begin(), sorted.end()); CHECK(sorted == identity);
    std::istringstream in(dump(s)); PreferenceStore loaded; CHECK(loaded.load(in));
    CHECK(rankCandidates(items, loaded) == order);
    PreferenceStore tied;
    CHECK(tied.observe({{items[17].query, Intent::Alternative},
                        {items[15].query, Intent::Alternative}}) != 0);
    auto unlearned = rankCandidates(items, tied);
    std::vector<size_t> natives;
    for (auto i : unlearned) { if (!tied.rank(items[i].query).target && !items[i].fixed) { natives.push_back(i); } }
    CHECK(std::is_sorted(natives.begin(), natives.end()));
}

void strongPreferencesFillHoles() {
    std::vector<RankCandidate> items;
    for (const auto &text : {"一下", "一些", "yis", "以下"}) {
        auto q = query(text, "yix");
        q.encodedPinyin = q.text == "yis" ? "" : "reading:" + q.text;
        items.push_back({q, false, 0});
    }
    const auto expectOrder = [](const std::vector<RankCandidate> &candidates,
                                const PreferenceStore &store,
                                const std::vector<size_t> &expected) {
        const auto actual = rankCandidates(candidates, store);
        if (actual != expected) {
            std::cerr << "strong-hole order:";
            for (auto index : actual) { std::cerr << ' ' << index; }
            std::cerr << "; expected:";
            for (auto index : expected) { std::cerr << ' ' << index; }
            std::cerr << '\n';
        }
        CHECK(actual == expected);
        auto permutation = actual;
        std::sort(permutation.begin(), permutation.end());
        for (size_t i = 0; i < permutation.size(); ++i) { CHECK(permutation[i] == i); }
    };
    const auto twice = [](PreferenceStore &store, const Query &q) {
        learn(store, q); learn(store, q);
        CHECK(store.rank(q).priority >= 2 && store.rank(q).target == 1);
    };
    // Exact reported order: 以下 x2, 一些 x2, 一下 x2. English must not fill
    // a hole between three competing active preferences targeting slot zero.
    PreferenceStore reported;
    for (auto index : {3U, 1U, 0U}) { twice(reported, items[index].query); }
    expectOrder(items, reported, {0, 1, 3, 2});
    std::vector<size_t> choices{0, 1, 3};
    do {
        PreferenceStore store;
        for (auto index : choices) { twice(store, items[index].query); }
        const std::vector<size_t> expected{choices[2], choices[1], choices[0], 2};
        expectOrder(items, store, expected);
        PreferenceStore loaded; std::istringstream in(dump(store));
        CHECK(loaded.load(in));
        expectOrder(items, loaded, expected);
    } while (std::next_permutation(choices.begin(), choices.end()));

    // English can itself be the most recent strong preference.
    twice(reported, items[2].query);
    expectOrder(items, reported, {2, 0, 1, 3});

    auto fixed = items;
    fixed[0].fixed = true; // Manual pin.
    fixed[2].fixed = true; // Uppercase English remains at its native slot.
    fixed[2].query.text = "YIS";
    expectOrder(fixed, reported, {0, 1, 2, 3});

    // No preference may consume a slot in another input/scheme/kind/boundary.
    for (int field = 0; field < 4; ++field) {
        auto separated = items;
        auto other = items[2];
        if (field == 0) { other.query.input = "other"; }
        if (field == 1) { other.query.scheme = "other"; }
        if (field == 2) { other.query.kind = InputKind::Correction; }
        if (field == 3) { other.boundary = 1; }
        separated.insert(separated.begin() + 1, other);
        PreferenceStore store;
        for (auto index : {4U, 2U, 0U}) { twice(store, separated[index].query); }
        expectOrder(separated, store, {0, 1, 2, 4, 3});
    }

    // Five strong choices, including an expired short-term boost, still fill
    // holes before unlearned hints; unlearned candidates retain native order.
    auto crowded = items;
    crowded.push_back({query("乙", "yix"), false, 0});
    crowded.push_back({query("丙", "yix"), false, 0});
    crowded.push_back({query("native", "yix"), false, 0});
    PreferenceStore many;
    for (auto index : {5U, 4U, 3U, 1U, 0U}) {
        twice(many, crowded[index].query);
        learn(many, crowded[index].query); learn(many, crowded[index].query);
    }
    CHECK(many.rank(crowded[5].query).priority == 2);
    expectOrder(crowded, many, {0, 1, 3, 4, 5, 2, 6});

    // Weak evidence retains its existing native/target reservation behavior.
    PreferenceStore weak;
    auto extended = items;
    for (int i = 4; i < 12; ++i) {
        extended.push_back({query("native" + std::to_string(i), "yix"), false, 0});
    }
    for (auto index : {3U, 1U, 0U}) {
        for (int i = 0; i < 8; ++i) {
            CHECK(weak.observe({{extended[index].query, Intent::Default}}) != 0);
        }
        CHECK(weak.rank(extended[index].query).priority == 1);
    }
    expectOrder(extended, weak, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11});
    // Exhaust all eight target slots: a ninth weak choice must retain its
    // native slot 11, rather than taking the earlier free slot 8.
    PreferenceStore weakCollision;
    for (auto index : {11U, 8U, 7U, 6U, 5U, 4U, 3U, 1U, 0U}) {
        for (int i = 0; i < 16; ++i) {
            CHECK(weakCollision.observe({{extended[index].query, Intent::Default}}) != 0);
        }
        CHECK(weakCollision.rank(extended[index].query).priority == 1);
        CHECK(weakCollision.rank(extended[index].query).target == 8);
    }
    expectOrder(extended, weakCollision, {0, 1, 3, 4, 5, 6, 7, 8, 2, 9, 10, 11});
    twice(weak, extended[11].query);
    const auto weakOrder = rankCandidates(extended, weak);
    CHECK(weakOrder.front() == 11);
    for (auto index : {0U, 1U, 3U}) {
        CHECK(std::find(weakOrder.begin(), weakOrder.end(), 11) <
              std::find(weakOrder.begin(), weakOrder.end(), index));
    }
    PreferenceStore empty;
    expectOrder(items, empty, {0, 1, 2, 3});
    expectOrder({}, empty, {});
    expectOrder({items[2]}, empty, {0});
}

void persistenceAndUndo() {
    PreferenceStore s, control; auto a = query(), b = query("B");
    LearningId remove = 0;
    for (int i = 0; i < 80; ++i) {
        auto q = i % 2 ? a : b; const auto id = learn(s, q);
        if (i == 40) { remove = id; } else { learn(control, q); }
    }
    CHECK(s.undo(remove)); CHECK(dump(s) == dump(control)); CHECK(!s.undo(remove));
    s.setManualPin(a.input, a.text, true);
    std::istringstream in(dump(s)); PreferenceStore loaded;
    CHECK(loaded.load(in)); CHECK(!loaded.dirty()); CHECK(loaded.isManualPinned(a.input, a.text));
    CHECK(dump(loaded) == dump(s));
    for (auto bad : {"", "FCITX_PREFERENCES 3", "FCITX_PREFERENCES 2\nS 18446744073709551616", "FCITX_PREFERENCES 2\nS 0\nR 1025"}) {
        badLoad(loaded, bad);
    }
    badLoad(loaded, dump(s) + "junk");
    const auto valid = dump(s);
    for (size_t i = 0; i + 1 < valid.size(); ++i) { badLoad(loaded, valid.substr(0, i)); }
    auto invalidShort = valid;
    auto recordPos = invalidShort.find("\nR ");
    recordPos = invalidShort.find('\n', recordPos + 1) + 1;
    auto recordEnd = invalidShort.find('\n', recordPos);
    auto record = invalidShort.substr(recordPos, recordEnd - recordPos);
    // Duplicate identity is rejected before it can replace a real record.
    auto duplicate = valid;
    auto countPos = duplicate.find("\nR ") + 3;
    auto countEnd = duplicate.find('\n', countPos);
    const auto records = std::stoul(duplicate.substr(countPos, countEnd - countPos));
    duplicate.replace(countPos, countEnd - countPos, std::to_string(records + 1));
    recordPos = duplicate.find('\n', countPos) + 1;
    duplicate.insert(recordPos, record + "\n");
    badLoad(loaded, duplicate);
    auto truncated = dump(s); truncated.resize(truncated.size() / 2); badLoad(loaded, truncated);
    PreferenceStore copied(s);
    CHECK(dump(copied) == dump(s));
    PreferenceStore assigned; assigned = copied;
    PreferenceStore moved(std::move(assigned));
    CHECK(dump(moved) == dump(s));
    s.markSaved(); CHECK(!s.dirty()); learn(s, a); CHECK(s.dirty());
    s.forget(a); CHECK(!s.undo(remove));
    std::ostringstream failed; failed.setstate(std::ios::badbit);
    CHECK(!s.save(failed) && s.dirty());
    std::istringstream legacy("FCITX_PREFERENCES 1\nR 1\n6e6968616f 41 01000200 - 0 4000 6000 0\nC 0\nL 0\nP 1\n6e6968616f 41\nEND\n");
    CHECK(loaded.load(legacy)); CHECK(loaded.needsLegacyBackup());
    CHECK(loaded.rank(a).count == 0 && loaded.rank(a).target == 0);
    CHECK(loaded.score(a) <= 0.5F && loaded.isManualPinned(a.input, a.text));
    learn(loaded, a); CHECK(loaded.needsLegacyBackup() && loaded.dirty());
    CHECK(dump(loaded).find("FCITX_PREFERENCES 3\n") == 0);
    CHECK(loaded.loadedVersion() == 1);
    loaded.markSaved(); CHECK(!loaded.needsLegacyBackup());
    PreferenceStore capacity;
    for (int i = 0; i < 1024; ++i) { learn(capacity, query(std::to_string(i))); }
    CHECK(capacity.observe({{query("overflow"), Intent::Alternative}}) != 0);
    CHECK(capacity.rank(query("0")).count == 0);
    const auto capDump = dump(capacity);
    auto originalCount = capacity.rank(query("0")).count;
    learn(capacity, query("0"));
    CHECK(capacity.rank(query("0")).count == originalCount + 1);
    capacity.setManualPin("pin", "first", true);
    for (int i = 0; i < 1100; ++i) {
        capacity.setManualPin("pin", std::to_string(i), true);
    }
    CHECK(capacity.isManualPinned("pin", "first"));
    capacity.setManualPin("pin", "first", false);
    CHECK(!capacity.isManualPinned("pin", "first"));
    const auto boundedDump = dump(capacity);
    CHECK(capacity.observe(std::vector<Observation>(257, {a, Intent::Alternative})) == 0);
    CHECK(dump(capacity) == boundedDump);
    CHECK(!capDump.empty());
    // Persisted sequence saturates rather than wraps or recycles old ranks.
    auto saturated = dump(loaded);
    auto pos = saturated.find("\nS "); auto end = saturated.find('\n', pos + 1);
    saturated.replace(pos, end - pos, "\nS 18446744073709551615");
    std::istringstream maxIn(saturated); CHECK(loaded.load(maxIn));
    CHECK(loaded.observe({{a, Intent::Alternative}}) == 0);
}
std::string hex(const std::string &s) {
    if (s.empty()) { return "-"; }
    const char *digits = "0123456789abcdef";
    std::string result;
    for (unsigned char c : s) { result += digits[c >> 4]; result += digits[c & 15]; }
    return result;
}
std::string wireKey(const Query &q) {
    return hex(q.input) + " " + hex(q.text) + " " + hex(q.encodedPinyin) +
           " " + hex(q.scheme) + " " + std::to_string(static_cast<unsigned>(q.kind));
}
void competitionValidation() {
    PreferenceStore s; learn(s, query());
    const auto key = wireKey(query("orphan"));
    badLoad(s, "FCITX_PREFERENCES 2\nS 0\nR 0\nG 1\n" + key +
               " 0\nC 0\nL 0\nP 0\nEND\n");
    for (unsigned streak : {0U, 1U, 2U}) {
        badLoad(s, "FCITX_PREFERENCES 2\nS 0\nR 1\n" + key +
                   " 0 0 0 5\nG 1\n" + key + " " + std::to_string(streak) +
                   "\nC 0\nL 0\nP 0\nEND\n");
    }
    std::string orphans = "FCITX_PREFERENCES 2\nS 0\nR 0\nG 1024\n";
    for (int i = 0; i < 1024; ++i) {
        orphans += wireKey(query("orphan", "group" + std::to_string(i))) + " 0\n";
    }
    badLoad(s, orphans + "C 0\nL 0\nP 0\nEND\n");
    // A real multi-choice event has streak zero but valid positive references.
    CHECK(s.observe({{query("B"), Intent::Alternative},
                     {query("C"), Intent::Alternative}}) != 0);
    PreferenceStore loaded; std::istringstream in(dump(s));
    CHECK(loaded.load(in)); learn(loaded, query("new", "new-group"));
    std::istringstream again(dump(loaded)); CHECK(s.load(again));
    CHECK(dump(s) == dump(loaded));
}
void legacyCapacity() {
    std::string records, contexts, lexical;
    for (int i = 0; i < 1024; ++i) {
        const auto q = query("old" + std::to_string(i), "legacy");
        records += wireKey(q) + " 0 0 " + std::to_string(1 + i % 500) + "\n";
        contexts += wireKey(q) + " " + hex("ctx") + " 1 0\n";
        lexical += hex(q.text) + " " + hex(q.encodedPinyin) + " 1\n";
    }
    const auto legacy = "FCITX_PREFERENCES 1\nR 1024\n" + records +
        "C 1024\n" + contexts + "L 1024\n" + lexical + "P 0\nEND\n";
    PreferenceStore s; std::istringstream in(legacy); CHECK(s.load(in));
    const auto before = dump(s);
    CHECK(s.rank(query("old0", "legacy")).count == 0);
    const auto a = query("new"), b = query("second");
    auto id = learn(s, a);
    CHECK(s.rank(a).count == 1);
    CHECK(s.score(query("old0", "legacy")) == 0);
    CHECK(s.score(query("old1", "legacy")) > 0);
    const auto upgraded = dump(s);
    CHECK(upgraded.find("\nR 1024\n") != std::string::npos);
    CHECK(upgraded.find("\nC 1023\n") != std::string::npos);
    CHECK(upgraded.find("\nL 1024\n") != std::string::npos);
    PreferenceStore loaded; std::istringstream v2(upgraded); CHECK(loaded.load(v2));
    CHECK(dump(loaded) == upgraded && loaded.rank(a).count == 1);
    auto second = learn(s, b);
    CHECK(s.undo(second)); CHECK(dump(s) == upgraded);
    CHECK(s.undo(id)); CHECK(dump(s) == before);
    // Removing an earlier event replays later eviction from the exact base.
    id = learn(s, a); learn(s, b); CHECK(s.undo(id));
    PreferenceStore control; std::istringstream original(legacy); CHECK(control.load(original));
    learn(control, b); CHECK(dump(s) == dump(control));
}
void compositionsAndClearing() {
    auto a = query("whole"), b = query("next");
    PreferenceStore s;
    auto first = s.observe({}, {{a, CompositionOrigin::AdjacentCommits}});
    CHECK(first != 0 && s.learnedPhrases().empty() && s.rank(a).target == 0);
    auto second = s.observe({}, {{a, CompositionOrigin::AdjacentCommits},
                                {a, CompositionOrigin::AdjacentCommits}});
    CHECK(second != 0 && s.learnedPhrases().empty());
    auto third = s.observe({}, {{a, CompositionOrigin::AdjacentCommits}});
    CHECK(third != 0 && s.learnedPhrases().size() == 1 && s.rank(a).count == 1);
    CHECK(s.undo(third));
    CHECK(s.learnedPhrases().empty() && s.rank(a).count == 0);
    CHECK(s.observe({}, {{a, CompositionOrigin::AdjacentCommits}}) != 0);
    CHECK(s.learnedPhrases().size() == 1);
    const auto stable = dump(s);
    PreferenceStore loaded; std::istringstream in(stable);
    CHECK(loaded.load(in) && loaded.loadedVersion() == 3 && !loaded.needsLegacyBackup());
    CHECK(dump(loaded) == stable);
    s.forget(a); CHECK(s.learnedPhrases().empty() && s.rank(a).target == 0);
    CHECK(!s.undo(first));
    CHECK(s.observe({}, {{a, CompositionOrigin::AdjacentCommits}}) != 0);
    CHECK(s.learnedPhrases().empty()); // Forgotten support does not survive.
    CHECK(s.observe({{b, Intent::Alternative}},
                    {{b, CompositionOrigin::SameComposition},
                     {b, CompositionOrigin::AdjacentCommits}}) != 0);
    CHECK(s.rank(b).count == 1 && s.learnedPhrases().size() == 1);
    s.clearPhrases(); CHECK(s.learnedPhrases().empty() && s.rank(b).count == 1);
    CHECK(s.rank(b).target == 3);
    CHECK(s.observe({}, {{b, CompositionOrigin::SameComposition}}) != 0);
    CHECK(s.rank(b).count == 2 && s.rank(b).target == 1);
    s.clearPhrases();
    CHECK(s.rank(b).count == 1 && s.rank(b).target == 3);
    CHECK(s.observe({}, {{a, CompositionOrigin::SameComposition}}) != 0);
    CHECK(s.rank(a).count == 1 && s.rank(a).target == 3);
    CHECK(s.observe({}, {{a, CompositionOrigin::SameComposition}}) != 0);
    CHECK(s.rank(a).count == 2 && s.rank(a).target == 1);
    auto weak = a;
    CHECK(s.observe({{weak, Intent::Default}}) != 0);
    s.clearPhrases(); CHECK(s.rank(a).count == 0 && s.rank(a).target == 0);
    std::istringstream cleared(dump(s)); CHECK(loaded.load(cleared));
    s.setManualPin(a.input, a.text, true);
    auto undoId = learn(s, b);
    s.clearLearned();
    CHECK(s.isManualPinned(a.input, a.text) && !s.undo(undoId));
    CHECK(s.rank(b).count == 0 && s.learnedPhrases().empty());
    std::istringstream clearAll(dump(s)); CHECK(loaded.load(clearAll));
    auto invalid = a; invalid.encodedPinyin.clear();
    const auto before = dump(s);
    CHECK(s.observe({}, {{invalid, CompositionOrigin::SameComposition}}) == 0);
    invalid = a; invalid.kind = InputKind::Correction;
    CHECK(s.observe({}, {{invalid, CompositionOrigin::SameComposition}}) == 0);
    CHECK(dump(s) == before);
    PreferenceStore replay, control;
    auto removed = replay.observe({}, {{a, CompositionOrigin::AdjacentCommits}});
    for (int i = 0; i < 3; ++i) {
        CHECK(replay.observe({}, {{a, CompositionOrigin::AdjacentCommits}}) != 0);
        CHECK(control.observe({}, {{a, CompositionOrigin::AdjacentCommits}}) != 0);
    }
    CHECK(replay.undo(removed) && dump(replay) == dump(control));
}
void boundedCompositionsContextsAndPins() {
    PreferenceStore s;
    auto pin = query("protected", "fixed");
    learn(s, pin); s.setManualPin(pin.input, pin.text, true);
    for (int chunk = 0; chunk < 4; ++chunk) {
        std::vector<CompositionObservation> batch;
        for (int i = 0; i < 256; ++i) {
            auto q = query("phrase" + std::to_string(chunk * 256 + i),
                           "input" + std::to_string(chunk * 256 + i));
            q.contextKey = "hash:" + std::to_string(chunk * 256 + i);
            batch.push_back({q, CompositionOrigin::SameComposition});
        }
        CHECK(s.observe({}, batch) != 0);
    }
    CHECK(s.rank(pin).count == 1 && s.isManualPinned(pin.input, pin.text));
    CHECK(s.learnedPhrases().size() == 1023);
    auto before = dump(s);
    auto extra = query("replacement", "extra");
    auto id = s.observe({}, {{extra, CompositionOrigin::SameComposition}});
    CHECK(id != 0 && s.learnedPhrases().size() <= 1024);
    CHECK(s.undo(id) && dump(s) == before);
    CHECK(before.find("\nR 1024\n") != std::string::npos);
    CHECK(before.find("\nG 1024\n") != std::string::npos);
    PreferenceStore loaded; std::istringstream in(before); CHECK(loaded.load(in));
    CHECK(dump(loaded) == before);
    PreferenceStore protectedStore;
    for (int chunk = 0; chunk < 4; ++chunk) {
        std::vector<Observation> batch;
        for (int i = 0; i < 256; ++i) {
            auto q = query("p" + std::to_string(chunk * 256 + i));
            batch.push_back({q, Intent::Alternative});
            protectedStore.setManualPin(q.input, q.text, true);
        }
        CHECK(protectedStore.observe(batch) != 0);
    }
    CHECK(protectedStore.observe({{extra, Intent::Alternative}}) == 0);
    CHECK(protectedStore.isManualPinned("nihao", "p0"));
    protectedStore.setManualPin("extra", "overflow", true);
    CHECK(!protectedStore.isManualPinned("extra", "overflow"));
    auto original = protectedStore.rank(query("p0")).count;
    PreferenceStore contextBound;
    auto contextual = query("context");
    for (int i = 0; i < 1024; ++i) {
        contextual.contextKey = "hash:" + std::to_string(i);
        CHECK(contextBound.observe({{contextual, Intent::Default}}) != 0);
    }
    const auto contextBytes = dump(contextBound);
    CHECK(contextBytes.find("\nC 1024\n") != std::string::npos);
    contextual.contextKey = "hash:extra";
    auto ctxId = contextBound.observe({{contextual, Intent::Default}});
    CHECK(ctxId != 0 && dump(contextBound).find("\nC 1024\n") != std::string::npos);
    CHECK(contextBound.undo(ctxId) && dump(contextBound) == contextBytes);
    contextBound.setManualPin(contextual.input, contextual.text, true);
    CHECK(contextBound.observe({{contextual, Intent::Default}}) != 0);
    CHECK(dump(contextBound).find("\nC 1024\n") != std::string::npos);
    CHECK(dump(contextBound).find(hex("hash:extra")) == std::string::npos);
    id = learn(protectedStore, query("p0"));
    CHECK(protectedStore.undo(id) && protectedStore.rank(query("p0")).count == original);
    PreferenceStore undo;
    std::vector<LearningId> ids;
    for (int i = 0; i < 65; ++i) { ids.push_back(learn(undo, pin)); }
    CHECK(!undo.undo(ids[0]) && undo.undo(ids[1]));
    auto pinUndo = learn(undo, extra);
    undo.setManualPin(extra.input, extra.text, true);
    CHECK(undo.undo(pinUndo) && undo.isManualPinned(extra.input, extra.text));
}
void versionsAndV3Rejection() {
    auto a = query();
    const auto key = wireKey(a);
    const auto v2 = "FCITX_PREFERENCES 2\nS 19\nR 1\n" + key +
        " 15 5 19 100\nG 1\n" + key + " 2\nC 0\nL 0\nP 0\nEND\n";
    PreferenceStore s; std::istringstream in(v2);
    CHECK(s.load(in) && s.loadedVersion() == 2 && s.needsLegacyBackup());
    CHECK(s.rank(a).count == 15 && s.rank(a).sequence == 19 && s.rank(a).target == 1);
    PreferenceStore oldTarget;
    auto oneCount = v2; auto fact = oneCount.find("15 5 19 100");
    oneCount.replace(fact, 11, "1 5 19 100");
    std::istringstream oneIn(oneCount); CHECK(oldTarget.load(oneIn));
    CHECK(oldTarget.rank(a).count == 1 && oldTarget.rank(a).target == 5);
    CHECK(dump(s).find("FCITX_PREFERENCES 3\n") == 0);
    CHECK(s.needsLegacyBackup()); // Saving is not the atomic-save acknowledgement.
    s.markSaved(); CHECK(!s.needsLegacyBackup() && !s.dirty());
    CHECK(s.observe({}, {{a, CompositionOrigin::SameComposition}}) != 0);
    auto contextual = a; contextual.contextKey = "hash:transaction";
    CHECK(s.observe({{contextual, Intent::Default}}) != 0);
    s.setManualPin(a.input, a.text, true);
    const auto valid = dump(s);
    auto replace = [&](const std::string &from, const std::string &to) {
        auto bad = valid; auto at = bad.find(from); CHECK(at != std::string::npos);
        bad.replace(at, from.size(), to); badLoad(s, bad);
    };
    replace("\nA 1\n", "\nA 1025\n");
    replace("\nC 1\n", "\nC 1025\n");
    replace("\nL 1\n", "\nL 1025\n");
    replace("\nG 1\n", "\nG 1025\n");
    replace("\nP 1\n", "\nP 1025\n");
    replace("END", "END junk");
    // Each section rejects duplicate identities, not just the main records.
    for (const auto &section : {"G", "C", "L", "A", "P"}) {
        auto bad = valid;
        const std::string marker = std::string("\n") + section + " 1\n";
        auto at = bad.find(marker); CHECK(at != std::string::npos);
        auto begin = at + marker.size(), end = bad.find('\n', begin) + 1;
        const auto row = bad.substr(begin, end - begin);
        bad.insert(end, row);
        bad.replace(at, marker.size(), std::string("\n") + section + " 2\n");
        badLoad(s, bad);
    }
    CHECK(s.observe(std::vector<Observation>(128, {a, Intent::Alternative}),
                    std::vector<CompositionObservation>(129, {a, CompositionOrigin::SameComposition})) == 0);
    CHECK(dump(s) == valid);
}
struct GroupedNumbers : std::numpunct<char> {
    char do_thousands_sep() const override { return ','; }
    std::string do_grouping() const override { return "\1"; }
};
struct FailingInput : std::streambuf {
    int_type underflow() override { throw std::ios_base::failure("read"); }
};
struct FailingOutput : std::streambuf {
    std::streamsize xsputn(const char *, std::streamsize) override {
        throw std::ios_base::failure("write");
    }
};
void invalidFieldsAndStreams() {
    PreferenceStore s; auto a = query(); auto oldId = learn(s, a);
    const auto before = dump(s);
    for (int field = 0; field < 7; ++field) {
        auto invalid = a;
        if (field == 0) { invalid.input.clear(); }
        if (field == 1) { invalid.text.clear(); }
        if (field == 2) { invalid.encodedPinyin.assign(257, 'a'); }
        if (field == 3) { invalid.scheme.assign(129, 'a'); }
        if (field == 4) { invalid.kind = static_cast<InputKind>(4); }
        if (field == 5) { invalid.contextKey = "raw text"; }
        if (field == 6) { invalid.input.assign(257, 'a'); }
        CHECK(s.observe({{invalid, Intent::Alternative}}) == 0);
        CHECK(dump(s) == before);
    }
    for (const auto &record : {
             "6e 41 - - 0 1 0 0", "6e 41 - - 0 0 1 1",
             "6e 41 - - 0 0 0 0", "6e 41 - - 0 2000 6001 0",
             "6e 41 - - 0 0 0 501", "6e 41 - - 4 2000 0 0",
             "- 41 - - 0 2000 0 0", "6E 41 - - 0 2000 0 0",
             "6e 41 - - 0 -1 0 0", "6e 41 - - 0 02000 0 0"}) {
        badLoad(s, std::string("FCITX_PREFERENCES 1\nR 1\n") + record +
                   "\nC 0\nL 0\nP 0\nEND\n");
    }
    // Nonzero streak and sequence are independently bounded on the wire.
    const auto key = wireKey(a);
    for (const auto &fields : {"16 5 1 0", "1 6 1 0", "1 5 0 0",
                              "0 5 1 0", "1 5 2 0", "1 5 1 501"}) {
        badLoad(s, "FCITX_PREFERENCES 2\nS 1\nR 1\n" + key + " " + fields +
                   "\nG 0\nC 0\nL 0\nP 0\nEND\n");
    }
    FailingInput inputBuffer; std::istream input(&inputBuffer);
    input.exceptions(std::ios::badbit);
    CHECK(!s.load(input)); CHECK(dump(s) == before);
    FailingOutput outputBuffer; std::ostream output(&outputBuffer);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    CHECK(!s.save(output)); CHECK(dump(s) == before && s.dirty());
    const std::locale grouped(std::locale::classic(), new GroupedNumbers);
    std::ostringstream localized;
    localized.imbue(grouped); localized << std::hex << std::setw(30) << std::setfill('*');
    CHECK(s.save(localized)); CHECK(localized.str() == before);
    std::istringstream localizedIn(before); localizedIn.imbue(grouped);
    localizedIn.exceptions(std::ios::badbit | std::ios::failbit);
    CHECK(s.load(localizedIn)); CHECK(dump(s) == before);
    CHECK(!s.undo(oldId));
    const auto newId = learn(s, a); CHECK(newId > oldId);
    CHECK(s.undo(newId)); CHECK(dump(s) == before);
}
void spellingOrder() {
    // A tier-one multi-character template at -2 must not split tier-zero
    // single-syllable natives at 0 and -10.
    CHECK(!fcitx::softTemplateBefore(1, -2, 0, 0));
    CHECK(!fcitx::softTemplateBefore(1, -2, 0, -10));
    CHECK(fcitx::softTemplateBefore(0, -20, 1, 0));
    CHECK(fcitx::softTemplateBefore(1, -2, 1, -10));
    CHECK(!fcitx::softTemplateBefore(1, -2, 1, -2));
}
}
int main() {
    countsAndCompetition(); isolation(); sharedSpellingFrequency(); ranking(); strongPreferencesFillHoles(); persistenceAndUndo();
    competitionValidation(); legacyCapacity(); invalidFieldsAndStreams(); spellingOrder();
    compositionsAndClearing(); boundedCompositionsContextsAndPins(); versionsAndV3Rejection();
    std::cout << checks << " checks passed\n";
}
