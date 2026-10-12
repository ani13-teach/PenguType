/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <cmath>
#include <exception>
#include <iostream>
#include <ranges>
#include <sstream>
#include <string>
#include <unordered_set>
#include <fcitx-utils/log.h>
#include <fcitx-utils/stringutils.h>
#include "libime/core/historybigram.h"
#include "libime/core/userlanguagemodel.h"

namespace {

void testBasic() {
    using namespace libime;
    HistoryBigram history;
    history.setUnknownPenalty(std::log10(1.0F / 8192));
    history.add({"你", "是", "一个", "好人"});
    history.add({"我", "是", "一个", "坏人"});
    history.add({"他"});

    history.dump(std::cout);
    std::cout << history.score("你", "是") << '\n';
    std::cout << history.score("他", "是") << '\n';
    std::cout << history.score("他", "不是") << '\n';
    {
        std::stringstream ss;
        history.save(ss);
        history.clear();
        std::cout << history.score("你", "是") << '\n';
        std::cout << history.score("他", "是") << '\n';
        std::cout << history.score("他", "不是") << '\n';
        history.load(ss);
    }
    std::cout << history.score("你", "是") << '\n';
    std::cout << history.score("他", "是") << '\n';
    std::cout << history.score("他", "不是") << '\n';

    history.dump(std::cout);
    {
        std::stringstream ss;
        try {
            history.load(ss);
        } catch (const std::exception &e) {
            history.clear();
        }
    }
    std::cout << history.score("你", "是") << '\n';
    std::cout << history.score("他", "是") << '\n';
    std::cout << history.score("他", "不是") << '\n';

    std::cout << "--------------------" << '\n';
    history.clear();
    history.add({"泥浩"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';
    history.add({"你好"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';
    for (int i = 0; i < 40; i++) {
        history.add({"泥浩"});
        std::cout << history.score("", "泥浩") << " "
                  << history.score("", "你好") << '\n';
    }
    history.add({"你好"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';
    history.add({"你好"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';
    history.add({"泥浩"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';
    history.add({"泥浩"});
    std::cout << history.score("", "泥浩") << " " << history.score("", "你好")
              << '\n';

    history.clear();
    for (int i = 0; i < 1; i++) {
        history.add({"跑", "不", "起来"});
        std::cout << "paobuqilai "
                  << history.score("", "跑") + history.score("跑", "不") +
                         history.score("不", "起来")
                  << " "
                  << history.score("", "跑步") + history.score("跑步", "起来")
                  << '\n';
    }
    for (int i = 0; i < 100; i++) {
        history.add({"跑步", "起来"});
        std::cout << "paobuqilai "
                  << history.score("", "跑") + history.score("跑", "不") +
                         history.score("不", "起来")
                  << " "
                  << history.score("", "跑步") + history.score("跑步", "起来")
                  << '\n';
    }
    FCITX_ASSERT(!history.isUnknown("跑步"));
    history.forget("跑步");
    FCITX_ASSERT(history.isUnknown("跑步"));
    std::cout << "paobuqilai "
              << history.score("", "跑") + history.score("跑", "不") +
                     history.score("不", "起来")
              << " "
              << history.score("", "跑步") + history.score("跑步", "起来")
              << '\n';
}

void testOverflow() {
    using namespace libime;
    HistoryBigram history;
    constexpr auto total = 100000;
    for (auto i : std::views::iota(0, total)) {
        history.add({std::to_string(i)});
    }
    constexpr int capacity = 128 + 8192 + 65536;
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == capacity);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == capacity);
    std::stringstream dump;
    history.dump(dump);
    int i;
    int expect = total - 1;
    while (dump >> i) {
        FCITX_ASSERT(i == expect);
        --expect;
    }
}

void testPredict() {
    using namespace libime;
    HistoryBigram history;
    constexpr auto total = 10000;
    for (auto i : std::views::iota(0, total)) {
        history.add({std::to_string(i), std::to_string(i + 1)});
    }

    {
        std::unordered_set<std::string> result;
        history.fillPredict(result, {std::to_string(5)}, 10);
        FCITX_ASSERT(result ==
                     std::unordered_set<std::string>{std::to_string(6)});
    }

    {
        std::unordered_set<std::string> result;
        history.add({std::to_string(5), std::to_string(7)});
        history.add({std::to_string(5), std::to_string(4)});
        history.add({std::to_string(5), std::to_string(3)});
        history.add({std::to_string(5), std::to_string(6)});
        history.fillPredict(result, {std::to_string(5)}, 3);
        FCITX_ASSERT(result.size() == 3) << result;
        result.clear();
        history.fillPredict(result, {std::to_string(5)}, 0);
        FCITX_ASSERT(result ==
                     std::unordered_set<std::string>{
                         std::to_string(6), std::to_string(7),
                         std::to_string(3), std::to_string(4)})
            << result;
    }
}

void testSaveAndLoad() {
    using namespace libime;
    HistoryBigram history;
    history.add({std::to_string(1)});
    history.add({std::to_string(2)});
    history.add({std::to_string(3)});

    std::stringstream dump1;
    std::stringstream dump2;
    std::stringstream ss;
    history.save(ss);

    HistoryBigram history2;
    history2.load(ss);

    history.dump(dump1);
    history2.dump(dump2);

    FCITX_ASSERT(dump1.str() == dump2.str());
}

void testSaveAndLoadText() {
    using namespace libime;
    HistoryBigram history;
    constexpr auto total = 100000;
    for (auto i : std::views::iota(0, total)) {
        history.add({std::to_string(i)});
    }
    std::stringstream dump;
    history.dump(dump);
    int i;
    int expect = total - 1;
    while (dump >> i) {
        FCITX_ASSERT(i == expect);
        --expect;
    }

    std::stringstream dump1;
    std::stringstream dump2;
    std::stringstream ss;
    history.dump(ss);

    HistoryBigram history2;
    history2.loadText(ss);

    history.dump(dump1);
    history2.dump(dump2);

    FCITX_ASSERT(dump1.str() == dump2.str());
}

void testWithCode() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"你", "code1"},
                         {"是", "code2"},
                         {"一个", "code3"},
                         {"好人", "code4"}});

    auto score = history.scoreWithCode({"你", "code1"}, {"是", "code2"});
    auto scoreWithoutCode = history.score("你", "是");
    auto scoreWithEmptyCode = history.scoreWithCode({"你", ""}, {"是", ""});
    auto scoreWithMismatchCode =
        history.scoreWithCode({"你", "code1"}, {"是", "code5"});
    FCITX_ASSERT(score == scoreWithoutCode) << score << " " << scoreWithoutCode;
    FCITX_ASSERT(score == scoreWithEmptyCode)
        << score << " " << scoreWithEmptyCode;
    FCITX_ASSERT(score > scoreWithMismatchCode)
        << score << " " << scoreWithMismatchCode;
    FCITX_ASSERT(history.rawUnigramFrequency({"你", ""}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code1"}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code2"}) == 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", ""}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", "code2"}) ==
                 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code2"}, {"是", "code2"}) ==
                 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", "code2"}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", ""}) == 1);
}

