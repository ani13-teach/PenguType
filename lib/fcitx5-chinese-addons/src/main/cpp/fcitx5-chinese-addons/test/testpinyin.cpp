/*
 * SPDX-FileCopyrightText: 2020~2020 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 */
#include "testdir.h"
#include "testfrontend_public.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/fdstreambuf.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/macros.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/testing.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addoninstance.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidateaction.h>
#include <fcitx/globalconfig.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/surroundingtext.h>
#include <fcitx/instance.h>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <istream>
#include <fstream>
#include <filesystem>
#include <optional>
#include <ostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace fcitx;

namespace {

std::unique_ptr<EventSourceTime> endTestEvent;
void testPunctuationPart2(Instance *instance);

int findCandidate(InputContext *ic, std::string_view word) {
    auto candList = ic->inputPanel().candidateList();
    for (int i = 0; i < candList->toBulk()->totalSize(); i++) {
        const auto &candidate = candList->toBulk()->candidateFromAll(i);
        if (candidate.text().toString() == word) {
            return i;
        }
    }
    return -1;
}

int findCandidateOrDie(InputContext *ic, std::string_view word) {
    auto index = findCandidate(ic, word);
    FCITX_ASSERT(index >= 0) << "Failed to find candidate " << word;
    return index;
}

void findAndSelectCandidate(InputContext *ic, std::string_view word) {
    auto candList = ic->inputPanel().candidateList();
    candList->toBulk()->candidateFromAll(findCandidateOrDie(ic, word)).select(ic);
}

void sendControlSpace(AddonInstance *testfrontend, InputContext *ic) {
    for (int i = 0; i < 2; i++) {
        testfrontend->call<ITestFrontend::keyEvent>(ic->uuid(),
                                                    Key("Control_L"), false);
        testfrontend->call<ITestFrontend::keyEvent>(
            ic->uuid(), Key("Control+space"), false);
        testfrontend->call<ITestFrontend::keyEvent>(ic->uuid(),
                                                    Key("Control+space"), true);
        testfrontend->call<ITestFrontend::keyEvent>(
            ic->uuid(), Key("Control+Control_L"), true);
        ic->reset();
    }
}

void setup(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin", true);
        FCITX_ASSERT(pinyin);
        auto defaultGroup = instance->inputMethodManager().currentGroup();
        defaultGroup.inputMethodList().clear();
        defaultGroup.inputMethodList().push_back(
            InputMethodGroupItem("keyboard-us"));
        defaultGroup.inputMethodList().push_back(
            InputMethodGroupItem("pinyin"));
        defaultGroup.inputMethodList().push_back(
            InputMethodGroupItem("shuangpin"));
        defaultGroup.setDefaultInputMethod("");
        instance->inputMethodManager().setGroup(std::move(defaultGroup));
    });
}

void testBasic(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        testfrontend->call<ITestFrontend::pushCommitExpectation>("俺");
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ni");
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ni");
        testfrontend->call<ITestFrontend::pushCommitExpectation>("你hao");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("`"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(
            uuid, Key(FcitxKey_BackSpace), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("s"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("1"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("Return"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("KP_Enter"),
                                                    false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        // Make a partial selection, we do search because the data might change.
        findAndSelectCandidate(ic, "你");
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("Return"), false);

        // Test switch input method.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("nihao");
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        sendControlSpace(testfrontend, ic);

        testfrontend->call<ITestFrontend::pushCommitExpectation>("你hao");
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        // Make a partial selection, we do search because the data might change.
        findAndSelectCandidate(ic, "你");
        sendControlSpace(testfrontend, ic);

        RawConfig config;
        config.setValueByPath("SwitchInputMethodBehavior",
                              "Commit default selection");
        pinyin->setConfig(config);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        auto sentence =
            ic->inputPanel().candidateList()->candidate(0).text().toString();
        testfrontend->call<ITestFrontend::pushCommitExpectation>(sentence);
        sendControlSpace(testfrontend, ic);

        config.setValueByPath("SwitchInputMethodBehavior", "Clear");
        pinyin->setConfig(config);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        sendControlSpace(testfrontend, ic);
    });
}

void testLanguageSwitch(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        RawConfig savedPinyinConfig;
        pinyin->getConfig()->save(savedPinyinConfig);
        RawConfig savedGlobalConfig;
        instance->globalConfig().save(savedGlobalConfig);
        auto savedGroup = instance->inputMethodManager().currentGroup();
        auto group = savedGroup;
        group.inputMethodList().clear();
        group.inputMethodList().push_back(InputMethodGroupItem("keyboard-us"));
        group.inputMethodList().push_back(InputMethodGroupItem("pinyin"));
        group.setDefaultInputMethod("pinyin");
        instance->inputMethodManager().setGroup(std::move(group));
        RawConfig globalConfig;
        globalConfig.setValueByPath("Hotkey/EnumerateSkipFirst", "True");
        instance->globalConfig().load(globalConfig, true);
        FCITX_ASSERT(instance->globalConfig().enumerateSkipFirst());
        RawConfig pinyinConfig;
        pinyinConfig.setValueByPath("SwitchInputMethodBehavior", "Clear");
        pinyinConfig.setValueByPath("Prediction", "False");
        pinyin->setConfig(pinyinConfig);

        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid = testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        ic->focusIn();
        instance->setCurrentInputMethod(ic, "pinyin", true);
        // Reproduce why the desktop enumeration API can silently do nothing
        // with the normal Chinese + English pair.
        instance->enumerate(true);
        FCITX_ASSERT(instance->inputMethod(ic) == "pinyin");

        int activations = 0;
        auto watcher = instance->watchEvent(
            EventType::InputContextInputMethodActivated,
            EventWatcherPhase::Default, [&](Event &event) {
                if (static_cast<InputMethodActivatedEvent &>(event).inputContext() == ic) {
                    ++activations;
                }
            });
        for (int i = 0; i < 3; ++i) {
            for (const auto *key : {"n", "i", "h", "a", "o"}) {
                testfrontend->call<ITestFrontend::keyEvent>(uuid, Key(key), false);
            }
            if (i == 1) {
                findAndSelectCandidate(ic, "你");
            }
            FCITX_ASSERT(!ic->inputPanel().preedit().empty() ||
                         !ic->inputPanel().clientPreedit().empty());
            // Same explicit active-context selection used by activateIme.
            instance->setCurrentInputMethod(ic, "keyboard-us", true);
            FCITX_ASSERT(instance->inputMethod(ic) == "keyboard-us");
            FCITX_ASSERT(ic->inputPanel().preedit().empty());
            FCITX_ASSERT(ic->inputPanel().clientPreedit().empty());
            instance->setCurrentInputMethod(ic, "pinyin", true);
            FCITX_ASSERT(instance->inputMethod(ic) == "pinyin");
        }
        FCITX_ASSERT(activations == 6); // real state changes notify the UI
        pinyin->setConfig(savedPinyinConfig);
        instance->globalConfig().load(savedGlobalConfig);
        instance->inputMethodManager().setGroup(std::move(savedGroup));
    });
}

void testVirtualBackspace(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        RawConfig savedConfig;
        pinyin->getConfig()->save(savedConfig);
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        ic->setCapabilityFlags(CapabilityFlag::Preedit);
        instance->setCurrentInputMethod(ic, "pinyin", true);
        auto send = [&](const Key &key) {
            return testfrontend->call<ITestFrontend::sendKeyEvent>(uuid, key,
                                                                  false);
        };
        auto type = [&]() {
            for (const auto *key : {"n", "i", "h", "a", "o"}) {
                FCITX_ASSERT(send(Key(key)));
            }
        };
        auto preedit = [&]() {
            auto text = ic->inputPanel().preedit().toString();
            if (text.empty()) {
                text = ic->inputPanel().clientPreedit().toString();
            }
            text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
            return text;
        };
        const Key backspace(FcitxKey_BackSpace, KeyState::Virtual);
        for (const auto *mode : {"No", "ComposingPinyin"}) {
            for (const auto *unselect : {"True", "False"}) {
                RawConfig config;
                config.setValueByPath("PreeditMode", mode);
                config.setValueByPath("PinyinInPreedit", "False");
                config.setValueByPath("BackSpaceToUnselect", unselect);
                config.setValueByPath("Prediction", "False");
                pinyin->setConfig(config);

                type();
                FCITX_ASSERT(preedit() == "nihao");
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "niha");
                // A zero cursor must not trap virtual backspace. Delete the
                // adjacent pending character, without jumping to the tail.
                FCITX_ASSERT(send(Key("Home")));
                FCITX_ASSERT(send(Key("BackSpace")));
                FCITX_ASSERT(preedit() == "niha"); // physical key unchanged
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "iha");
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "ha");
                FCITX_ASSERT(send(Key("Right")));
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "a");
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit().empty());
                FCITX_ASSERT(!send(backspace)); // editor receives next delete

                type();
                findAndSelectCandidate(ic, "你");
                FCITX_ASSERT(preedit() == "你hao");
                FCITX_ASSERT(send(Key("End")));
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "你ha"); // keep selected prefix
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "你h");
                // Existing engine behavior commits a fully selected prefix
                // when the last pending character disappears.
                testfrontend->call<ITestFrontend::pushCommitExpectation>("你");
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit().empty());
                FCITX_ASSERT(!send(backspace));

                type();
                findAndSelectCandidate(ic, "你");
                FCITX_ASSERT(send(Key("Home")));
                FCITX_ASSERT(send(backspace)); // undo prefix at its boundary
                FCITX_ASSERT(preedit() == "nihao");
                ic->reset();

                // Respect the unselect preference for physical keyboards.
                type();
                findAndSelectCandidate(ic, "你");
                FCITX_ASSERT(send(Key("End")));
                FCITX_ASSERT(send(Key("BackSpace")));
                FCITX_ASSERT(preedit() ==
                             (std::string_view(unselect) == "True" ? "nihao"
                                                                  : "你ha"));
                ic->reset();

                // Selecting a prefix and then typing more pending pinyin must
                // use the same delete path, not repeatedly undo the prefix.
                type();
                findAndSelectCandidate(ic, "你");
                FCITX_ASSERT(send(Key("m")));
                FCITX_ASSERT(preedit() == "你haom");
                FCITX_ASSERT(send(backspace));
                FCITX_ASSERT(preedit() == "你hao");
                ic->reset();
            }
        }
        pinyin->setConfig(savedConfig);
    });
}

