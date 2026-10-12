/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <algorithm>
#include <string>
#include <vector>
#include <fcitx-utils/log.h>
#include "libime/core/datrie.h"
#include "libime/core/historybigram.h"
#include "libime/core/prediction.h"
#include "libime/core/userlanguagemodel.h"
#include "testdir.h"

using namespace libime;

void testHistoryCandidateBudget(UserLanguageModel &model) {
    const std::string context = "__history_budget_context__";
    const std::string learned = "__history_budget_learned__";
    const auto file = model.languageModelFile();
    FCITX_ASSERT(file);
    // The backing prediction trie is mutable. Use a synthetic in-memory
    // prefix so this test does not depend on the supplied sc.lm.predict file.
    auto &trie = const_cast<DATrie<float> &>(file->predictionTrie());
    trie.set(context + "|__history_budget_system_a__", -1.0F);
    trie.set(context + "|__history_budget_system_b__", -1.0F);
    model.history().add({context, learned});

    Prediction prediction;
    prediction.setLanguageModel(&model);
    auto words = prediction.predict(std::vector<std::string>{context}, 1);
    FCITX_ASSERT(words.size() == 1);
    FCITX_ASSERT(words.front() != learned);

    prediction.setHistoryBigram(&model.history());
    words = prediction.predict(std::vector<std::string>{context}, 1);
    FCITX_ASSERT(words == std::vector<std::string>{learned});
    words = prediction.predict(std::vector<std::string>{context}, 2);
    FCITX_ASSERT(words.size() == 2);
    FCITX_ASSERT(words.front() == learned);
    words = prediction.predict(std::vector<std::string>{context}, 0);
    FCITX_ASSERT(words.size() == 3);
    FCITX_ASSERT(std::find(words.begin(), words.end(), learned) != words.end());

    // A word present in both sources must still appear only once.
    trie.set(context + "|" + learned, -1.0F);
    words = prediction.predict(std::vector<std::string>{context}, 0);
    FCITX_ASSERT(words.size() == 3);
    FCITX_ASSERT(std::count(words.begin(), words.end(), learned) == 1);
}

int main() {
    UserLanguageModel model(LIBIME_BINARY_DIR "/data/sc.lm");
    Prediction pred;
    pred.setUserLanguageModel(&model);
    model.history().add({"你", "希望"});
    for (const auto &result : pred.predict(std::vector<std::string>{"你"})) {
        FCITX_LOG(Info) << result;
    }
    for (const auto &result : pred.predict(std::vector<std::string>{"你"})) {
        FCITX_LOG(Info) << result;
    }

    testHistoryCandidateBudget(model);
    return 0;
}