void testWithEmptyCode() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"你", "code1"}, {"是", ""}});

    FCITX_ASSERT(history.rawUnigramFrequency({"你", ""}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code1"}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code2"}) == 0);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", ""}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", "code1"}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", "code2"}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", ""}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", "code2"}) ==
                 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code2"}, {"是", "code2"}) ==
                 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", "code2"}) == 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", ""}) == 1);
}

void testWithEmptyAndNonEmptyCode() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"你", "code1"}, {"是", ""}});
    history.addWithCode({{"你", "code1"}, {"是", "code2"}});

    FCITX_ASSERT(history.rawUnigramFrequency({"你", ""}) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code1"}) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({"你", "code2"}) == 0);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", ""}) == 2);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", "code1"}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"是", "code2"}) == 2);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", ""}) == 2);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", "code2"}) ==
                 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code2"}, {"是", "code2"}) ==
                 0);
    FCITX_ASSERT(history.rawBigramFrequency({"你", ""}, {"是", "code2"}) == 1);
    FCITX_ASSERT(history.rawBigramFrequency({"你", "code1"}, {"是", ""}) == 2);
}

void testWithCodePredict() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"你", "code1"},
                         {"是", "code2"},
                         {"一个", "code3"},
                         {"好人", "code4"}});

    {
        std::unordered_set<std::string> result;
        history.fillPredict(result, {"你"}, 10);
        FCITX_ASSERT(result == std::unordered_set<std::string>{"是"});
    }

    {
        std::unordered_set<std::string> result;
        history.addWithCode({{"你", "code1"}, {"是", "code5"}});
        history.addWithCode({{"你", "code1"}, {"是", "code6"}});
        history.addWithCode({{"你", "code1"}, {"是", "code7"}});
        history.addWithCode({{"你", "code1"}, {"是", "code8"}});
        history.fillPredict(result, {"你"}, 0);
        FCITX_ASSERT(result == std::unordered_set<std::string>{"是"}) << result;
    }
}

