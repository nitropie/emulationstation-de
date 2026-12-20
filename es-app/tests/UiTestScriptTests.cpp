//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestScriptTests.cpp
//
//  Test cases for the native UI scenario parser. Malformed input has to be rejected with a
//  line number, never ignored.
//

#include "TestHarness.h"

#include "CodecUiTest.h"
#include "UiTestScript.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    bool parses(const std::string& script, std::vector<UiTest::Step>& steps)
    {
        std::string error;
        return UiTest::parseScript(script, steps, error);
    }

    std::string parseError(const std::string& script)
    {
        std::vector<UiTest::Step> steps;
        std::string error;
        if (UiTest::parseScript(script, steps, error))
            return "";

        return error;
    }
} // namespace

TEST_CASE(everyScenarioVerbParses)
{
    const std::string script {"# a comment\n"
                              "wait-frames 5\n"
                              "wait-view gamelist 300\n"
                              "wait-text \"MAIN MENU\" 120\n"
                              "assert-text \"UI SETTINGS\"\n"
                              "assert-absent \"SCRAPER\"\n"
                              "assert-cursor \"Test Game\"\n"
                              "assert-gui-stack 2\n"
                              "capture menu-open\n"
                              "key escape down\n"
                              "key escape up\n"
                              "controller down down\n"
                              "controller down up\n"
                              "text \"David\"\n"
                              "passcode-verify\n"
                              "passcode-verify-nocancel\n"
                              "passcode-set 1122343465\n"
                              "passcode-set-nocancel 654321\n"
                              "expect-exit\n"
                              "quit\n"};

    std::vector<UiTest::Step> steps;
    std::string error;
    EXPECT(UiTest::parseScript(script, steps, error));
    EXPECT(steps.size() == 19);

    EXPECT(steps[0].verb == UiTest::Verb::waitFrames && steps[0].frames == 5);
    EXPECT(steps[1].verb == UiTest::Verb::waitView && steps[1].text == "gamelist" &&
           steps[1].frames == 300);
    EXPECT(steps[2].verb == UiTest::Verb::waitText && steps[2].text == "MAIN MENU" &&
           steps[2].frames == 120);
    EXPECT(steps[3].verb == UiTest::Verb::assertText && steps[3].text == "UI SETTINGS");
    EXPECT(steps[4].verb == UiTest::Verb::assertAbsent && steps[4].text == "SCRAPER");
    EXPECT(steps[5].verb == UiTest::Verb::assertCursor && steps[5].text == "Test Game");
    EXPECT(steps[6].verb == UiTest::Verb::assertGuiStack && steps[6].count == 2);
    EXPECT(steps[7].verb == UiTest::Verb::capture && steps[7].text == "menu-open");
    EXPECT(steps[8].verb == UiTest::Verb::key && steps[8].name == "escape" && steps[8].pressed);
    EXPECT(steps[9].verb == UiTest::Verb::key && steps[9].name == "escape" && !steps[9].pressed);
    EXPECT(steps[10].verb == UiTest::Verb::controller && steps[10].name == "down" &&
           steps[10].pressed);
    EXPECT(steps[11].verb == UiTest::Verb::controller && steps[11].name == "down" &&
           !steps[11].pressed);
    EXPECT(steps[12].verb == UiTest::Verb::text && steps[12].text == "David");
    EXPECT(steps[13].verb == UiTest::Verb::passcodeVerify);
    EXPECT(steps[14].verb == UiTest::Verb::passcodeVerifyNoCancel);
    EXPECT(steps[15].verb == UiTest::Verb::passcodeSet && steps[15].text == "1122343465");
    EXPECT(steps[16].verb == UiTest::Verb::passcodeSetNoCancel && steps[16].text == "654321");
    EXPECT(steps[17].verb == UiTest::Verb::expectExit);
    EXPECT(steps[18].verb == UiTest::Verb::quit);
}

TEST_CASE(quotedArgumentsDecodeEscapes)
{
    std::vector<UiTest::Step> steps;
    EXPECT(parses("assert-text \"a \\\"b\\\" \\\\ c\"\nquit\n", steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].text == "a \"b\" \\ c");
}

TEST_CASE(unknownVerbIsRejected)
{
    EXPECT(parseError("open-menu\nquit\n").find("line 1") == 0);
    EXPECT(parseError("open-menu\nquit\n").find("unknown verb") != std::string::npos);
}