void testPredictionBackspaceContextInvalidation(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        RawConfig savedConfig;
        pinyin->getConfig()->save(savedConfig);
        auto *frontend = instance->addonManager().addon("testfrontend");
        auto uuid = frontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        ic->setCapabilityFlags({CapabilityFlag::Preedit,
                                CapabilityFlag::SurroundingText});
        instance->setCurrentInputMethod(ic, "pinyin", true);
        auto send = [&](const Key &key) {
            return frontend->call<ITestFrontend::sendKeyEvent>(uuid, key, false);
        };
        for (const auto *behavior : {"Only Clear candidates",
                                    "Clear candidates & backspace",
                                    "Backspace when not using on-screen keyboard"}) {
            for (bool invalid : {false, true}) {
                for (bool virtualKey : {false, true}) {
                    RawConfig config;
                    config.setValueByPath("Prediction", "True");
                    config.setValueByPath("BackspaceBehaviorOnPrediction", behavior);
                    pinyin->setConfig(config);
                    ic->surroundingText().setText("前文", 2, 2);
                    ic->updateSurroundingText();
                    FCITX_ASSERT(send(Key("n")));
                    FCITX_ASSERT(send(Key("i")));
                    frontend->call<ITestFrontend::pushCommitExpectation>("你");
                    findAndSelectCandidate(ic, "你");
                    FCITX_ASSERT(ic->inputPanel().clientPreedit().empty());
                    FCITX_ASSERT(ic->inputPanel().candidateList() &&
                                 !ic->inputPanel().candidateList()->empty());
                    // Android can publish an unreliable snapshot immediately
                    // before a key (stale selection, unsupported editor, etc.).
                    if (invalid) {
                        ic->surroundingText().invalidate();
                    } else {
                        ic->surroundingText().setText("前文你", 3, 3);
                    }
                    ic->updateSurroundingText();
                    const bool accepted = send(Key(FcitxKey_BackSpace,
                        virtualKey ? KeyStates{KeyState::Virtual} : KeyStates{}));
                    const bool clearOnly = std::string_view(behavior) == "Only Clear candidates" ||
                        (std::string_view(behavior) == "Backspace when not using on-screen keyboard" && virtualKey);
                    FCITX_ASSERT(accepted == clearOnly);
                    FCITX_ASSERT(ic->inputPanel().empty());
                    // No implicit candidate commit. Subsequent backspaces
                    // must reach the editor without needing another letter.
                    for (int i = 0; i < 3; ++i) {
                        FCITX_ASSERT(!send(Key(FcitxKey_BackSpace, KeyState::Virtual)));
                        FCITX_ASSERT(ic->inputPanel().empty());
                    }
                    ic->reset();
                }
            }
        }
        // Losing learning context must not weaken privacy/lifecycle cleanup.
        for (int transition = 0; transition < 4; ++transition) {
            ic->setCapabilityFlags({CapabilityFlag::Preedit,
                                    CapabilityFlag::SurroundingText});
            ic->focusIn();
            ic->surroundingText().setText("前文", 2, 2);
            ic->updateSurroundingText();
            FCITX_ASSERT(send(Key("n")));
            FCITX_ASSERT(send(Key("i")));
            frontend->call<ITestFrontend::pushCommitExpectation>("你");
            findAndSelectCandidate(ic, "你");
            FCITX_ASSERT(ic->inputPanel().candidateList() &&
                         !ic->inputPanel().candidateList()->empty());
            switch (transition) {
            case 0:
                ic->setCapabilityFlags(CapabilityFlag::Sensitive);
                break;
            case 1:
                ic->setCapabilityFlags(CapabilityFlag::Password);
                break;
            case 2:
                ic->focusOut();
                ic->focusIn();
                break;
            case 3:
                ic->reset();
                break;
            }
            FCITX_ASSERT(ic->inputPanel().empty());
            FCITX_ASSERT(!send(Key(FcitxKey_BackSpace, KeyState::Virtual)));
            FCITX_ASSERT(ic->inputPanel().empty());
            ic->reset();
        }
        pinyin->setConfig(savedConfig);
    });
}

void testSelectByChar(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("g"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("g"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("z"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("u"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("b"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("g"), false);

        testfrontend->call<ITestFrontend::pushCommitExpectation>("你好主病");
        findAndSelectCandidate(ic, "你好");
        auto candidateIdx = findCandidateOrDie(ic, "公主");
        ic->inputPanel().candidateList()->toBulkCursor()->setGlobalCursorIndex(
            candidateIdx);
        // With default config, this should select "主".
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("]"), false);
        findAndSelectCandidate(ic, "病");
    });
}

void testUppercase(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::pushCommitExpectation>("Apple");

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("A"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("l"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("e"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("space"), false);

        testfrontend->call<ITestFrontend::pushCommitExpectation>("iPhone");

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("P"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("e"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("space"), false);
    });
}

void testForget(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        auto *candidateList = ic->inputPanel().candidateList().get();
        const auto &cand = candidateList->candidate(0);
        auto *actionable = candidateList->toActionable();
        FCITX_ASSERT(actionable);
        FCITX_ASSERT(actionable->hasAction(cand));
        auto actions = actionable->candidateActions(cand);
        FCITX_ASSERT(!actions.empty());
        FCITX_ASSERT(actions[0].id() == 0);
        actionable->triggerAction(cand, 0);
        FCITX_ASSERT(ic->inputPanel().candidateList());
    });
}

void testActionInStrokeFilter(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        // Target ppp for 彡
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        auto *candidateList = ic->inputPanel().candidateList().get();
        findCandidateOrDie(ic, "彡");
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("`"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        candidateList = ic->inputPanel().candidateList().get();
        FCITX_ASSERT(findCandidate(ic, "彡") < 0);
        int index = findCandidateOrDie(ic, "䫠");
        const auto &cand = candidateList->candidate(index);
        auto *actionable = candidateList->toActionable();
        FCITX_ASSERT(actionable);
        FCITX_ASSERT(actionable->hasAction(cand));
        auto actions = actionable->candidateActions(cand);
        FCITX_ASSERT(!actions.empty());
        FCITX_ASSERT(actions[0].id() == 0);
        actionable->triggerAction(cand, 0);
        FCITX_ASSERT(ic->inputPanel().candidateList());
    });
}

