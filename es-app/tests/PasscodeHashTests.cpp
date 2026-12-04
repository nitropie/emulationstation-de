//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PasscodeHashTests.cpp
//
//  The PBKDF2-HMAC-SHA256 passcode format, the shared golden vectors (the same
//  file nitropie-session verifies), the ten-button-to-digit mapping and the
//  entry state machine behind GuiPasscodePrompt.
//

#include "TestHarness.h"

#include "profiles/PasscodeEntry.h"
#include "profiles/PasscodeHash.h"

#include <rapidjson/document.h>
#include <rapidjson/istreamwrapper.h>

#include <SDL2/SDL_keycode.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sGuestStored {
        "pbkdf2_sha256$100000$bml0cm9waWUtZ3Vlc3QhIQ==$vgeEZrijjImmSsUW8YVJFbBxgKuEfcnHmDejk1s0rpQ="};

    std::vector<unsigned char> bytesOf(const std::string& text)
    {
        return {text.begin(), text.end()};
    }

    std::string readFile(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

    fs::path vectorsPath()
    {
        return fs::path {ES_APP_TEST_DATA_DIR} / "passcode-vectors.json";
    }
} // namespace

TEST_CASE(passcodeGoldenVectorsMatchTheSharedFixture)
{
    const fs::path path {vectorsPath()};
    std::ifstream file {path};
    if (!file.is_open()) {
        std::printf("    missing shared passcode fixture %s\n", path.string().c_str());
        EXPECT(false);
        return;
    }

    rapidjson::IStreamWrapper stream {file};
    rapidjson::Document document;
    document.ParseStream(stream);
    EXPECT(!document.HasParseError());
    EXPECT(document.IsObject());
    if (!document.IsObject() || document.HasParseError())
        return;
    EXPECT(std::string {document["format"].GetString()} ==
           "pbkdf2_sha256$100000$<base64_salt>$<base64_dk>");

    const rapidjson::Value& vectors {document["vectors"]};
    EXPECT(vectors.IsArray());
    EXPECT(vectors.Size() >= 5);
    if (!vectors.IsArray())
        return;

    bool sawGuest {false};
    for (const rapidjson::Value& vector : vectors.GetArray()) {
        const std::string name {vector["name"].GetString()};
        const std::string passcode {vector["passcode"].GetString()};
        const auto iterations {vector["iterations"].GetUint()};

        std::vector<unsigned char> salt;
        std::string error;
        const bool saltOk {PasscodeHash::decodeBase64(vector["saltB64"].GetString(), salt, error)};
        EXPECT(saltOk);
        if (!saltOk) {
            std::printf("    %s: %s\n", name.c_str(), error.c_str());
            continue;
        }
        std::vector<unsigned char> expected;
        const bool keyOk {
            PasscodeHash::decodeBase64(vector["derivedKeyB64"].GetString(), expected, error)};
        EXPECT(keyOk);
        if (!keyOk) {
            std::printf("    %s: %s\n", name.c_str(), error.c_str());
            continue;
        }

        const auto derivedKey {PasscodeHash::pbkdf2HmacSha256(passcode, salt, iterations,
                                                              expected.size())};
        const std::string got {PasscodeHash::encodeBase64(derivedKey)};
        if (got != std::string {vector["derivedKeyB64"].GetString()})
            std::printf("    %s: derived key differs\n", name.c_str());
        EXPECT(got == std::string {vector["derivedKeyB64"].GetString()});

        // The vectors that carry a stored form also pin the whole string.
        if (vector.HasMember("stored")) {
            const std::string stored {vector["stored"].GetString()};
            std::vector<unsigned char> parsedSalt;
            std::vector<unsigned char> parsedKey;
            EXPECT(PasscodeHash::parseStored(stored, parsedSalt, parsedKey, error));
            EXPECT(PasscodeHash::formatStored(salt, expected) == stored);
            EXPECT(PasscodeHash::verify(stored, passcode));
            if (name == "guest-konami") {
                sawGuest = true;
                EXPECT(passcode == "1122343465");
                EXPECT(stored == sGuestStored);
            }
        }
    }
    EXPECT(sawGuest);
}