TEST_CASE(missingArgumentIsRejected)
{
    EXPECT(parseError("wait-text \"MAIN MENU\"\n").find("line 1") == 0);
    EXPECT(parseError("key escape\nquit\n").find("line 1") == 0);
    EXPECT(parseError("quit now\n").find("line 1") == 0);
}

TEST_CASE(badFrameBudgetIsRejected)
{
    EXPECT(parseError("wait-frames 0\n").find("1..") != std::string::npos);
    EXPECT(parseError("wait-frames -3\n").find("1..") != std::string::npos);
    EXPECT(parseError("wait-frames 100001\n").find("1..") != std::string::npos);
    EXPECT(parseError("wait-frames abc\n").find("not a number") != std::string::npos);
    EXPECT(parseError("wait-text \"MAIN MENU\" 0\n").find("1..") != std::string::npos);
    EXPECT(parseError("wait-text \"MAIN MENU\" many\n").find("not a number") != std::string::npos);
}

TEST_CASE(waitFileParsesAndRejectsEscapingPaths)
{
    std::vector<UiTest::Step> steps;
    EXPECT(parses("wait-file \"fake-configurator/invocations.log\" \"done options\" 600\nquit\n",
                  steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].verb == UiTest::Verb::waitFile);
    EXPECT(steps[0].text == "fake-configurator/invocations.log");
    EXPECT(steps[0].name == "done options");
    EXPECT(steps[0].frames == 600);
    for (const std::string& script :
         {std::string {"wait-file fake-configurator/log done 10\n"},
          std::string {"wait-file \"\" \"x\" 10\n"},
          std::string {"wait-file \"/etc/passwd\" \"root\" 10\n"},
          std::string {"wait-file \"../outside\" \"x\" 10\n"},
          std::string {"wait-file \"a/../b\" \"x\" 10\n"},
          std::string {"wait-file \"sub/..\" \"x\" 10\n"},
          std::string {"wait-file \"fake-configurator/other.log\" \"x\" 10\n"},
          std::string {"wait-file \"appdata/logs/es_log.txt\" \"x\" 10\n"},
          std::string {"wait-file \"fake-configurator/invocations.log\" \"\" 10\n"},
          std::string {"wait-file \"fake-configurator/invocations.log\" \"x\" 0\n"},
          std::string {"wait-file \"fake-configurator/invocations.log\" \"x\"\n"}})
        EXPECT(!parseError(script).empty());
    EXPECT(parseError("wait-file \"fake-configurator/other.log\" \"x\" 10\n").find("only reads") !=
           std::string::npos);
}

TEST_CASE(releaseParsesAndRejectsUnsafeNames)
{
    std::vector<UiTest::Step> steps;
    EXPECT(parses("release \"slow-options\"\nquit\n", steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].verb == UiTest::Verb::release);
    EXPECT(steps[0].text == "slow-options");
    for (const std::string& script :
         {std::string {"release\n"}, std::string {"release \"\"\n"},
          std::string {"release slow-options\n"}, std::string {"release \"../escape\"\n"},
          std::string {"release \"sub/file\"\n"}, std::string {"release \"..\"\n"},
          std::string {"release \"a b\"\n"}, std::string {"release \"a\" extra\n"}})
        EXPECT(!parseError(script).empty());
}

TEST_CASE(badViewNameIsRejected)
{
    EXPECT(parseError("wait-view menu 30\n").find("system-view or gamelist") != std::string::npos);
    EXPECT(parseError("wait-view gamelist\n").find("frame budget") != std::string::npos);
    EXPECT(parseError("wait-view gamelist 0\n").find("1..") != std::string::npos);
}

TEST_CASE(unterminatedQuoteIsRejected)
{
    EXPECT(parseError("assert-text \"MAIN MENU\nquit\n").find("unterminated") != std::string::npos);
}

TEST_CASE(trailingArgumentIsRejected)
{
    EXPECT(parseError("assert-text \"MAIN MENU\" extra\n").find("one argument") !=
           std::string::npos);
    EXPECT(parseError("capture a b\n").find("one name") != std::string::npos);
}

