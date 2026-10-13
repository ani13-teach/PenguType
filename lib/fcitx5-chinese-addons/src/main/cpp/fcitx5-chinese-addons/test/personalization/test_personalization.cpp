// SPDX-License-Identifier: LGPL-2.1-or-later
#include "personalization.h"

#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <streambuf>
#include <string>
#include <vector>

using namespace fcitx::personalization;
namespace {
int checks = 0;
void check(bool condition, int line) {
    ++checks;
    if (!condition) {
        std::cerr << "FAILED at line " << line << '\n';
        std::exit(1);
    }
}
#define CHECK(condition) check((condition), __LINE__)
Query query(std::string text = "hello", std::string input = "nh") {
    return {std::move(input), std::move(text), "nihao", "",
            InputKind::Abbreviated, ""};
}
LearningId learn(PreferenceStore &s, const Query &q,
                 Intent intent = Intent::Alternative) {
    const auto id = s.observe({{q, intent}});
    CHECK(id != 0);
    return id;
}
void idle(PreferenceStore &s, int count) {
    for (int i = 0; i < count; ++i) {
        CHECK(s.observe({}) != 0);
    }
}
std::string dump(const PreferenceStore &s) {
    std::ostringstream out;
    CHECK(s.save(out));
    return out.str();
}
void badLoad(PreferenceStore &s, const std::string &data) {
    auto before = dump(s);
    bool wasDirty = s.dirty();
    std::istringstream in(data);
    CHECK(!s.load(in));
    CHECK(dump(s) == before);
    CHECK(s.dirty() == wasDirty);
}
std::string replaced(std::string s, const std::string &old,
                     const std::string &replacement) {
    auto pos = s.find(old);
    CHECK(pos != std::string::npos);
    s.replace(pos, old.size(), replacement);
    return s;
}
void crossInputLearning() {
    // Same resolved pronunciation, not a guessed prefix or text-only match.
    Query full{"zhiyao", "\xe5\x88\xb6\xe8\x8d\xaf",
               std::string("\x01\0\x02\0", 4), "", InputKind::Full, ""};
    auto mixed = full, abbreviated = full;
    mixed.input = "zhiy";
    mixed.kind = InputKind::Mixed;
    abbreviated.input = "zy";
    abbreviated.kind = InputKind::Abbreviated;
    PreferenceStore s;
    CHECK(s.score(mixed) == 0);
    const auto id = learn(s, full);
    CHECK(s.score(mixed) > 7 && s.score(mixed) <= 8.5f);
    CHECK(s.score(abbreviated) == s.score(mixed));
    // Representative ranking gap: shared support, not weak frequency, wins.
    CHECK(-6.0f + s.score(mixed) > -1.0f);
    const auto boosted = s.score(mixed);
    PreferenceStore loaded;
    std::istringstream in(dump(s));
    CHECK(loaded.load(in));
    CHECK(loaded.score(mixed) == boosted); // Existing v1 records suffice.
    CHECK(s.undo(id));
    CHECK(s.score(full) == 0 && s.score(mixed) == 0);

    for (auto variant : {full, mixed, abbreviated}) {
        PreferenceStore fromVariant;
        learn(fromVariant, variant);
        CHECK(fromVariant.score(full) > 7);
        CHECK(fromVariant.score(mixed) > 7);
        CHECK(fromVariant.score(abbreviated) > 7);
        fromVariant.forget(mixed);
        CHECK(fromVariant.score(full) == 0);
        CHECK(fromVariant.score(abbreviated) == 0);
    }
    learn(loaded, mixed);
    CHECK(loaded.score(full) < 10); // Max evidence, not additive across codes.
    idle(loaded, 120);
    CHECK(loaded.score(abbreviated) >= 2 && loaded.score(abbreviated) < 3);
    for (int i = 0; i < 8; ++i) { learn(loaded, full); }
    CHECK(loaded.score(mixed) <= 9); // Shared correction is capped at 8.
    loaded.forget(abbreviated);
    CHECK(loaded.score(full) == 0 && loaded.score(mixed) == 0);
    std::istringstream forgotten(dump(loaded));
    CHECK(s.load(forgotten));
    CHECK(s.score(mixed) == 0);

    PreferenceStore weak;
    for (int i = 0; i < 100; ++i) {
        learn(weak, full, Intent::Default);
        learn(weak, full, Intent::Passive);
    }
    CHECK(weak.score(mixed) <= 0.5f);
    auto corrected = full;
    corrected.kind = InputKind::Correction;
    PreferenceStore correction;
    learn(correction, corrected);
    CHECK(correction.score(mixed) <= 0.5f);
    PreferenceStore unknown;
    auto noReading = full;
    noReading.encodedPinyin.clear();
    learn(unknown, noReading);
    noReading.input = mixed.input;
    noReading.kind = mixed.kind;
    CHECK(unknown.score(noReading) <= 0.5f);

    PreferenceStore grouped;
    auto contextualFull = full, contextualMixed = mixed, otherScheme = full;
    contextualFull.contextKey = "hash:full";
    contextualMixed.contextKey = "hash:mixed";
    otherScheme.scheme = "other";
    auto otherReading = full;
    otherReading.encodedPinyin = "another-reading";
    learn(grouped, contextualFull);
    learn(grouped, contextualMixed);
    learn(grouped, otherScheme);
    learn(grouped, otherReading);
    learn(grouped, corrected);
    grouped.setManualPin(full.input, full.text, true);
    grouped.forget(abbreviated);
    CHECK(grouped.score(contextualFull) == 0);
    CHECK(grouped.score(contextualMixed) == 0);
    CHECK(grouped.score(otherScheme) >= 2);
    CHECK(grouped.score(otherReading) >= 2);
    CHECK(grouped.score(corrected) >= 2);
    CHECK(grouped.isManualPinned(full.input, full.text));

    PreferenceStore replay, control;
    LearningId removed = 0;
    for (int i = 0; i < 80; ++i) {
        auto q = i % 2 ? full : mixed;
        const auto event = learn(replay, q);
        if (i == 40) { removed = event; }
        else { learn(control, q); }
    }
    CHECK(replay.undo(removed));
    CHECK(replay.score(abbreviated) == control.score(abbreviated));
    CHECK(dump(replay) == dump(control));
    // Default selections on another spelling cannot refresh shared recency.
    PreferenceStore defaults, decayOnly;
    learn(defaults, full);
    learn(decayOnly, full);
    for (int i = 0; i < 100; ++i) {
        learn(defaults, mixed, Intent::Default);
        idle(decayOnly, 1);
    }
    CHECK(defaults.score(abbreviated) <= decayOnly.score(abbreviated) + 0.401f);
    CHECK(defaults.score(abbreviated) < 3);

    PreferenceStore eviction;
    learn(eviction, full);
    for (int i = 0; i < 1024; ++i) {
        auto q = query("unique" + std::to_string(i), "code" + std::to_string(i));
        learn(eviction, q);
        learn(eviction, q);
    }
    CHECK(eviction.score(mixed) <= 0.5f); // Evicted source cannot stay indexed.
}
void multiValueAndCorrection() {
    PreferenceStore s;
    auto a = query("hello"), b = query("nice"), c = query("other");
    CHECK(s.score(a) == 0);
    learn(s, a);
    CHECK(s.score(a) > 7 && s.score(a) <= 16);
    CHECK(s.score(b) == 0);
    learn(s, b);
    CHECK(s.score(a) > 6);
    CHECK(s.score(b) > s.score(a)); // A subsequent correction wins quickly.
    learn(s, c);
    CHECK(s.score(a) > 0 && s.score(b) > 0 && s.score(c) > 0);
    for (int i = 0; i < 8; ++i) {
        learn(s, a);
    }
    idle(s, 120);
    CHECK(s.score(a) >= 10);
    CHECK(s.score(a) > s.score(b));
    CHECK(s.score(b) >= 2 && s.score(b) < 3);
}
void decayAndFeedback() {
    PreferenceStore s;
    auto a = query("corrected"), b = query("default");
    learn(s, a);
    float first = s.score(a);
    idle(s, 1);
    CHECK(s.score(a) < first);
    idle(s, 100);
    CHECK(s.score(a) > 0 && s.score(a) < 3);
    for (int i = 0; i < 2500; ++i) {
        learn(s, b, Intent::Default);
    }
    CHECK(s.score(b) <= 1);
    CHECK(s.score(a) > s.score(b));
    float saturated = s.score(b);
    learn(s, b, Intent::Passive);
    CHECK(s.score(b) == saturated);
    PreferenceStore passive;
    for (int i = 0; i < 1000; ++i) {
        learn(passive, b, Intent::Passive);
    }
    CHECK(passive.score(b) <= 1);
    idle(passive, 100);
    CHECK(passive.score(b) <= 1); // Weak acceptance never becomes strong.
}
void identityIsolation() {
    PreferenceStore s;
    auto a = query();
    learn(s, a);
    std::vector<Query> isolated;
    auto b = a;
    b.input = "nihao";
    CHECK(s.score(b) > 7); // Alternate ordinary input shares resolved reading.
    b = a;
    b.scheme = "ziranma";
    isolated.push_back(b);
    b = a;
    b.scheme = "other-shuangpin";
    isolated.push_back(b);
    for (auto kind : {InputKind::Full, InputKind::Mixed}) {
        b = a;
        b.kind = kind;
        CHECK(s.score(b) > 7);
    }
    b = a;
    b.kind = InputKind::Correction;
    isolated.push_back(b);
    for (const auto &q : isolated) {
        CHECK(s.score(q) > 0 && s.score(q) <= 0.5f);
    }
    b = a;
    b.encodedPinyin = "different-reading";
    CHECK(s.score(b) == 0);
    b = a;
    b.text = "different-word";
    CHECK(s.score(b) == 0);
    for (int i = 0; i < 30; ++i) {
        learn(s, a);
    }
    for (const auto &q : isolated) {
        CHECK(s.score(q) <= 0.5f);
    }
    b = a;
    b.input = "n'h";
    CHECK(s.score(b) >= 8 && s.score(b) <= 8.5f);
    // Input-specific context and pins retain boundaries; resolved words share.
}
void reliableContext() {
    PreferenceStore s;
    auto a = query(), plain = a;
    a.contextKey = "ctx:0123456789abcdef";
    learn(s, a);
    CHECK(s.score(a) - s.score(plain) <= 0.251f);
    learn(s, a);
    CHECK(s.score(a) - s.score(plain) <= 0.501f);
    learn(s, a);
    CHECK(s.score(a) - s.score(plain) > 0.5f);
    auto other = a;
    other.contextKey = "ctx:fedcba9876543210";
    CHECK(s.score(other) == s.score(plain));
    idle(s, 120);
    CHECK(s.score(a) > s.score(plain));
    PreferenceStore weak;
    for (int i = 0; i < 100; ++i) {
        learn(weak, a, Intent::Default);
    }
    CHECK(weak.score(a) == weak.score(plain));
    PreferenceStore one;
    learn(one, a);
    idle(one, 120);
    CHECK(one.score(a) == one.score(plain));
}
void preciseUndo() {
    PreferenceStore actual, expected;
    auto a = query(), b = query("nice");
    a.contextKey = "hash:aa";
    auto before = dump(actual);
    auto id = learn(actual, a);
    CHECK(actual.undo(id));
    CHECK(dump(actual) == before);
    CHECK(!actual.undo(id));
    CHECK(!actual.undo(0));
    for (int i = 0; i < 8; ++i) {
        learn(actual, a);
        learn(expected, a);
    }
    id = actual.observe({{a, Intent::Alternative}, {b, Intent::Default}});
    CHECK(id != 0);
    learn(actual, b);
    learn(expected, b);
    idle(actual, 3);
    idle(expected, 3);
    actual.setManualPin("nh", "hello", true);
    expected.setManualPin("nh", "hello", true);
    CHECK(actual.undo(id));
    CHECK(dump(actual) == dump(expected)); // Saturation and decay also restored.
    id = learn(actual, b);
    CHECK(actual.undo(id));
    CHECK(dump(actual) == dump(expected));

    auto old = learn(actual, a);
    idle(actual, 64);
    CHECK(!actual.undo(old));
    auto newest = learn(actual, b);
    before = dump(actual);
    idle(actual, 1);
    CHECK(actual.undo(newest));
    CHECK(dump(actual) != before);

    PreferenceStore exact, control;
    std::vector<LearningId> ids;
    for (int i = 0; i < 80; ++i) {
        ids.push_back(learn(exact, i % 2 ? a : b));
        if (i != 40) {
            learn(control, i % 2 ? a : b);
        }
    }
    CHECK(exact.undo(ids[40]));
    CHECK(dump(exact) == dump(control)); // Replays correctly past checkpoint.
}
void deduplication() {
    auto a = query(), b = a;
    a.contextKey = "hash:01";
    b.contextKey = "hash:02";
    PreferenceStore many, once;
    CHECK(many.observe({{a, Intent::Passive}, {a, Intent::Default},
                        {a, Intent::Alternative}, {a, Intent::Alternative}}));
    learn(once, a);
    CHECK(dump(many) == dump(once));
    PreferenceStore contexts, single;
    CHECK(contexts.observe({{a, Intent::Alternative}, {b, Intent::Alternative}}));
    learn(single, a);
    a.contextKey.clear();
    CHECK(contexts.score(a) == single.score(a));
    auto anotherInput = a;
    anotherInput.input = "nihao";
    PreferenceStore lexical;
    CHECK(lexical.observe({{a, Intent::Alternative},
                           {anotherInput, Intent::Alternative}}));
    auto unobserved = a;
    unobserved.scheme = "other";
    CHECK(lexical.score(unobserved) <= 0.101f);
}
void forgetPinAndDirty() {
    PreferenceStore s;
    auto a = query(), b = query("nice"), otherScheme = a;
    otherScheme.scheme = "double";
    a.contextKey = "ctx:01";
    CHECK(!s.dirty());
    auto id = learn(s, a);
    learn(s, otherScheme);
    learn(s, b);
    s.setManualPin(a.input, a.text, true);
    CHECK(s.isManualPinned(a.input, a.text));
    CHECK(!s.isManualPinned("n'h", a.text));
    CHECK(s.dirty());
    s.markSaved();
    CHECK(!s.dirty());
    s.setManualPin(a.input, a.text, true);
    CHECK(!s.dirty());
    s.forget(a);
    CHECK(s.score(a) == 0);
    auto plain = a;
    plain.contextKey.clear();
    CHECK(s.score(plain) == 0);
    CHECK(s.score(otherScheme) > 0);
    CHECK(s.score(b) > 0);
    CHECK(s.isManualPinned(a.input, a.text));
    CHECK(!s.undo(id));
    CHECK(s.dirty());
    learn(s, a);
    CHECK(s.score(a) > 7);
    s.setManualPin(a.input, a.text, false);
    CHECK(!s.isManualPinned(a.input, a.text));
    auto bytes = dump(s);
    CHECK(s.dirty()); // Save alone does not acknowledge atomic disk success.
    PreferenceStore loaded;
    std::istringstream in(bytes);
    CHECK(loaded.load(in));
    CHECK(!loaded.dirty());
    CHECK(dump(loaded) == bytes);
    CHECK(!loaded.undo(id));
    auto fresh = learn(loaded, b);
    CHECK(loaded.undo(fresh));
    CHECK(dump(loaded) == bytes);
}
void serializationAndRejection() {
    PreferenceStore s;
    auto a = query("\xe4\xbd\xa0\xe5\xa5\xbd");
    a.encodedPinyin = std::string("\0\n\xff", 3);
    a.contextKey = "hashed_12";
    learn(s, a);
    s.setManualPin(a.input, a.text, true);
    auto good = dump(s);
    PreferenceStore loaded;
    std::istringstream in(good);
    CHECK(loaded.load(in));
    CHECK(loaded.score(a) == s.score(a));
    CHECK(loaded.isManualPinned(a.input, a.text));
    CHECK(dump(loaded) == good);
    badLoad(s, "");
    badLoad(s, replaced(good, "PREFERENCES 1", "PREFERENCES 2"));
    badLoad(s, replaced(good, "R 1", "R 1025"));
    badLoad(s, replaced(good, "R 1", "R -1"));
    badLoad(s, replaced(good, "R 1", "R 01"));
    badLoad(s, replaced(good, "2000 6000 0", "nan 6000 0"));
    badLoad(s, replaced(good, "2000 6000 0", "2000 inf 0"));
    badLoad(s, replaced(good, "2000 6000 0", "2000 6001 0"));
    badLoad(s, replaced(good, "2000 6000 0", "2001 6000 0"));
    badLoad(s, replaced(good, "2000 6000 0", "-2000 6000 0"));
    badLoad(s, replaced(good, "2000 6000 0", "2000 6000 501"));
    badLoad(s, replaced(good, "1 1000", "9 1000"));
    badLoad(s, replaced(good, " 1 2000", " 9 2000"));
    badLoad(s, replaced(good, "END", "END junk"));
    badLoad(s, good.substr(0, good.size() - 5));
    badLoad(s, std::string(3000, 'x'));
    badLoad(s, "FCITX_PREFERENCES 1\nR 1\n" + std::string(514, 'a') +
                   " 61 - - 0 2000 6000 0\nC 0\nL 0\nP 0\nEND\n");
    badLoad(s, "FCITX_PREFERENCES 1\nR 1\n6g 61 - - 0 2000 6000 0\n"
               "C 0\nL 0\nP 0\nEND\n");
    auto firstLineStart = good.find('\n', good.find("R 1")) + 1;
    auto firstLineEnd = good.find('\n', firstLineStart);
    auto record = good.substr(firstLineStart, firstLineEnd - firstLineStart + 1);
    auto duplicate = good;
    duplicate.insert(firstLineEnd + 1, record);
    badLoad(s, replaced(duplicate, "R 1", "R 2"));
    // Strict rejection preserves both current state and pending undo evidence.
    auto id = learn(s, a);
    badLoad(s, "bad");
    CHECK(s.undo(id));
    CHECK(dump(s) == good);
    // Old IDs cannot accidentally refer to a new event after load.
    id = learn(s, a);
    std::istringstream reloaded(good);
    CHECK(s.load(reloaded));
    auto newId = learn(s, a);
    CHECK(newId != id);
    CHECK(!s.undo(id));
}
void boundedCapacity() {
    PreferenceStore s;
    auto first = query("protected", "i0");
    learn(s, first);
    learn(s, first);
    for (int i = 1; i < 1024; ++i) {
        auto q = query("word" + std::to_string(i), "i" + std::to_string(i));
        learn(s, q, Intent::Default);
    }
    auto newWord = query("new", "new");
    learn(s, newWord);
    CHECK(s.score(newWord) > 7);
    CHECK(s.score(first) >= 4);
    auto evicted = query("word1", "i1");
    CHECK(s.score(evicted) <= 0.5f);

    PreferenceStore strong;
    for (int i = 0; i < 1024; ++i) {
        auto q = query("same-lexeme", "key" + std::to_string(i));
        learn(strong, q);
        learn(strong, q);
    }
    auto rejected = query("same-lexeme", "extra");
    learn(strong, rejected);
    CHECK(strong.score(rejected) <= 8.5f); // Bounded shared, no exact record.
    CHECK(dump(strong).find("6578747261 ") == std::string::npos);
    auto retained = query("same-lexeme", "key0");
    CHECK(strong.score(retained) >= 4);
    learn(strong, retained);
    CHECK(strong.score(retained) >= 6);
    auto bytes = dump(strong);
    CHECK(bytes.find("R 1024\n") != std::string::npos);
    PreferenceStore clone;
    std::istringstream in(bytes);
    CHECK(clone.load(in));
    CHECK(dump(clone) == bytes);
}
void undoEvictionAndOtherBudgets() {
    PreferenceStore actual, expected;
    for (int i = 0; i < 1024; ++i) {
        auto q = query("word" + std::to_string(i), "i" + std::to_string(i));
        learn(actual, q, Intent::Default);
        learn(expected, q, Intent::Default);
    }
    auto added = query("new", "new");
    auto id = learn(actual, added);
    auto later = query("word1023", "i1023");
    learn(actual, later);
    learn(expected, later);
    CHECK(actual.undo(id));
    CHECK(dump(actual) == dump(expected)); // Restores evicted records/lexicon.

    PreferenceStore contexts;
    auto q = query(), plain = q;
    for (int i = 0; i < 1024; ++i) {
        q.contextKey = "hash:" + std::to_string(i);
        for (int j = 0; j < 3; ++j) {
            learn(contexts, q);
        }
    }
    auto bytes = dump(contexts);
    CHECK(bytes.find("C 1024\n") != std::string::npos);
    q.contextKey = "hash:extra";
    learn(contexts, q);
    CHECK(contexts.score(q) == contexts.score(plain));
    // Confirmed context survives capacity pressure and has lasting evidence.
    idle(contexts, 120);
    q.contextKey = "hash:0";
    CHECK(contexts.score(q) > contexts.score(plain));

    PreferenceStore pins;
    for (int i = 0; i < 1024; ++i) {
        pins.setManualPin("input" + std::to_string(i), "word", true);
    }
    pins.setManualPin("extra", "word", true);
    CHECK(!pins.isManualPinned("extra", "word"));
    CHECK(pins.isManualPinned("input0", "word"));
    pins.setManualPin("input0", "word", false);
    pins.setManualPin("extra", "word", true);
    CHECK(pins.isManualPinned("extra", "word"));
    bytes = dump(pins);
    PreferenceStore loaded;
    std::istringstream in(bytes);
    CHECK(loaded.load(in));
    CHECK(dump(loaded) == bytes);
}
class Grouping : public std::numpunct<char> {
    char do_thousands_sep() const override { return ','; }
    std::string do_grouping() const override { return "\3"; }
};
class FailingBuffer : public std::streambuf {
    std::streamsize xsputn(const char *, std::streamsize) override { return 0; }
};
void streamFailuresAndFormat() {
    PreferenceStore s;
    auto q = query();
    learn(s, q);
    const auto bytes = dump(s);
    std::ostringstream formatted;
    formatted.imbue(std::locale(std::locale::classic(), new Grouping));
    formatted << std::hex << std::setw(99);
    CHECK(s.save(formatted));
    CHECK(formatted.str() == bytes);
    FailingBuffer buffer;
    std::ostream failure(&buffer);
    CHECK(!s.save(failure));
    CHECK(s.dirty());
    failure.clear();
    failure.exceptions(std::ios::badbit | std::ios::failbit);
    CHECK(!s.save(failure));
    PreferenceStore loaded;
    std::istringstream throwing(bytes.substr(0, bytes.size() - 1));
    throwing.exceptions(std::ios::badbit | std::ios::failbit | std::ios::eofbit);
    CHECK(loaded.load(throwing));
    CHECK(dump(loaded) == bytes);
    std::istringstream truncated("FCITX_PREFERENCES 1 R");
    truncated.exceptions(std::ios::badbit | std::ios::failbit | std::ios::eofbit);
    CHECK(!loaded.load(truncated));
    CHECK(dump(loaded) == bytes);
}
void deterministicMalformedCorpus() {
    PreferenceStore s;
    auto q = query();
    q.contextKey = "ctx:ff";
    learn(s, q);
    const auto bytes = dump(s);
    for (size_t n = 0; n < bytes.size() - 4; ++n) {
        badLoad(s, bytes.substr(0, n));
    }
    uint32_t seed = 0x12345678u;
    for (int i = 0; i < 150; ++i) {
        seed = seed * 1664525u + 1013904223u;
        auto corrupt = bytes;
        auto index = static_cast<size_t>(seed % corrupt.size());
        // '#' is forbidden everywhere except trailing whitespace (also invalid).
        corrupt[index] = '#';
        badLoad(s, corrupt);
    }
    badLoad(s, "FCITX_PREFERENCES" + std::string(65, ' ') + "1 R 0 C 0 L 0 P 0 END");
    badLoad(s, "FCITX_PREFERENCES 1 R 0 C 0 L 0 P 0 END" + std::string(65, ' '));
    badLoad(s, "FCITX_PREFERENCES 1 R 0 C 0 L 0 P 0 END END");
    badLoad(s, "FCITX_PREFERENCES 1 R 18446744073709551616");
    badLoad(s, "FCITX_PREFERENCES 1 R 0 C 0 L 0 P 1 - 61 END");
    badLoad(s, "FCITX_PREFERENCES 1 R 0 C 0 L 1 61 - 0 P 0 END");
    badLoad(s, "FCITX_PREFERENCES 1 R 0 C 1 61 62 - - 0 - 3 1000 L 0 P 0 END");
}
void validationAndFiniteScores() {
    PreferenceStore s;
    auto a = query();
    for (int i = 0; i < 100; ++i) {
        a.contextKey = "hash:" + std::to_string(i % 3);
        learn(s, a);
        auto score = s.score(a);
        CHECK(std::isfinite(score) && score >= 0 && score <= 16);
    }
    std::vector<Query> invalid;
    auto bad = a;
    bad.kind = static_cast<InputKind>(99);
    invalid.push_back(bad);
    bad = a;
    bad.input.clear();
    invalid.push_back(bad);
    bad = a;
    bad.input.assign(257, 'a');
    invalid.push_back(bad);
    bad = a;
    bad.text.assign(1025, 'a');
    invalid.push_back(bad);
    bad = a;
    bad.scheme.assign(129, 'a');
    invalid.push_back(bad);
    bad = a;
    bad.encodedPinyin.assign(257, 'a');
    invalid.push_back(bad);
    bad = a;
    bad.contextKey = "raw surrounding text";
    invalid.push_back(bad);
    bad = a;
    bad.contextKey.assign(129, 'a');
    invalid.push_back(bad);
    for (const auto &q : invalid) {
        CHECK(s.score(q) == 0);
        PreferenceStore empty;
        learn(empty, q);
        CHECK(empty.score(q) == 0);
        CHECK(dump(empty) == "FCITX_PREFERENCES 1\nR 0\nC 0\nL 0\nP 0\nEND\n");
    }
    auto before = dump(s);
    CHECK(!s.observe(std::vector<Observation>(257, {a, Intent::Alternative})));
    CHECK(dump(s) == before);
    PreferenceStore enumInvalid;
    learn(enumInvalid, a, static_cast<Intent>(99));
    CHECK(enumInvalid.score(a) == 0);
    PreferenceStore copy = s;
    CHECK(dump(copy) == dump(s));
    copy.forget(a);
    CHECK(dump(copy) != dump(s));
    PreferenceStore assigned;
    assigned = s;
    CHECK(dump(assigned) == dump(s));
    PreferenceStore moved = std::move(assigned);
    CHECK(dump(moved) == dump(s));
}
} // namespace
int main() {
    crossInputLearning();
    multiValueAndCorrection();
    decayAndFeedback();
    identityIsolation();
    reliableContext();
    preciseUndo();
    deduplication();
    forgetPinAndDirty();
    serializationAndRejection();
    boundedCapacity();
    undoEvictionAndOtherBudgets();
    streamFailuresAndFormat();
    deterministicMalformedCorpus();
    validationAndFiniteScores();
    std::cout << "PASS: " << checks << " checks\n";
    return 0;
}