void testPinyinTabFilter(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        FCITX_ASSERT(pinyin);
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("x"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("a"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        findCandidateOrDie(ic, "西安");
        auto *tabbed = ic->inputPanel().candidateList()->toTabbed();
        FCITX_ASSERT(tabbed);
        auto actionSpan = tabbed->tabActions();
        std::vector<CandidateAction> actions{actionSpan.begin(),
                                             actionSpan.end()};
        std::vector<std::string> names;
        names.reserve(actions.size());
        for (const auto &action : actions) {
            names.push_back(action.text());
        }

        auto indexOf = [&names](std::string_view name) {
            auto it = std::ranges::find(names, name);
            FCITX_ASSERT(it != names.end());
            return std::distance(names.begin(), it);
        };

        const auto xiAction = actions[indexOf("xi")];
        const auto singleAction = actions[indexOf("单字")];
        const auto strokeAction = actions[indexOf("笔画")];

        auto checkedActionsAre = [tabbed](std::initializer_list<int> ids) {
            std::unordered_set<int> checkedIds;
            for (const auto &action : tabbed->tabActions()) {
                if (action.isChecked()) {
                    checkedIds.insert(action.id());
                }
            }
            return checkedIds == std::unordered_set<int>{ids};
        };

        FCITX_ASSERT(actions[0].text() == "xian");
        tabbed->triggerTabAction(actions[0].id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({actions[0].id()}));

        // Trigger same action again should uncheck it.
        tabbed->triggerTabAction(actions[0].id());
        FCITX_ASSERT(findCandidate(ic, "西安") >= 0);
        FCITX_ASSERT(checkedActionsAre({}));

        FCITX_ASSERT(xiAction.text() == "xi");
        tabbed->triggerTabAction(xiAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") >= 0);
        FCITX_ASSERT(checkedActionsAre({xiAction.id()}));

        // Pinyin and single char can be checked at the same time.
        FCITX_ASSERT(singleAction.text() == "单字");
        tabbed->triggerTabAction(singleAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({xiAction.id(), singleAction.id()}));

        // Trigger single char action again should only uncheck itself.
        tabbed->triggerTabAction(singleAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") >= 0);
        FCITX_ASSERT(checkedActionsAre({xiAction.id()}));

        tabbed->triggerTabAction(singleAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({xiAction.id(), singleAction.id()}));

        // Trigger pinyin action again should only uncheck itself.
        tabbed->triggerTabAction(xiAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({singleAction.id()}));

        // Stroke action should not uncheck single char action.
        tabbed->triggerTabAction(strokeAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({}));

        actionSpan = tabbed->tabActions();
        actions = {actionSpan.begin(), actionSpan.end()};
        FCITX_ASSERT(actions.size() >= 2);
        FCITX_ASSERT(actions[actions.size() - 2].isSeparator());
        FCITX_ASSERT(actions.back().text() == "返回");
        tabbed->triggerTabAction(actions.back().id());
        FCITX_ASSERT(findCandidate(ic, "西安") < 0);
        FCITX_ASSERT(checkedActionsAre({singleAction.id()}));

        // Trigger single char action again should uncheck it.
        tabbed->triggerTabAction(singleAction.id());
        FCITX_ASSERT(findCandidate(ic, "西安") >= 0);
        FCITX_ASSERT(checkedActionsAre({}));
    });
}

void testPin(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("t"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("o"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("g"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("y"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("i"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("n"), false);
        auto index1 = findCandidateOrDie(ic, "同音");
        auto index2 = findCandidateOrDie(ic, "痛饮");
        const auto oldIndex1 = index1;
        const auto oldIndex2 = index2;
        FCITX_INFO() << "同音:" << index1 << " "
                     << "痛饮:" << index2;
        {
            auto *candidateList = ic->inputPanel().candidateList().get();
            // Pin the one that is after.
            const auto &cand =
                candidateList->candidate(std::max(index1, index2));
            auto *actionable = candidateList->toActionable();
            FCITX_ASSERT(actionable);
            FCITX_ASSERT(actionable->hasAction(cand));
            auto actions = actionable->candidateActions(cand);
            FCITX_ASSERT(!actions.empty());
            FCITX_ASSERT(std::ranges::any_of(
                actions, [](const auto &a) { return a.id() == 1; }));
            FCITX_ASSERT(!std::ranges::any_of(
                actions, [](const auto &a) { return a.id() == 2; }));
            // This is pin action, 痛饮 should be pined to head.
            actionable->triggerAction(cand, 1);
        }
        index1 = findCandidateOrDie(ic, "同音");
        index2 = findCandidateOrDie(ic, "痛饮");
        FCITX_INFO() << "同音:" << index1 << " "
                     << "痛饮:" << index2;
        FCITX_ASSERT(index1 != oldIndex1);
        FCITX_ASSERT(index2 != oldIndex2);
        FCITX_ASSERT(std::min(index1, index2) == 0);

        {
            auto *candidateList = ic->inputPanel().candidateList().get();
            const auto &candNew = candidateList->candidate(index2);
            auto *actionable = candidateList->toActionable();
            FCITX_ASSERT(actionable);
            FCITX_ASSERT(actionable->hasAction(candNew));
            auto actions = actionable->candidateActions(candNew);
            FCITX_ASSERT(!actions.empty());
            // Check if deletable action is there.
            FCITX_ASSERT(std::ranges::any_of(
                actions, [](const auto &a) { return a.id() == 2; }));
            // This is delete custom phrase action, 痛饮 should be pined to
            // head.
            actionable->triggerAction(candNew, 2);
        }
        index1 = findCandidateOrDie(ic, "同音");
        index2 = findCandidateOrDie(ic, "痛饮");
        FCITX_INFO() << "同音:" << index1 << " "
                     << "痛饮:" << index2;
        FCITX_ASSERT(index1 == oldIndex1);
        FCITX_ASSERT(index2 == oldIndex2);
    });
}

void testCandidateSelectionKeepsOriginalIndex(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        for (const auto key : {"t", "o", "n", "g", "y", "i", "n"}) {
            testfrontend->call<ITestFrontend::keyEvent>(uuid, Key(key), false);
        }
        const auto index = findCandidateOrDie(ic, "痛饮");
        testfrontend->call<ITestFrontend::pushCommitExpectation>("痛饮");
        ic->inputPanel().candidateList()->toBulk()->candidateFromAll(index).select(
            ic);
        FCITX_ASSERT(!ic->inputPanel().candidateList() ||
                     ic->inputPanel().candidateList()->empty());
    });
}

void testPersonalizationClosedLoop(Instance *instance,
                                   const std::filesystem::path &fixtureRoot) {
    instance->eventDispatcher().schedule([instance, fixtureRoot]() {
        auto *pinyin = instance->addonManager().addon("pinyin");
        auto *frontend = instance->addonManager().addon("testfrontend");
        auto uuid = frontend->call<ITestFrontend::createInputContext>("personalization");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);
        RawConfig config;
        config.setValueByPath("Prediction", "False");
        config.setValueByPath("SpellEnabled", "False");
        config.setValueByPath("WordCandidateLimit", "0");
        pinyin->setConfig(config);
        // Earlier key tests must not supply real decoder learning to this fixture.
        pinyin->setSubConfig("clearalldict", RawConfig{});
        const auto type = [&](std::string_view input) {
            for (char key : input) {
                frontend->call<ITestFrontend::keyEvent>(uuid, Key(std::string(1, key)), false);
            }
        };
        const auto select = [&](std::string_view text, std::string_view committed = {}) {
            frontend->call<ITestFrontend::pushCommitExpectation>(
                std::string(committed.empty() ? text : committed));
            findAndSelectCandidate(ic, text);
        };
        const auto snapshot = [&]() {
            std::ostringstream out;
            FCITX_ASSERT(pinyin->callWithSignature<bool(std::ostream &)>(
                "PinyinEngine::writePreferences", out));
            return out.str();
        };
        const auto learningSnapshot = [&]() {
            std::ostringstream out;
            FCITX_ASSERT(pinyin->callWithSignature<bool(std::ostream &)>(
                "PinyinEngine::writeLearningState", out));
            return out.str();
        };
        const auto preferenceScore = [&](const std::string &text) {
            return pinyin->callWithSignature<float(InputContext *, const std::string &)>(
                "PinyinEngine::candidatePreferenceScore", ic, text);
        };
        const auto hex = [](std::string_view text) {
            const char *digits = "0123456789abcdef";
            std::string result;
            for (unsigned char c : text) {
                result += digits[c >> 4];
                result += digits[c & 15];
            }
            return result;
        };
        const auto lasting = [&](std::string_view wire, std::string_view input,
                                  std::string_view text) {
            std::istringstream lines{std::string(wire)};
            std::string line;
            unsigned total = 0;
            bool records = false;
            while (std::getline(lines, line)) {
                if (line.starts_with("R ")) { records = true; continue; }
                if (line.starts_with("G ")) { break; }
                if (!records) { continue; }
                std::istringstream record(line);
                std::string raw, word, code, scheme;
                unsigned kind, count, recent, weak, units, age, derived;
                uint64_t sequence;
                if (record >> raw >> word >> code >> scheme >> kind >> count >> recent >> sequence >> weak
                           >> units >> age >> derived) {
                    if (raw == hex(input) && word == hex(text)) { total += count + derived; }
                }
            }
            return total;
        };
        const auto contextSupport = [](std::string_view wire) {
            std::istringstream lines{std::string(wire)};
            std::string line;
            unsigned total = 0;
            bool contexts = false;
            while (std::getline(lines, line)) {
                if (line.starts_with("C ")) { contexts = true; continue; }
                if (line.starts_with("L ")) { break; }
                if (!contexts) { continue; }
                std::istringstream entry(line);
                std::string raw, word, code, scheme, context;
                unsigned kind, support, recent;
                if (entry >> raw >> word >> code >> scheme >> kind >> context >> support >> recent) {
                    total += support;
                }
            }
            return total;
        };
        const auto contextToken = [&](std::string_view text) {
            uint64_t hash = UINT64_C(14695981039346656037);
            for (unsigned char c : text) {
                hash = (hash ^ c) * UINT64_C(1099511628211);
            }
            const char *digits = "0123456789abcdef";
            std::string key(16, '0');
            for (size_t i = 0; i < 16; ++i) {
                key[15 - i] = digits[hash & 15];
                hash >>= 4;
            }
            return hex(key);
        };

        // A full-input choice does not manufacture mixed/abbreviated counts.
        const std::string pharmacy = "\u5236\u836f";
        type("zhiy");
        const auto mixedRankBefore = findCandidateOrDie(ic, pharmacy);
        const auto mixedScoreBefore = preferenceScore(pharmacy);
        FCITX_ASSERT(mixedRankBefore > 0);
        ic->reset();
        type("zhiyao");
        FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString()
                     == "\u53ea\u8981");
        select(pharmacy);
        type("zhiy");
        FCITX_ASSERT(preferenceScore(pharmacy) == mixedScoreBefore);
        // Shared pronunciation and real history may move the visible entry,
        // but must not manufacture an active count for another input spelling.
        findCandidateOrDie(ic, pharmacy);
        FCITX_ASSERT(lasting(snapshot(), "zhiy", pharmacy) == 0);
        auto *pharmacyList = ic->inputPanel().candidateList().get();
        pharmacyList->toActionable()->triggerAction(
            pharmacyList->toBulk()->candidateFromAll(findCandidateOrDie(ic, pharmacy)), 0);
        FCITX_ASSERT(lasting(snapshot(), "zhiyao", pharmacy) == 1);
        ic->reset();
        type("zhiyao");
        FCITX_ASSERT(findCandidateOrDie(ic, pharmacy) < 5);
        FCITX_ASSERT(preferenceScore(pharmacy) == 1.0F);
        pharmacyList = ic->inputPanel().candidateList().get();
        pharmacyList->toActionable()->triggerAction(
            pharmacyList->toBulk()->candidateFromAll(findCandidateOrDie(ic, pharmacy)), 0);
        FCITX_ASSERT(lasting(snapshot(), "zhiyao", pharmacy) == 0);
        ic->reset();

        // Fixed fixture orders make the visible defaults reproducible. Matching
        // custom phrases are merged with real native candidates and keep their parts.
        const std::string dian = "\u7535", ying = "\u5f71", movie = dian + ying;
        type("dianying");
        FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString() == movie);
        FCITX_ASSERT(findCandidateOrDie(ic, dian) > 0);
        const auto movieScoreBefore = preferenceScore(movie);
        const auto beforeComposition = snapshot();
        FCITX_ASSERT(lasting(beforeComposition, "dianying", movie) == 0);
        findAndSelectCandidate(ic, dian);
        FCITX_ASSERT(snapshot() == beforeComposition);
        FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString() == ying);
        select(ying, movie);
        const auto composed = snapshot();
        FCITX_ASSERT(lasting(composed, "dianying", movie) == 1);
        FCITX_ASSERT(lasting(composed, "dian", dian) == 1);
        FCITX_ASSERT(lasting(composed, "ying", ying) == 1);
        type("dianying");
        // Two reliable real selections immediately create a derived phrase.
        FCITX_ASSERT(preferenceScore(movie) > movieScoreBefore);
        ic->reset();

        // Both template files are loaded; neither custom-only order-1 entry
        // may take a hard slot before it earns actual alternative selections.
        type("nh");
        FCITX_ASSERT(findCandidateOrDie(ic, "模板甲") > 0);
        FCITX_ASSERT(findCandidateOrDie(ic, "模板乙") > 0);
        const auto beforeTemplate = findCandidateOrDie(ic, "模板甲");
        select("模板甲");
        type("nh");
        FCITX_ASSERT(findCandidateOrDie(ic, "模板甲") < 5);
        auto undoList = ic->inputPanel().candidateList();
        const auto &undoCandidate = undoList->toBulk()->candidateFromAll(findCandidateOrDie(ic, "模板甲"));
        bool undoAvailable = false;
        for (const auto &action : undoList->toActionable()->candidateActions(undoCandidate)) {
            if (action.id() == 3) { undoAvailable = true; }
        }
        FCITX_ASSERT(undoAvailable);
        undoList->toActionable()->triggerAction(undoCandidate, 3);
        FCITX_ASSERT(lasting(snapshot(), "nh", "模板甲") == 0);
        FCITX_ASSERT(findCandidateOrDie(ic, "模板甲") == beforeTemplate);
        ic->reset();
        for (int i = 0; i < 4; ++i) {
            type("nh");
            select("模板甲");
        }
        type("nh");
        FCITX_ASSERT(findCandidateOrDie(ic, "模板甲") < beforeTemplate);
        auto *list = ic->inputPanel().candidateList().get();
        const auto &templateB = list->toBulk()->candidateFromAll(findCandidateOrDie(ic, "模板乙"));
        list->toActionable()->triggerAction(templateB, 1);
        FCITX_ASSERT(findCandidateOrDie(ic, "模板乙") == 0);
        list = ic->inputPanel().candidateList().get();
        list->toActionable()->triggerAction(list->candidate(0), 2);
        list = ic->inputPanel().candidateList().get();
        const auto &templateA = list->toBulk()->candidateFromAll(findCandidateOrDie(ic, "模板甲"));
        list->toActionable()->triggerAction(templateA, 2);
        ic->reset();

        // Keep multiple abbreviated identities, then select a real candidate
        // after personalization has changed the displayed list permutation.
        for (const auto *text : {"南海", "农户", "南海"}) {
            type("nh");
            select(text);
        }
        type("nh");
        findCandidateOrDie(ic, "南海");
        findCandidateOrDie(ic, "农户");
        select("南海");
        auto learned = snapshot();
        FCITX_ASSERT(learned.find(hex("南海")) != std::string::npos);
        FCITX_ASSERT(learned.find(hex("农户")) != std::string::npos);
        type("nh");
        auto featurelessList = ic->inputPanel().candidateList();
        const auto previousDefault = featurelessList->candidate(0).text().toString();
        const std::string featurelessChoice = previousDefault == "南海" ? "农户" : "南海";
        const auto beforeFeatureless = lasting(snapshot(), "nh", featurelessChoice);
        const auto nativeIndex = findCandidateOrDie(ic, featurelessChoice);
        FCITX_ASSERT(nativeIndex > 0 && featurelessChoice != previousDefault);
        const auto *nativeCandidate =
            &featurelessList->toBulk()->candidateFromAll(nativeIndex);
        // Retain the real candidates and their decoder idx; only the displayed
        // default is featureless. Uppercase spelling does not promise Chinese.
        FCITX_ASSERT(featurelessList->toModifiable());
        featurelessList->toModifiable()->insert(
            0, std::make_unique<DisplayOnlyCandidateWord>(Text("featureless")));
        auto *featurelessTabbed = featurelessList->toTabbed();
        FCITX_ASSERT(featurelessTabbed);
        std::optional<int> featurelessSingleId;
        for (const auto &action : featurelessTabbed->tabActions()) {
            if (action.text() == "单字") { featurelessSingleId = action.id(); }
        }
        FCITX_ASSERT(featurelessSingleId);
        // Turning the existing filter on and off refreshes the list-owned
        // shared default snapshot through production updateFilter().
        featurelessTabbed->triggerTabAction(*featurelessSingleId);
        featurelessTabbed->triggerTabAction(*featurelessSingleId);
        FCITX_ASSERT(ic->inputPanel().candidateList() == featurelessList);
        const auto &first = featurelessList->candidate(0);
        FCITX_ASSERT(first.text().toString() == "featureless");
        FCITX_ASSERT(dynamic_cast<const DisplayOnlyCandidateWord *>(&first));
        FCITX_ASSERT(findCandidateOrDie(ic, featurelessChoice) == nativeIndex + 1);
        FCITX_ASSERT(&featurelessList->toBulk()->candidateFromAll(nativeIndex + 1)
                     == nativeCandidate);
        select(featurelessChoice);
        FCITX_ASSERT(lasting(snapshot(), "nh", featurelessChoice) == beforeFeatureless + 1);
        config.setValueByPath("SpellEnabled", "False");
        pinyin->setConfig(config);

        // Real prefix and suffix choices learn independently; atomic parts
        // cannot promote the synthetic whole sentence.
        for (int i = 0; i < 4; ++i) {
            type("nihao");
            findAndSelectCandidate(ic, "你");
            select("号", "你号");
        }
        learned = snapshot();
        FCITX_ASSERT(learned.find(hex("hao") + " " + hex("号")) != std::string::npos);
        FCITX_ASSERT(lasting(learned, "hao", "号") > 0);
        FCITX_ASSERT(lasting(learned, "ni", "你") > 0);
        type("nihao");
        findCandidateOrDie(ic, "你号");
        FCITX_ASSERT(lasting(learned, "nihao", "你号") > 0);
        // Forget the whole sentence removes its local hao -> 号 support too,
        // while unrelated abbreviated preferences survive. Selection can relearn.
        const auto unrelatedLasting = lasting(snapshot(), "nh", "农户");
        auto *forgetList = ic->inputPanel().candidateList().get();
        forgetList->toActionable()->triggerAction(
            forgetList->toBulk()->candidateFromAll(findCandidateOrDie(ic, "你号")), 0);
        FCITX_ASSERT(lasting(snapshot(), "hao", "号") == 0);
        FCITX_ASSERT(lasting(snapshot(), "nh", "农户") == unrelatedLasting);
        ic->reset();
        type("hao");
        findCandidateOrDie(ic, "号");
        FCITX_ASSERT(preferenceScore("号") == 0.0F);
        ic->reset();
        type("nihao");
        findAndSelectCandidate(ic, "你");
        select("号", "你号");
        type("hao");
        FCITX_ASSERT(preferenceScore("号") > 0.0F);
        ic->reset();
        type("nihao");
        select("你号");

        // Extracting a character from a non-default whole candidate is not a
        // real pronunciation-bearing selection of that extracted character.
        for (const auto &key : {"[", "]"}) {
            type("nihao");
            auto charList = ic->inputPanel().candidateList();
            const auto phrase = charList->candidate(0).text().toString() == "你好"
                ? "你号" : "你好";
            const auto phraseIndex = findCandidateOrDie(ic, phrase);
            FCITX_ASSERT(phraseIndex > 0);
            charList->toBulkCursor()->setGlobalCursorIndex(phraseIndex);
            const std::string committed = std::string_view(key) == "[" ? "你"
                : std::string_view(phrase) == "你好" ? "好" : "号";
            const auto beforeCharacter = snapshot();
            frontend->call<ITestFrontend::pushCommitExpectation>(committed);
            frontend->call<ITestFrontend::keyEvent>(uuid, Key(key), false);
            FCITX_ASSERT(snapshot() == beforeCharacter);
            FCITX_ASSERT(lasting(snapshot(), "nihao", committed) == 0);
            ic->reset();
        }

        // Delete a custom phrase that was merged with a native candidate must
        // forget the encoded native identity, rather than an unencoded guess.
        type("nh");
        const std::string deleteTarget =
            ic->inputPanel().candidateList()->candidate(0).text().toString() == "农户"
                ? "南海" : "农户";
        select(deleteTarget);
        type("nh");
        FCITX_ASSERT(preferenceScore(deleteTarget) > 0.0F);
        auto *deleteList = ic->inputPanel().candidateList().get();
        deleteList->toActionable()->triggerAction(
            deleteList->toBulk()->candidateFromAll(findCandidateOrDie(ic, deleteTarget)), 1);
        deleteList = ic->inputPanel().candidateList().get();
        FCITX_ASSERT(deleteList->candidate(0).text().toString() == deleteTarget);
        deleteList->toActionable()->triggerAction(deleteList->candidate(0), 2);
        FCITX_ASSERT(preferenceScore(deleteTarget) == 0.0F);
        FCITX_ASSERT(lasting(snapshot(), "nh", deleteTarget) == 0);
        select(deleteTarget);
        type("nh");
        FCITX_ASSERT(preferenceScore(deleteTarget) > 0.0F);
        ic->reset();

        // Direct selection remains active after filtering, including the first item.
        const auto filterSingles = [&]() {
            auto *tabbed = ic->inputPanel().candidateList()->toTabbed();
            FCITX_ASSERT(tabbed);
            std::optional<int> singleId;
            for (const auto &action : tabbed->tabActions()) {
                if (action.text() == "单字") { singleId = action.id(); }
            }
            FCITX_ASSERT(singleId);
            tabbed->triggerTabAction(*singleId);
        };
        type("nihao");
        const auto originalDefault = ic->inputPanel().candidateList()->candidate(0).text().toString();
        const auto filteredDefaultBefore = lasting(snapshot(), "ni", "你");
        filterSingles();
        FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString() == "你");
        FCITX_ASSERT(originalDefault != "你");
        findAndSelectCandidate(ic, "你");
        const auto remainder = ic->inputPanel().candidateList()->candidate(0).text().toString();
        select(remainder, "你" + remainder);
        FCITX_ASSERT(lasting(snapshot(), "ni", "你") == filteredDefaultBefore + 1);
        type("nihao");
        filterSingles();
        const auto alternativeBefore = lasting(snapshot(), "ni", "尼");
        FCITX_ASSERT(findCandidateOrDie(ic, "尼") > 0);
        findAndSelectCandidate(ic, "尼");
        const auto alternativeRemainder = ic->inputPanel().candidateList()->candidate(0).text().toString();
        frontend->call<ITestFrontend::pushCommitExpectation>("尼" + alternativeRemainder);
        ic->inputPanel().candidateList()->candidate(0).select(ic);
        FCITX_ASSERT(lasting(snapshot(), "ni", "尼") > alternativeBefore);

        // Pinyin-tab filtering also changes the actual complete default.
        type("xian");
        const auto beforeTabDefault = ic->inputPanel().candidateList()->candidate(0).text().toString();
        auto *tabbed = ic->inputPanel().candidateList()->toTabbed();
        FCITX_ASSERT(tabbed);
        std::optional<int> xiId;
        for (const auto &action : tabbed->tabActions()) {
            if (action.text() == "xi") { xiId = action.id(); }
        }
        FCITX_ASSERT(xiId);
        tabbed->triggerTabAction(*xiId);
        const auto tabDefault = ic->inputPanel().candidateList()->candidate(0).text().toString();
        FCITX_ASSERT(tabDefault == "西安" && tabDefault != beforeTabDefault);
        const auto tabLasting = lasting(snapshot(), "xian", tabDefault);
        select(tabDefault);
        FCITX_ASSERT(lasting(snapshot(), "xian", tabDefault) == tabLasting + 1);

        // Stroke filtering resets to page zero and uses that filtered first
        // entry as default. Paging away and back must preserve this identity.
        type("hao");
        const auto beforeStrokeDefault = ic->inputPanel().candidateList()->candidate(0).text().toString();
        tabbed = ic->inputPanel().candidateList()->toTabbed();
        FCITX_ASSERT(tabbed);
        std::optional<int> strokeId;
        for (const auto &action : tabbed->tabActions()) {
            if (action.text() == "笔画") { strokeId = action.id(); }
        }
        FCITX_ASSERT(strokeId);
        tabbed->triggerTabAction(*strokeId);
        std::optional<int> horizontalId;
        for (const auto &action : tabbed->tabActions()) {
            if (action.text() == "一") { horizontalId = action.id(); }
        }
        FCITX_ASSERT(horizontalId);
        tabbed->triggerTabAction(*horizontalId);
        auto filteredList = ic->inputPanel().candidateList();
        const auto strokeDefault = filteredList->candidate(0).text().toString();
        FCITX_ASSERT(strokeDefault != beforeStrokeDefault);
        const auto strokeLasting = lasting(snapshot(), "hao", strokeDefault);
        if (filteredList->toPageable()->hasNext()) {
            filteredList->toPageable()->next();
            filteredList->toPageable()->prev();
        }
        FCITX_ASSERT(filteredList->candidate(0).text().toString() == strokeDefault);
        select(strokeDefault);
        FCITX_ASSERT(lasting(snapshot(), "hao", strokeDefault) == strokeLasting + 1);

        // A real template counterpart retains its rank even at order 3.
        type("shangtou");
        const int nativeRank = findCandidateOrDie(ic, "上头");
        ic->reset();
        {
            std::ofstream out(fixtureRoot / "test/personalization/pinyin/customphrase");
            out << "nh,1=模板甲\nnh,1=模板乙\nshangtou,3=上头\n";
            out.flush();
            FCITX_ASSERT(out);
        }
        pinyin->setSubConfig("customphrase", RawConfig{});
        type("shangtou");
        FCITX_ASSERT(findCandidateOrDie(ic, "上头") == nativeRank);
        ic->reset();

        // Use a small native limit so the three unlearned templates are all
        // below the sole full native. Their tail order must be score-descending,
        // and equal scores preserve the customphrase declaration order.
        config.setValueByPath("WordCandidateLimit", "1");
        config.setValueByPath("Number of sentence", "1");
        pinyin->setConfig(config);
        pinyin->setSubConfig("clearalldict", RawConfig{});
        {
            std::ofstream out(fixtureRoot / "test/personalization/pinyin/customphrase");
            out.flush();
            FCITX_ASSERT(out);
        }
        pinyin->setSubConfig("customphrase", RawConfig{});
        type("nh");
        std::vector<std::string> nativeOrder;
        std::vector<std::string> nativeComments;
        auto nativeList = ic->inputPanel().candidateList();
        for (int i = 0; i < nativeList->toBulk()->totalSize(); ++i) {
            const auto &candidate = nativeList->toBulk()->candidateFromAll(i);
            nativeOrder.push_back(candidate.text().toString());
            nativeComments.push_back(candidate.comment().toString());
        }
        FCITX_ASSERT(nativeOrder.size() >= 2);
        // Text alone is not an identity: e.g. 南 has multiple pronunciations.
        // Match the displayed reading and occurrence, retaining every original
        // candidate (including symbols) in the strict permutation assertion.
        const auto findNativeCandidate = [&](size_t index) {
            size_t occurrence = 0;
            for (size_t i = 0; i < index; ++i) {
                if (nativeOrder[i] == nativeOrder[index] &&
                    nativeComments[i] == nativeComments[index]) {
                    ++occurrence;
                }
            }
            auto current = ic->inputPanel().candidateList();
            for (int i = 0; i < current->toBulk()->totalSize(); ++i) {
                const auto &candidate = current->toBulk()->candidateFromAll(i);
                if (candidate.text().toString() == nativeOrder[index] &&
                    candidate.comment().toString() == nativeComments[index]) {
                    if (occurrence == 0) { return i; }
                    --occurrence;
                }
            }
            FCITX_ASSERT(false) << "Missing native candidate " << nativeOrder[index]
                                << " " << nativeComments[index];
            return -1;
        };
        ic->reset();
        {
            std::ofstream out(fixtureRoot / "test/personalization/pinyin/customphrase");
            out << "nh,1=" << nativeOrder[0] << '\n'
                << "nh,2=固定次项\nnh,1000=尾部高\n"
                << "nh,1001=尾部等甲\nnh,1001=尾部等乙\n";
            out.flush();
            FCITX_ASSERT(out);
        }
        pinyin->setSubConfig("customphrase", RawConfig{});
        type("nh");
        FCITX_ASSERT(findNativeCandidate(0) == 0);
        const auto fixedRank = findCandidateOrDie(ic, "固定次项");
        FCITX_ASSERT(fixedRank < findNativeCandidate(1));
        FCITX_ASSERT(fixedRank < findCandidateOrDie(ic, "尾部高"));
        FCITX_ASSERT(findCandidateOrDie(ic, "尾部高") > 0);
        FCITX_ASSERT(findCandidateOrDie(ic, "尾部高") < findCandidateOrDie(ic, "尾部等甲"));
        FCITX_ASSERT(findCandidateOrDie(ic, "尾部等甲") < findCandidateOrDie(ic, "尾部等乙"));
        int previousNative = -1;
        for (size_t i = 0; i < nativeOrder.size(); ++i) {
            const int rank = findNativeCandidate(i);
            FCITX_ASSERT(rank > previousNative)
                << "native word=" << nativeOrder[i] << " reading=" << nativeComments[i]
                << " rank=" << rank << " previous=" << previousNative;
            previousNative = rank;
        }
        auto *mixedList = ic->inputPanel().candidateList().get();
        mixedList->toActionable()->triggerAction(
            mixedList->toBulk()->candidateFromAll(findCandidateOrDie(ic, "尾部等乙")), 1);
        FCITX_ASSERT(findCandidateOrDie(ic, "尾部等乙") == 0);
        FCITX_ASSERT(findCandidateOrDie(ic, "固定次项") < findNativeCandidate(1));
        mixedList = ic->inputPanel().candidateList().get();
        mixedList->toActionable()->triggerAction(mixedList->candidate(0), 2);
        ic->reset();
        config.setValueByPath("WordCandidateLimit", "0");
        config.setValueByPath("Number of sentence", "2");
        pinyin->setConfig(config);
        // Restore fixture phrases before continuing the context tests.
        {
            std::ofstream out(fixtureRoot / "test/personalization/pinyin/customphrase");
            out << "nh,1=模板甲\nnh,1=模板乙\nshangtou,3=上头\n";
            out.flush();
            FCITX_ASSERT(out);
        }
        pinyin->setSubConfig("customphrase", RawConfig{});

        // Surrounding updates do not rerank the active list; only opaque context hashes persist.
        ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
        ic->surroundingText().setText("场景甲", 3, 3);
        ic->updateSurroundingText();
        type("nh");
        auto candidates = ic->inputPanel().candidateList();
        const auto defaultText = candidates->candidate(0).text().toString();
        ic->surroundingText().setText("场景乙", 3, 3);
        ic->updateSurroundingText();
        FCITX_ASSERT(ic->inputPanel().candidateList() == candidates);
        FCITX_ASSERT(candidates->candidate(0).text().toString() == defaultText);
        select(defaultText == "农户" ? "南海" : "农户");
        learned = snapshot();
        FCITX_ASSERT(learned.find(contextToken("场景甲")) != std::string::npos);
        FCITX_ASSERT(learned.find(contextToken("场景乙")) == std::string::npos);
        type("nh");
        const auto contextBDefault = ic->inputPanel().candidateList()->candidate(0).text().toString();
        select(contextBDefault == "南海" ? "农户" : "南海");
        learned = snapshot();
        FCITX_ASSERT(learned.find(contextToken("场景乙")) != std::string::npos);
        FCITX_ASSERT(learned.find(hex("场景甲")) == std::string::npos);
        FCITX_ASSERT(learned.find(hex("场景乙")) == std::string::npos);

        const auto beforeInvalid = contextSupport(snapshot());
        ic->surroundingText().invalidate();
        ic->updateSurroundingText();
        type("nh");
        select("农户");
        FCITX_ASSERT(contextSupport(snapshot()) == beforeInvalid);
        // Sensitive input must not score/observe or serialize any new context.
        ic->setCapabilityFlags({CapabilityFlag::SurroundingText, CapabilityFlag::Sensitive});
        const auto beforeSensitive = snapshot();
        ic->surroundingText().setText("禁止记录", 4, 4);
        ic->updateSurroundingText();
        type("nh");
        select("南海");
        FCITX_ASSERT(snapshot() == beforeSensitive);
        config.setValueByPath("Prediction", "True");
        pinyin->setConfig(config);
        // Exercise addon privacy while password input methods are allowed by
        // the existing core option. Otherwise Password deactivates pinyin and
        // clears its candidates before this composition can be completed.
        RawConfig savedGlobalConfig;
        instance->globalConfig().save(savedGlobalConfig);
        RawConfig passwordConfig;
        passwordConfig.setValueByPath("Behavior/AllowInputMethodForPassword", "True");
        instance->globalConfig().load(passwordConfig, true);
        FCITX_ASSERT(instance->globalConfig().allowInputMethodForPassword());
        for (const auto &[startSensitive, sensitiveFlag] :
             std::vector<std::pair<bool, CapabilityFlag>>{
                 {false, CapabilityFlag::Sensitive}, {true, CapabilityFlag::Sensitive},
                 {false, CapabilityFlag::Password}, {true, CapabilityFlag::Password}}) {
            // Preserve a selected prefix across flag transitions. Both paths
            // finish while normal, but the entire combination stays tainted.
            ic->setCapabilityFlags(startSensitive
                ? CapabilityFlags{CapabilityFlag::SurroundingText, sensitiveFlag}
                : CapabilityFlags{CapabilityFlag::SurroundingText});
            FCITX_ASSERT(instance->inputMethod(ic) == "pinyin");
            const auto beforeTaintedPreferences = snapshot();
            const auto beforeTaintedLearning = learningSnapshot();
            type("nihao");
            findAndSelectCandidate(ic, "你");
            if (!startSensitive) {
                ic->setCapabilityFlags({CapabilityFlag::SurroundingText, sensitiveFlag});
                FCITX_ASSERT(instance->inputMethod(ic) == "pinyin");
            }
            ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
            ic->surroundingText().setText("敏感后快照", 5, 5);
            ic->updateSurroundingText();
            FCITX_ASSERT(preferenceScore("号") == 0.0F);
            select("号", "你号");
            FCITX_ASSERT(snapshot() == beforeTaintedPreferences);
            FCITX_ASSERT(learningSnapshot() == beforeTaintedLearning);
            FCITX_ASSERT(!ic->inputPanel().candidateList() ||
                         ic->inputPanel().candidateList()->empty());
            // The following ordinary combination learns again normally.
            type("nh");
            select(ic->inputPanel().candidateList()->candidate(0).text().toString() == "农户" ? "南海" : "农户");
            FCITX_ASSERT(snapshot() != beforeTaintedPreferences);
            ic->reset();
        }
        instance->globalConfig().load(savedGlobalConfig);
        // Sensitive start before any selection, then ordinary completion.
        ic->setCapabilityFlags(CapabilityFlag::Sensitive);
        const auto beforeSensitiveStart = snapshot();
        const auto beforeSensitiveStartLearning = learningSnapshot();
        type("ni");
        ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
        type("hao");
        findAndSelectCandidate(ic, "你");
        select("号", "你号");
        FCITX_ASSERT(snapshot() == beforeSensitiveStart);
        FCITX_ASSERT(learningSnapshot() == beforeSensitiveStartLearning);
        FCITX_ASSERT(!ic->inputPanel().candidateList() || ic->inputPanel().candidateList()->empty());
        // Focus loss cancels the tainted combination; it must not route its
        // selected prefix through learning or next-input prediction.
        const auto beforeSensitiveFocus = snapshot();
        const auto beforeSensitiveFocusLearning = learningSnapshot();
        ic->setCapabilityFlags(CapabilityFlag::Sensitive);
        type("nihao");
        findAndSelectCandidate(ic, "你");
        ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
        ic->focusOut();
        ic->focusIn();
        FCITX_ASSERT(snapshot() == beforeSensitiveFocus);
        FCITX_ASSERT(learningSnapshot() == beforeSensitiveFocusLearning);
        FCITX_ASSERT(!ic->inputPanel().candidateList() || ic->inputPanel().candidateList()->empty());
        type("nh");
        select(ic->inputPanel().candidateList()->candidate(0).text().toString() == "农户" ? "南海" : "农户");
        FCITX_ASSERT(snapshot() != beforeSensitiveFocus);
        ic->reset();

        config.setValueByPath("Prediction", "False");
        pinyin->setConfig(config);

        ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
        ic->surroundingText().setText("旧字段", 3, 3);
        ic->updateSurroundingText();
        ic->focusOut();
        ic->focusIn();
        type("nh");
        select("农户");
        FCITX_ASSERT(snapshot().find(contextToken("旧字段")) == std::string::npos);

        // Dedicated test mappings enter through the same stream loader used
        // by sp.dat. No user profile or unrelated filesystem location is read.
        // Equivalent mappings share a scheme; changed mappings isolate counts.
        ic->reset();
        const auto writeProfile = [&](const std::string &mapping) {
            std::ofstream out(fixtureRoot / "test/personalization/pinyin/sp.dat");
            out << mapping;
            out.flush();
            FCITX_ASSERT(out);
            std::istringstream in(mapping);
            FCITX_ASSERT(pinyin->callWithSignature<bool(std::istream &)>(
                "PinyinEngine::loadCustomShuangpinProfile", in));
        };
        config.setValueByPath("ShuangpinProfile", "Custom");
        pinyin->setConfig(config);
        const std::string profileA = "方案名称=测试隔离\nni=ni\nhao=hc\ne=ee\n";
        writeProfile(profileA);
        instance->setCurrentInputMethod(ic, "shuangpin", true);
        type("nihc");
        findAndSelectCandidate(ic, "你");
        const std::string profileChoice =
            ic->inputPanel().candidateList()->candidate(0).text().toString() == "耗"
                ? "号" : "耗";
        select(profileChoice, "你" + profileChoice);
        type("hc");
        const float profileAScore = preferenceScore(profileChoice);
        FCITX_ASSERT(profileAScore == 1.0F);
        ic->reset();
        writeProfile("# Same semantic mapping, different spelling/order/name\n"
                     "方案名称=另一个测试名\ne=EE\nhao=HC\nni=NI\n");
        type("hc");
        FCITX_ASSERT(preferenceScore(profileChoice) == profileAScore);
        ic->reset();
        writeProfile("方案名称=测试隔离\nni=ni\nhao=hc\ne=ek\n");
        type("hc");
        FCITX_ASSERT(preferenceScore(profileChoice) < profileAScore);
        FCITX_ASSERT(preferenceScore(profileChoice) <= 0.5F);
        ic->reset();
        writeProfile(profileA);
        type("hc");
        FCITX_ASSERT(preferenceScore(profileChoice) == profileAScore);
        ic->reset();
        config.setValueByPath("ShuangpinProfile", "Ziranma");
        pinyin->setConfig(config);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        // Serialization fits in memory and succeeds; the only injected failure
        // is the final sync. The production atomic-save callback uses this call.
        class FailingSync final : public std::stringbuf {
        public:
            int syncCalls = 0;
            int sync() override { ++syncCalls; return -1; }
        } buffer;
        std::ostream failing(&buffer);
        FCITX_ASSERT(pinyin->callWithSignature<bool()>("PinyinEngine::preferencesDirty"));
        FCITX_ASSERT(!pinyin->callWithSignature<bool(std::ostream &)>(
            "PinyinEngine::writePreferences", failing));
        FCITX_ASSERT(buffer.syncCalls == 1 && !buffer.str().empty());
        FCITX_ASSERT(failing.bad());
        FCITX_ASSERT(pinyin->callWithSignature<bool()>("PinyinEngine::preferencesDirty"));
        const auto expected = snapshot();
        FCITX_ASSERT(lasting(expected, "dianying", movie) == 1);
        FCITX_ASSERT(lasting(expected, "dian", dian) == 1);
        FCITX_ASSERT(lasting(expected, "ying", ying) == 1);
        // Existing setupTestingEnvironment disables user writes. A failed
        // atomic save must leave the in-memory store available for retry.
        pinyin->save();
        FCITX_ASSERT(pinyin->callWithSignature<bool()>("PinyinEngine::preferencesDirty"));
        FCITX_ASSERT(snapshot() == expected);
        config.setValueByPath("WordCandidateLimit", "15");
        config.setValueByPath("SpellEnabled", "True");
        pinyin->setConfig(config);
    });
}