TEST_CASE(passcodeVerbsRejectMalformedArguments)
{
    // The verify forms take no arguments.
    EXPECT(!parseError("passcode-verify 123456\nquit\n").empty());
    EXPECT(!parseError("passcode-verify-nocancel 123456\nquit\n").empty());
    // The set forms need an unquoted passcode of six to sixty-four digits.
    EXPECT(!parseError("passcode-set\nquit\n").empty());
    EXPECT(!parseError("passcode-set 12345\nquit\n").empty());
    EXPECT(!parseError("passcode-set 12345a\nquit\n").empty());
    EXPECT(!parseError("passcode-set \"123456\"\nquit\n").empty());
    std::string longPasscode(65, '7');
    EXPECT(!parseError("passcode-set " + longPasscode + "\nquit\n").empty());

    std::vector<UiTest::Step> steps;
    EXPECT(parses("passcode-set 1122343465\nquit\n", steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].verb == UiTest::Verb::passcodeSet && steps[0].text == "1122343465");
    EXPECT(parses("passcode-set-nocancel 000000\nquit\n", steps));
    EXPECT(steps[0].verb == UiTest::Verb::passcodeSetNoCancel && steps[0].text == "000000");
}

TEST_CASE(expectExitTakesNoArguments)
{
    EXPECT(parseError("expect-exit now\n").find("no arguments") != std::string::npos);
    EXPECT(parseError("expect-exit \"quit\"\n").find("no arguments") != std::string::npos);
}

TEST_CASE(assertGuiStackRejectsMalformedCounts)
{
    std::vector<UiTest::Step> steps;
    EXPECT(parses("assert-gui-stack 2\nquit\n", steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].verb == UiTest::Verb::assertGuiStack && steps[0].count == 2);
    EXPECT(!parseError("assert-gui-stack\nquit\n").empty());
    EXPECT(!parseError("assert-gui-stack two\nquit\n").empty());
    EXPECT(!parseError("assert-gui-stack 0\nquit\n").empty());
    EXPECT(!parseError("assert-gui-stack -1\nquit\n").empty());
    EXPECT(!parseError("assert-gui-stack \"2\"\nquit\n").empty());
    EXPECT(!parseError("assert-gui-stack 2 extra\nquit\n").empty());
}

TEST_CASE(emptyArgumentIsRejected)
{
    EXPECT(parseError("assert-text \"\"\n").find("non-empty") != std::string::npos);
    EXPECT(parseError("capture \"\"\n").find("non-empty") != std::string::npos);
}

TEST_CASE(badPressStateIsRejected)
{
    EXPECT(parseError("key escape sideways\n").find("down or up") != std::string::npos);
    EXPECT(parseError("controller a pressed\n").find("down or up") != std::string::npos);
}

TEST_CASE(emptyScriptIsRejected)
{
    EXPECT(parseError("# only a comment\n").find("no steps") != std::string::npos);
    EXPECT(parseError("").find("no steps") != std::string::npos);
}

TEST_CASE(scriptWithoutQuitIsAcceptedByTheParser)
{
    // The driver fails a script that ends without quit, but the parser only checks syntax.
    std::vector<UiTest::Step> steps;
    EXPECT(parses("capture only-a-capture\n", steps));
    EXPECT(steps.size() == 1);
    EXPECT(steps[0].verb == UiTest::Verb::capture);
}

TEST_CASE(assertCursorParsesAndRejectsMalformedArguments)
{
    std::vector<UiTest::Step> steps;
    EXPECT(parses("assert-cursor \"Test Game\"\nquit\n", steps));
    EXPECT(steps.size() == 2);
    EXPECT(steps[0].verb == UiTest::Verb::assertCursor && steps[0].text == "Test Game");
    EXPECT(!parseError("assert-cursor\nquit\n").empty());
    EXPECT(!parseError("assert-cursor Test Game\nquit\n").empty());
    EXPECT(!parseError("assert-cursor \"\"\nquit\n").empty());
    EXPECT(!parseError("assert-cursor \"Test Game\" extra\nquit\n").empty());
    EXPECT(parseError("open-option-editor \"fceumm\"\n").find("unknown verb") != std::string::npos);
}

#if !defined(_WIN64)
TEST_CASE(uiTestHooksStayDisabledInNormalRun)
{
    setenv("ES_DE_UI_FIXED_STEP_MS", "20", 1);
    setenv("ES_DE_UI_GIF_REPLACEMENT", "/invalid-test-only-path", 1);
    for (int i {0}; i < 50; ++i)
        EXPECT(UiTest::adjustDeltaTime(37) == 37);
    unsetenv("ES_DE_UI_FIXED_STEP_MS");
    unsetenv("ES_DE_UI_GIF_REPLACEMENT");
}
#endif