void testAppend() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"你", "code1"}, {"是", "code2"}, {"一个", "code3"}});

    history.addWithContext({{"是", "code2"}, {"一个", "code3"}},
                           {{"好人", "code4"}});

    history.addWithContext({{"不是", "code5"}}, {{"你的", "code6"}});
    std::stringstream ss;
    history.dump(ss);
    auto lines = fcitx::stringutils::split(ss.str(), "\n");
    FCITX_ASSERT(lines.size() == 2) << lines.size();
    FCITX_ASSERT(lines[0] == "你的\tcode6") << lines[0];
    FCITX_ASSERT(lines[1] == "你\tcode1 是\tcode2 一个\tcode3 好人\tcode4")
        << lines[1];
}

void testPredictAcrossPools() {
    using namespace libime;
    HistoryBigram history;
    history.add({"context", "old"});
    for (int i = 0; i < 8191; ++i) {
        history.add({"filler"});
    }
    history.add({"context", "middle"});
    for (int i = 0; i < 127; ++i) {
        history.add({"filler"});
    }
    history.add({"context", "recent"});

    std::unordered_set<std::string> words;
    history.fillPredict(words, {"context"}, 0);
    FCITX_ASSERT(words ==
                 std::unordered_set<std::string>{"old", "middle", "recent"});
    words.clear();
    history.fillPredict(words, {"context"}, 1);
    FCITX_ASSERT(words == std::unordered_set<std::string>{"recent"});
    words.clear();
    history.fillPredict(words, {"context"}, 2);
    FCITX_ASSERT(words ==
                 std::unordered_set<std::string>{"recent", "middle"});

    words = {"external"};
    history.fillPredict(words, {"context"}, 1);
    FCITX_ASSERT(words == std::unordered_set<std::string>{"external"});
    history.fillPredict(words, {"context"}, 2);
    FCITX_ASSERT(words ==
                 std::unordered_set<std::string>{"external", "recent"});
    words = {"recent"};
    history.fillPredict(words, {"context"}, 2);
    FCITX_ASSERT(words ==
                 std::unordered_set<std::string>{"recent", "middle"});
    words.clear();
    history.fillPredict(words, {"missing"}, 1);
    FCITX_ASSERT(words.empty());

    std::stringstream data;
    history.save(data);
    HistoryBigram loaded;
    loaded.load(data);
    loaded.fillPredict(words, {"context"}, 1);
    FCITX_ASSERT(words == std::unordered_set<std::string>{"recent"});
}

void testBoundaryStatistics() {
    using namespace libime;
    HistoryBigram history;
    constexpr int total = 128 + 8192 + 1;
    for (int i = 0; i < total; ++i) {
        history.add({"word", "tail"});
    }
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == total);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == total);
    FCITX_ASSERT(history.unigramFrequency({"<s>", ""}) ==
                 history.bigramFrequency({"<s>", ""}, {"word", ""}));
    FCITX_ASSERT(history.unigramFrequency({"</s>", ""}) ==
                 history.bigramFrequency({"tail", ""}, {"</s>", ""}));

    const float before = history.score("", "word");
    std::stringstream data;
    history.save(data);
    HistoryBigram loaded;
    loaded.load(data);
    FCITX_ASSERT(std::abs(before - loaded.score("", "word")) < 1e-6F);
    FCITX_ASSERT(history.unigramFrequency({"<s>", ""}) ==
                 loaded.unigramFrequency({"<s>", ""}));

    history.addWithContext({{"tail", ""}}, {{"appended", ""}});
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == total);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == total);
    history.forget("appended");
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == total - 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == total - 1);
    history.forget("word");
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == 0);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == 0);

    history.add({"fresh"});
    history.clear();
    history.add({"fresh"});
    FCITX_ASSERT(history.rawUnigramFrequency({"<s>", ""}) == 1);
    FCITX_ASSERT(history.rawUnigramFrequency({"</s>", ""}) == 1);
}