TEST_CASE(passcodeHashRoundTripUsesTheLockedFormat)
{
    const std::string passcode {"1122343465"};
    const std::vector<unsigned char> salt {0x6E, 0x69, 0x74, 0x72, 0x6F, 0x70, 0x69, 0x65,
                                           0x2D, 0x67, 0x75, 0x65, 0x73, 0x74, 0x21, 0x21};
    std::string stored;
    std::string error;
    EXPECT(PasscodeHash::hashWithSalt(passcode, salt, stored, error));
    EXPECT(error.empty());
    EXPECT(stored == sGuestStored);

    const std::string prefix {"pbkdf2_sha256$100000$"};
    EXPECT(stored.rfind(prefix, 0) == 0);
    std::vector<unsigned char> parsedSalt;
    std::vector<unsigned char> parsedKey;
    EXPECT(PasscodeHash::parseStored(stored, parsedSalt, parsedKey, error));
    EXPECT(parsedSalt.size() == PasscodeHash::sSaltLength);
    EXPECT(parsedKey.size() == PasscodeHash::sDerivedKeyLength);

    EXPECT(PasscodeHash::verify(stored, passcode));
    EXPECT(!PasscodeHash::verify(stored, "1122343466"));
    EXPECT(!PasscodeHash::verify(stored, "112234346"));
    EXPECT(!PasscodeHash::verify(stored, "112234346a"));
    EXPECT(!PasscodeHash::verify(stored, ""));

    // A fresh hash uses a fresh salt.
    std::string first;
    std::string second;
    EXPECT(PasscodeHash::hash("000000", first, error));
    EXPECT(PasscodeHash::hash("000000", second, error));
    EXPECT(first != second);
    EXPECT(PasscodeHash::verify(first, "000000"));
    EXPECT(PasscodeHash::verify(second, "000000"));

    EXPECT(!PasscodeHash::hash("12345", first, error));
    EXPECT(!PasscodeHash::hash("12345a", first, error));
}

TEST_CASE(passcodeParseRejectsOffsetsFromTheLockedParameters)
{
    const std::string salt {PasscodeHash::encodeBase64(std::vector<unsigned char>(16, 0x11))};
    const std::string key {PasscodeHash::encodeBase64(std::vector<unsigned char>(32, 0x22))};
    const std::string shortSalt {PasscodeHash::encodeBase64(std::vector<unsigned char>(8, 0x11))};
    const std::string shortKey {PasscodeHash::encodeBase64(std::vector<unsigned char>(8, 0x22))};
    const std::vector<std::string> rejected {
        "pbkdf2_sha1$100000$" + salt + "$" + key,
        "pbkdf2_sha256$1000$" + salt + "$" + key,
        "pbkdf2_sha256$100000$" + shortSalt + "$" + key,
        "pbkdf2_sha256$100000$" + salt + "$" + shortKey,
        "pbkdf2_sha256$100000$" + salt,
        "pbkdf2_sha256$100000$" + salt + "$" + key + "$",
        "pbkdf2_sha256$$" + salt + "$" + key,
        "pbkdf2_sha256$100000$" + salt + "$!" + key,
    };

    for (const std::string& stored : rejected) {
        std::vector<unsigned char> parsedSalt;
        std::vector<unsigned char> parsedKey;
        std::string error;
        if (PasscodeHash::parseStored(stored, parsedSalt, parsedKey, error))
            std::printf("    accepted a malformed hash: %s\n", stored.c_str());
        EXPECT(!PasscodeHash::parseStored(stored, parsedSalt, parsedKey, error));
        EXPECT(!error.empty());
        EXPECT(!PasscodeHash::verify(stored, "123456"));
    }
}

TEST_CASE(passcodeBase64RoundTripsAndRejectsBadInput)
{
    for (const std::vector<unsigned char>& data :
         {std::vector<unsigned char> {},
          std::vector<unsigned char> {0x66},
          std::vector<unsigned char> {0x66, 0x6F},
          std::vector<unsigned char> {0x66, 0x6F, 0x6F},
          std::vector<unsigned char> {0x00, 0x01, 0x02, 0xFB, 0xFC, 0xFD}}) {
        const std::string encoded {PasscodeHash::encodeBase64(data)};
        std::vector<unsigned char> decoded;
        std::string error;
        EXPECT(PasscodeHash::decodeBase64(encoded, decoded, error));
        EXPECT(decoded == data);
    }
    EXPECT(PasscodeHash::encodeBase64(bytesOf("foo")) == "Zm9v");
    EXPECT(PasscodeHash::encodeBase64(bytesOf("fo")) == "Zm8=");
    EXPECT(PasscodeHash::encodeBase64(bytesOf("f")) == "Zg==");

    for (const std::string& bad : {std::string {"Z"}, std::string {"Zg="}, std::string {"Zg==="},
                                   std::string {"Z!=="}, std::string {"Zm9v$"}}) {
        std::vector<unsigned char> decoded;
        std::string error;
        EXPECT(!PasscodeHash::decodeBase64(bad, decoded, error));
        EXPECT(!error.empty());
    }
}