void testSelectionSourcesAndAdjacentLearning(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *engine = instance->addonManager().addon("pinyin");
        auto *frontend = instance->addonManager().addon("testfrontend");
        const auto uuid = frontend->call<ITestFrontend::createInputContext>("learning-r2");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        instance->setCurrentInputMethod(ic, "pinyin", true);
        RawConfig config;
        config.setValueByPath("Prediction", "False");
        config.setValueByPath("SpellEnabled", "False");
        config.setValueByPath("WordCandidateLimit", "0");
        config.setValueByPath("PreeditMode", "CommitPreview");
        config.setValueByPath("SwitchInputMethodBehavior", "CommitDefault");
        engine->setConfig(config);
        engine->setSubConfig("clearalldict", RawConfig{});
        auto type = [&](std::string_view input) {
            for (char c : input) {
                frontend->call<ITestFrontend::keyEvent>(uuid, Key(std::string(1, c)), false);
            }
        };
        auto select = [&](std::string_view text, std::string_view commit) {
            frontend->call<ITestFrontend::pushCommitExpectation>(std::string(commit));
            findAndSelectCandidate(ic, text);
        };
        auto wire = [&]() {
            std::ostringstream out;
            FCITX_ASSERT(engine->callWithSignature<bool(std::ostream &)>("PinyinEngine::writePreferences", out));
            return out.str();
        };
        auto score = [&](const std::string &text) {
            return engine->callWithSignature<float(InputContext *, const std::string &)>(
                "PinyinEngine::candidatePreferenceScore", ic, text);
        };
        auto echo = [&](const std::string &text, unsigned cursor) {
            ic->surroundingText().setText(text, cursor, cursor);
            ic->updateSurroundingText();
        };
        auto derived = [&](std::string_view input, std::string_view text) {
            auto hex = [](std::string_view s) {
                constexpr char digits[] = "0123456789abcdef";
                std::string result;
                for (unsigned char c : s) { result += digits[c >> 4]; result += digits[c & 15]; }
                return result;
            };
            std::istringstream in(wire());
            std::string line;
            bool active = false;
            while (std::getline(in, line)) {
                if (line.starts_with("A ")) { active = true; continue; }
                if (line.starts_with("P ")) { break; }
                if (!active) { continue; }
                std::istringstream row(line);
                std::string raw, word, code, scheme;
                unsigned kind, support, learned;
                if (row >> raw >> word >> code >> scheme >> kind >> support >> learned) {
                    if (raw == hex(input) && word == hex(text)) { return learned != 0; }
                }
            }
            return false;
        };

        type("hao");
        const auto first = ic->inputPanel().candidateList()->candidate(0).text().toString();
        frontend->call<ITestFrontend::pushCommitExpectation>(first);
        frontend->call<ITestFrontend::keyEvent>(uuid, Key("space"), false);
        type("hao");
        FCITX_ASSERT(score(first) == 0);
        select(first, first);
        type("hao");
        FCITX_ASSERT(score(first) == 1);
        select(first, first);
        type("hao");
        FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString() == first);
        FCITX_ASSERT(score(first) == 2);
        ic->reset();

        // Full spelling increases the frequency of the same abbreviated word.
        engine->setSubConfig("clearalldict", RawConfig{});
        for (unsigned count = 1; count <= 4; ++count) {
            type("de");
            select("的", "的");
            type("d");
            FCITX_ASSERT(score("的") == count);
            if (count == 4) {
                FCITX_ASSERT(ic->inputPanel().candidateList()->candidate(0).text().toString() == "的");
            }
            ic->reset();
        }
        type("d");
        select("的", "的");
        type("de");
        FCITX_ASSERT(score("的") == 5);
        ic->reset();
        engine->setSubConfig("clearalldict", RawConfig{});

        // Two real abbreviated selections create a word without touching the legacy user dictionary.
        type("hd");
        findAndSelectCandidate(ic, "好");
        select("的", "好的");
        FCITX_ASSERT(derived("hd", "好的"));
        type("hd");
        auto list = ic->inputPanel().candidateList();
        const auto &whole = list->toBulk()->candidateFromAll(findCandidateOrDie(ic, "好的"));
        bool undo = false;
        for (const auto &action : list->toActionable()->candidateActions(whole)) {
            if (action.id() == 3) { undo = true; }
        }
        FCITX_ASSERT(undo);
        std::ostringstream legacyBeforeUndo;
        FCITX_ASSERT(engine->callWithSignature<bool(std::ostream &)>(
            "PinyinEngine::writeLearningState", legacyBeforeUndo));
        list->toActionable()->triggerAction(whole, 3);
        FCITX_ASSERT(!derived("hd", "好的"));
        std::ostringstream legacyAfterUndo;
        FCITX_ASSERT(engine->callWithSignature<bool(std::ostream &)>(
            "PinyinEngine::writeLearningState", legacyAfterUndo));
        FCITX_ASSERT(legacyAfterUndo.str() == legacyBeforeUndo.str());
        ic->reset();

        ic->setCapabilityFlags(CapabilityFlags{CapabilityFlag::SurroundingText, CapabilityFlag::Preedit});
        for (unsigned trial = 1; trial <= 3; ++trial) {
            ic->reset();
            echo("起", 1);
            type("hao");
            select("好", "好");
            // An actual editor echo, not merely a cached prediction, proves adjacency.
            echo("起好", 2);
            type("de");
            select("的", "的");
            FCITX_ASSERT(derived("haode", "好的") == (trial == 3));
            echo("起好的", 3);
        }
        ic->reset();
        echo("起", 1);
        type("hao");
        select("好", "好");
        echo("起好外", 3); // External insertion breaks the previous-commit chain.
        type("ba");
        select("吧", "吧");
        FCITX_ASSERT(!derived("haoba", "好吧"));
        ic->reset();

        // Android echoes retain at most 128 code points, including supplementary Han.
        auto tail128 = [](const std::string &text) {
            const auto length = utf8::length(text);
            auto chars = utf8::MakeUTF8CharRange(text);
            auto first = std::next(chars.begin(), length > 128 ? length - 128 : 0);
            std::string result;
            for (; first != chars.end(); ++first) { result += first.view(); }
            return result;
        };
        for (const unsigned leftSize : {127U, 128U}) {
            engine->setSubConfig("clearalldict", RawConfig{});
            const auto prefix = std::string("\U00020000") + std::string(leftSize - 1, 'x');
            FCITX_ASSERT(utf8::length(prefix) == leftSize);
            for (unsigned trial = 1; trial <= 3; ++trial) {
                ic->reset();
                echo(prefix, leftSize);
                type("hao"); select("好", "好");
                const auto afterFirst = tail128(prefix + "好");
                echo(afterFirst, utf8::length(afterFirst));
                type("de"); select("的", "的");
                FCITX_ASSERT(derived("haode", "好的") == (trial == 3));
                const auto afterSecond = tail128(afterFirst + "的");
                echo(afterSecond, utf8::length(afterSecond));
            }
        }

        // Native frontends can retain a suffix: accept an unchanged suffix only.
        for (const bool changeSuffix : {false, true}) {
            ic->reset();
            engine->setSubConfig("clearalldict", RawConfig{});
            for (unsigned trial = 1; trial <= 3; ++trial) {
                ic->reset();
                echo("起尾", 1);
                type("hao"); select("好", "好");
                echo(changeSuffix ? "起好外" : "起好尾", 2);
                type("de"); select("的", "的");
                FCITX_ASSERT(derived("haode", "好的") == (!changeSuffix && trial == 3));
            }
        }
        ic->reset();

        // Clearing a half-selected draft preserves its text but suppresses all of its learning.
        for (const auto *clear : {"clearuserdict", "clearalldict"}) {
            engine->setSubConfig("clearalldict", RawConfig{});
            type("hd");
            findAndSelectCandidate(ic, "好");
            engine->setSubConfig(clear, RawConfig{});
            const auto cleared = wire();
            std::ostringstream historyBefore;
            FCITX_ASSERT(engine->callWithSignature<bool(std::ostream &)>(
                "PinyinEngine::writeLearningState", historyBefore));
            FCITX_ASSERT(!ic->inputPanel().preedit().empty());
            select("的", "好的");
            FCITX_ASSERT(wire() == cleared);
            FCITX_ASSERT(!derived("hd", "好的"));
            std::ostringstream historyAfter;
            FCITX_ASSERT(engine->callWithSignature<bool(std::ostream &)>(
                "PinyinEngine::writeLearningState", historyAfter));
            FCITX_ASSERT(historyAfter.str() == historyBefore.str());
            type("hao"); select("好", "好"); // A new draft may learn normally again.
            type("hao");
            FCITX_ASSERT(score("好") == 1);
            ic->reset();
        }

        // Final displayed default, embedded preview and switch-commit share one identity.
        type("hao");
        list = ic->inputPanel().candidateList();
        const auto visible = list->toBulk()->candidateFromAll(0).text().toString();
        FCITX_ASSERT(list->toPageable()->hasNext());
        frontend->call<ITestFrontend::keyEvent>(uuid, Key("Page_Down"), false);
        FCITX_ASSERT(list->candidate(0).text().toString() != visible);
        FCITX_ASSERT(list->toBulk()->candidateFromAll(0).text().toString() == visible);
        FCITX_ASSERT(ic->inputPanel().clientPreedit().toString() == visible);
        frontend->call<ITestFrontend::pushCommitExpectation>(visible);
        instance->setCurrentInputMethod(ic, "shuangpin", true);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        // Spell entries participate in the same full-input competition domain.
        engine->setSubConfig("clearalldict", RawConfig{});
        config.setValueByPath("SpellEnabled", "True");
        config.setValueByPath("SymbolsEnabled", "False");
        engine->setConfig(config);
        type("nice");
        const auto englishIndex = findCandidateOrDie(ic, "nice");
        FCITX_ASSERT(englishIndex >= 2);
        list = ic->inputPanel().candidateList();
        std::string chinese;
        for (int i = englishIndex + 1; i < list->toBulk()->totalSize(); ++i) {
            const auto text = list->toBulk()->candidateFromAll(i).text().toString();
            if (text.size() == 6 && std::all_of(text.begin(), text.end(),
                    [](unsigned char c) { return c >= 0x80; })) { chinese = text; break; }
        }
        FCITX_ASSERT(!chinese.empty());
        select(chinese, chinese);
        type("nice");
        FCITX_ASSERT(findCandidateOrDie(ic, chinese) < 3);
        select(chinese, chinese);
        type("nice");
        FCITX_ASSERT(findCandidateOrDie(ic, chinese) == 0);
        FCITX_ASSERT(findCandidateOrDie(ic, "nice") > 0);
        FCITX_ASSERT(ic->inputPanel().clientPreedit().toString() == chinese);
        ic->reset();
        config.setValueByPath("SpellEnabled", "False");
        engine->setConfig(config);

        // Recreate adjacent evidence after the mixed-language isolation check.
        for (unsigned trial = 0; trial < 3; ++trial) {
            ic->reset();
            echo("起", 1);
            type("hao"); select("好", "好"); echo("起好", 2);
            type("de"); select("的", "的"); echo("起好的", 3);
        }
        const auto beforeClear = wire();
        FCITX_ASSERT(derived("haode", "好的"));
        engine->setSubConfig("clearuserdict", RawConfig{});
        FCITX_ASSERT(!derived("haode", "好的"));
        type("hao");
        FCITX_ASSERT(score("好") > 0); // Phrase clearing preserves explicit selection ranking.
        ic->reset();
        engine->setSubConfig("clearalldict", RawConfig{});
        FCITX_ASSERT(wire() != beforeClear);
        type("hao");
        FCITX_ASSERT(score("好") == 0);
        ic->reset();
        config.setValueByPath("SpellEnabled", "True");
        config.setValueByPath("PreeditMode", "No");
        config.setValueByPath("SymbolsEnabled", "True");
        engine->setConfig(config);
    });
}