void testCodeFieldMatching() {
    using namespace libime;
    HistoryBigram history;
    history.addWithCode({{"prev", "p1"}, {"next", "abc"}});
    history.addWithCode({{"prev", "p2"}, {"next", "bc"}});
    // Legacy records without codes remain valid for queries with any code.
    history.add({"prev", "next"});

    FCITX_ASSERT(history.rawUnigramFrequency({"next", "bc"}) == 2);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", ""}, {"next", "bc"}) ==
                 2);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", ""}, {"next", "abc"}) ==
                 2);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", ""}, {"next", "c"}) ==
                 1);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", "p1"}, {"next", "bc"}) ==
                 1);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", ""}, {"next", ""}) == 3);
    FCITX_ASSERT(history.rawBigramFrequency({"prev", "p1"}, {"next", ""}) ==
                 2);

    HistoryBigram sentenceStart;
    sentenceStart.addWithCode({{"next", "abc"}});
    FCITX_ASSERT(sentenceStart.rawBigramFrequency({"<s>", ""},
                                                 {"next", "bc"}) == 0);
    FCITX_ASSERT(sentenceStart.scoreWithCode({"", ""}, {"next", "bc"}) ==
                 sentenceStart.unknownPenalty());
    FCITX_ASSERT(sentenceStart.scoreWithCode({"", ""}, {"next", "abc"}) >
                 sentenceStart.unknownPenalty());
}

void testUserModelLoadOptions() {
    using namespace libime;
    HistoryBigram source;
    source.add({"prev", "next"});
    for (bool onlyUnigram : {false, true}) {
        for (bool historyOnlyUnigram : {false, true}) {
            UserLanguageModel model;
            model.setUseOnlyUnigram(onlyUnigram);
            // The exposed history can also be configured independently.
            model.history().setUseOnlyUnigram(historyOnlyUnigram);
            model.setHistoryWeight(0.3F);
            model.history().setUnknownPenalty(-9.0F);
            model.history().add({"prev", "next"});
            const float before = model.history().score("prev", "next");
            std::stringstream data;
            source.save(data);
            model.load(data);
            FCITX_ASSERT(model.useOnlyUnigram() == onlyUnigram);
            FCITX_ASSERT(model.history().useOnlyUnigram() ==
                         historyOnlyUnigram);
            FCITX_ASSERT(model.historyWeight() == 0.3F);
            FCITX_ASSERT(model.history().unknownPenalty() == -9.0F);
            FCITX_ASSERT(model.history().rawUnigramFrequency({"next", ""}) ==
                         1);
            FCITX_ASSERT(std::abs(before -
                                  model.history().score("prev", "next")) <
                         1e-6F);

            const auto serialized = data.str();
            for (const auto &invalidData :
                 {std::string("invalid history"),
                  serialized.substr(0, serialized.size() / 2)}) {
                std::stringstream invalid(invalidData);
                bool threw = false;
                try {
                    model.load(invalid);
                } catch (const std::exception &) {
                    threw = true;
                }
                FCITX_ASSERT(threw);
                FCITX_ASSERT(model.useOnlyUnigram() == onlyUnigram);
                FCITX_ASSERT(model.history().useOnlyUnigram() ==
                             historyOnlyUnigram);
                FCITX_ASSERT(model.historyWeight() == 0.3F);
                FCITX_ASSERT(model.history().unknownPenalty() == -9.0F);
                FCITX_ASSERT(model.history().rawUnigramFrequency({"next", ""}) ==
                             1);
                FCITX_ASSERT(std::abs(before -
                                      model.history().score("prev", "next")) <
                             1e-6F);
            }
        }
    }
}

} // namespace

int main() {
    testBasic();
    testOverflow();
    testPredict();
    testSaveAndLoad();
    testSaveAndLoadText();
    testWithCode();
    testWithEmptyCode();
    testWithEmptyAndNonEmptyCode();
    testWithCodePredict();
    testAppend();
    testPredictAcrossPools();
    testBoundaryStatistics();
    testCodeFieldMatching();
    testUserModelLoadOptions();
    return 0;
}