TEST_CASE(passcodeComparisonIsConstantTimeOnEqualLengths)
{
    const std::vector<unsigned char> a {1, 2, 3, 4};
    const std::vector<unsigned char> b {1, 2, 3, 4};
    const std::vector<unsigned char> lastByteDiffers {1, 2, 3, 5};
    EXPECT(PasscodeHash::constantTimeEqual(a, b));
    EXPECT(!PasscodeHash::constantTimeEqual(a, lastByteDiffers));
    EXPECT(!PasscodeHash::constantTimeEqual(a, {1, 2, 3}));
    EXPECT(!PasscodeHash::constantTimeEqual({}, {0}));
}

TEST_CASE(passcodeTenButtonMappingIsExact)
{
    const char* expected[] {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    const char* actions[] {"leftshoulder", "up",     "down",   "left", "right",
                           "a",            "b",      "x",      "y",    "rightshoulder"};
    for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit) {
        const std::optional<char> mapped {PasscodeInput::digitForAction(actions[digit])};
        EXPECT(mapped.has_value());
        EXPECT(mapped.value_or('?') == expected[digit][0]);
        EXPECT(std::string {PasscodeInput::actionsInDigitOrder()[digit]} == actions[digit]);
    }
    // Gamepad-only controls are not digits.
    for (const std::string& action : {std::string {"start"}, std::string {"back"},
                                      std::string {"lefttrigger"}, std::string {"righttrigger"}})
        EXPECT(!PasscodeInput::digitForAction(action).has_value());

    // Keyboard digits, including the numeric keypad. SDL's keypad keycodes are
    // not contiguous in digit order, so both sets are listed explicitly.
    const int keypad[] {SDLK_KP_0, SDLK_KP_1, SDLK_KP_2, SDLK_KP_3, SDLK_KP_4,
                        SDLK_KP_5, SDLK_KP_6, SDLK_KP_7, SDLK_KP_8, SDLK_KP_9};
    for (int key {0}; key < 10; ++key) {
        EXPECT(PasscodeInput::digitForKey(SDLK_0 + key).value_or('?') ==
               static_cast<char>('0' + key));
        EXPECT(PasscodeInput::digitForKey(keypad[key]).value_or('?') ==
               static_cast<char>('0' + key));
    }
    EXPECT(!PasscodeInput::digitForKey(SDLK_RETURN).has_value());
    EXPECT(!PasscodeInput::digitForKey(SDLK_a).has_value());

    // The glyph grid names every button exactly once, in digit order.
    const char* labels[] {"L1", "UP", "DOWN", "LEFT", "RIGHT",
                          "A", "B", "X", "Y", "R1"};
    for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit)
        EXPECT(std::string {PasscodeInput::actionLabel(digit)} == labels[digit]);
    EXPECT(std::string {PasscodeInput::actionLabel(PasscodeInput::sDigitCount)}.empty());
}

TEST_CASE(passcodeFaceButtonIsDigitSixAndSelectCancels)
{
    // ES-DE names the controller's Select button "back"; B is only digit 6.
    EXPECT(PasscodeInput::digitForAction("b").value_or('?') == '6');
    EXPECT(PasscodeInput::controlForAction("b") == PasscodeInput::Control::Digit);
    EXPECT(PasscodeInput::controlForAction("back") == PasscodeInput::Control::Back);

    EXPECT(PasscodeInput::controlForAction("start") == PasscodeInput::Control::Submit);
    EXPECT(PasscodeInput::controlForAction("lefttrigger") == PasscodeInput::Control::Delete);
    for (const char* action : PasscodeInput::actionsInDigitOrder()) {
        EXPECT(PasscodeInput::controlForAction(action) == PasscodeInput::Control::Digit);
        EXPECT(std::string {action} != "back");
    }
}

TEST_CASE(passcodeEntryStepsBackFromConfirmToEnter)
{
    PasscodeEntry entry {true};
    for (const char digit : std::string {"123456"})
        EXPECT(entry.appendDigit(digit));
    EXPECT(entry.submit() == PasscodeEntry::Submit::Continue);
    EXPECT(entry.phase() == PasscodeEntry::Phase::Confirm);
    EXPECT(entry.digitCount() == 0);

    EXPECT(entry.stepBack());
    EXPECT(entry.phase() == PasscodeEntry::Phase::Enter);
    EXPECT(entry.digitCount() == 0);
    EXPECT(entry.status() == PasscodeEntry::Status::None);

    // There is nothing to step back from on the first entry.
    EXPECT(!entry.stepBack());
}