void testQuickPhraseTrigger(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("w"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("w"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("w"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("."), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "www.");

        ic->reset();
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("b"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("b"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("s"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("."), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "bbs.");

        ic->reset();
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("u"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("s"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("e"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("r"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("@"), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "user@");

        ic->reset();
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("t"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("t"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("p"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key(":"), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "http:");

        ic->reset();
        // htt: shouldn't trigger.
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("h"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("t"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("t"), false);

        FCITX_ASSERT(ic->inputPanel().candidateList());
        FCITX_ASSERT(!ic->inputPanel().candidateList()->empty());
        const auto firstCandidate =
            ic->inputPanel().candidateList()->candidate(0).text().toString();
        testfrontend->call<ITestFrontend::pushCommitExpectation>(
            firstCandidate);
        testfrontend->call<ITestFrontend::pushCommitExpectation>("：");

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key(":"), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "");
    });
}

void testVQuickPhraseTrigger(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");

        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("v"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("."), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "v.");

        instance->setCurrentInputMethod(ic, "shuangpin", true);
        ic->reset();
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("V"), false);
        testfrontend->call<ITestFrontend::keyEvent>(uuid, Key("."), false);
        FCITX_ASSERT(ic->inputPanel().preedit().toString() == "V.");
    });
}

void testPunctuation(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        testfrontend->call<ITestFrontend::pushCommitExpectation>("。");
        FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("."), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("1"), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("."), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("1"), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("."), false));
        // This is cancel last eng.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("。");
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("BackSpace"), false));

        auto event = instance->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 2000000, 0,
            [instance](EventSourceTime *event, uint64_t) {
                testPunctuationPart2(instance);
                delete event;
                return true;
            });
        (void)event.release();
    });
}

void testPunctuationPart2(Instance *instance) {
    instance->eventDispatcher().schedule([instance]() {
        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid =
            testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance->setCurrentInputMethod(ic, "pinyin", true);

        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("1"), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("."), false));
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("space"), false));
        // This should not cancel last eng.
        FCITX_ASSERT(!testfrontend->call<ITestFrontend::sendKeyEvent>(
            uuid, Key("BackSpace"), false));

        endTestEvent = instance->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 2000000, 0,
            [instance](EventSourceTime *, uint64_t) {
                instance->exit();
                return true;
            });
    });
}

} // namespace

int main() {
    // An optional isolated root lets concurrent native acceptance runs share
    // libraries without sharing the files this fixture writes.
    const auto *fixtureOverride = std::getenv("FCITX_TEST_BINARY_DIR");
    const std::filesystem::path fixtureRoot =
        fixtureOverride ? fixtureOverride : TESTING_BINARY_DIR;
    setupTestingEnvironment(
        fixtureRoot.string(), {"bin"},
        {(fixtureRoot / "test/personalization").string(),
         (fixtureRoot / "test").string(), (fixtureRoot / "im").string(),
         (fixtureRoot / "modules").string(), TESTING_SOURCE_DIR "/modules",
         StandardPaths::fcitxPath("pkgdatadir")});
    // Isolated existing test data root; no real user phrases/preferences touched.
    std::filesystem::create_directories(
        fixtureRoot / "test/personalization/pinyin");
    for (const auto &[path, text] : std::vector<std::pair<std::string, std::string>>{
             {"pinyin/optical-module-customphrase", "nh,1=模板甲\n"},
             {"pinyin/internet-hotwords-customphrase", "nh,1=模板乙\nshangtou,3=上头\nnh,1000=尾部高\nnh,1001=尾部等甲\nnh,1001=尾部等乙\n"},
             {"pinyin/user.preferences", "FCITX_PREFERENCES 1\nR 0\nC 0\nL 0\nP 0\nEND\n"},
             {"pinyin/user.dict", ""},
             {"pinyin/user.history", ""},
             {"pinyin/customphrase", "nh,1=模板甲\nnh,1=模板乙\ndianying,1=\u7535\u5f71\nying,1=\u5f71\nzhiyao,1=\u53ea\u8981\n"}}) {
        std::ofstream out(fixtureRoot / "test/personalization" / path);
        out << text;
        out.flush();
        FCITX_ASSERT(out);
    }
    // fcitx::Log::setLogRule("default=5,table=5,libime-table=5");
    char arg0[] = "testpinyin";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,testfrontend,pinyin,punctuation,"
                  "pinyinhelper,spell,quickphrase";
    char *argv[] = {arg0, arg1, arg2};
    fcitx::Log::setLogRule("default=5,pinyin=5");
    Instance instance(FCITX_ARRAY_SIZE(argv), argv);
    instance.addonManager().registerDefaultLoader(nullptr);
    setup(&instance);
    testPredictionBackspaceContextInvalidation(&instance);
    if (std::getenv("FCITX_TEST_PREDICTION_BACKSPACE_ONLY")) {
        instance.eventDispatcher().schedule([&instance]() { instance.exit(); });
        return instance.exec();
    }
    testBasic(&instance);
    testLanguageSwitch(&instance);
    testVirtualBackspace(&instance);
    testSelectByChar(&instance);
    testUppercase(&instance);
    testForget(&instance);
    testActionInStrokeFilter(&instance);
    testPinyinTabFilter(&instance);
    testPin(&instance);
    testCandidateSelectionKeepsOriginalIndex(&instance);
    testPersonalizationClosedLoop(&instance, fixtureRoot);
    testSelectionSourcesAndAdjacentLearning(&instance);
    testQuickPhraseTrigger(&instance);
    testVQuickPhraseTrigger(&instance);
    testPunctuation(&instance);
    instance.exec();
    endTestEvent.reset();
    return 0;
}