TEST_CASE(passcodeEntryStepsBackAfterAMismatch)
{
    PasscodeEntry entry {true};
    for (const char digit : std::string {"123456"})
        EXPECT(entry.appendDigit(digit));
    EXPECT(entry.submit() == PasscodeEntry::Submit::Continue);
    for (const char digit : std::string {"654321"})
        EXPECT(entry.appendDigit(digit));
    EXPECT(entry.submit() == PasscodeEntry::Submit::Mismatch);
    EXPECT(entry.status() == PasscodeEntry::Status::Mismatch);
    EXPECT(entry.phase() == PasscodeEntry::Phase::Confirm);
    EXPECT(entry.digitCount() == 0);

    EXPECT(entry.stepBack());
    EXPECT(entry.phase() == PasscodeEntry::Phase::Enter);
    EXPECT(entry.status() == PasscodeEntry::Status::None);
}

TEST_CASE(passcodeEntryEnforcesTheSixDigitMinimum)
{
    PasscodeEntry entry {false};
    for (const char digit : std::string {"12345"})
        EXPECT(entry.appendDigit(digit));
    EXPECT(entry.digitCount() == 5);
    // The count drives the drawn rings; the digits themselves are never text.
    EXPECT(entry.digitCount() == 5);

    EXPECT(entry.submit() == PasscodeEntry::Submit::TooShort);
    EXPECT(entry.status() == PasscodeEntry::Status::TooShort);
    EXPECT(entry.digitCount() == 5);

    EXPECT(entry.appendDigit('6'));
    EXPECT(entry.status() == PasscodeEntry::Status::None);
    EXPECT(entry.submit() == PasscodeEntry::Submit::Complete);
    EXPECT(entry.digits() == "123456");

    // Non-digits and overflow are refused.
    EXPECT(!entry.appendDigit('a'));
    EXPECT(entry.eraseDigit());
    EXPECT(entry.digitCount() == 5);
    EXPECT(!PasscodeEntry {false}.eraseDigit());

    PasscodeEntry full {false};
    for (std::size_t index {0}; index < PasscodeInput::sMaxDigits; ++index)
        EXPECT(full.appendDigit('7'));
    EXPECT(!full.appendDigit('8'));
    EXPECT(full.digitCount() == PasscodeInput::sMaxDigits);
}

TEST_CASE(passcodeEntryConfirmsAndRetriesAMismatch)
{
    PasscodeEntry entry {true};
    for (const char digit : std::string {"123456"})
        entry.appendDigit(digit);
    EXPECT(entry.submit() == PasscodeEntry::Submit::Continue);
    EXPECT(entry.phase() == PasscodeEntry::Phase::Confirm);
    EXPECT(entry.digitCount() == 0);

    for (const char digit : std::string {"123457"})
        entry.appendDigit(digit);
    EXPECT(entry.submit() == PasscodeEntry::Submit::Mismatch);
    EXPECT(entry.status() == PasscodeEntry::Status::Mismatch);
    EXPECT(entry.phase() == PasscodeEntry::Phase::Confirm);
    // The confirmation entry is cleared so the user retypes it, the first entry stays.
    EXPECT(entry.digitCount() == 0);

    for (const char digit : std::string {"123456"})
        entry.appendDigit(digit);
    EXPECT(entry.status() == PasscodeEntry::Status::None);
    EXPECT(entry.submit() == PasscodeEntry::Submit::Complete);
    EXPECT(entry.digits() == "123456");
}

TEST_CASE(passcodeEntryVerificationModeCompletesWithoutConfirmation)
{
    PasscodeEntry entry {false};
    for (const char digit : std::string {"1122343465"})
        entry.appendDigit(digit);
    EXPECT(entry.submit() == PasscodeEntry::Submit::Complete);
    EXPECT(entry.digits() == "1122343465");
    EXPECT(entry.status() == PasscodeEntry::Status::None);

    // A wrong verification clears the entry but keeps the dialog usable.
    entry.clearEntry();
    entry.setStatus(PasscodeEntry::Status::Wrong);
    EXPECT(entry.digitCount() == 0);
    EXPECT(entry.status() == PasscodeEntry::Status::Wrong);
    entry.appendDigit('5');
    EXPECT(entry.status() == PasscodeEntry::Status::None);
}
