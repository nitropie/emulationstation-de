//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiPasscodePrompt.cpp
//
//  The unified passcode modal: a fixed-height card with a ring entry box, the
//  gamepad glyph grid and the native help bar.
//

#include "guis/GuiPasscodePrompt.h"

#include "components/TextComponent.h"
#include "guis/CardDraw.h"
#include "profiles/PasscodeHash.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "Settings.h"
#include "utils/LocalizationUtil.h"

#include <SDL2/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sCardWidth {620.0f};
    constexpr float sCardHeight {365.0f};
    constexpr float sBoxInset {44.0f};
    constexpr float sCardRadius {8.0f};
    // Row positions are measured from the top of the card at 1280x720, as in the approved mock.
    constexpr float sTitleCenter {54.0f};
    constexpr float sStepCenter {89.0f};
    constexpr float sBoxTop {122.0f};
    constexpr float sBoxHeight {59.0f};
    constexpr float sStatusCenter {194.0f};
    constexpr float sHairlineTop {205.0f};
    constexpr float sGridTop {231.0f};
    constexpr float sTitleFontSize {34.0f};
    constexpr float sStepFontSize {15.0f};
    constexpr float sStatusFontSize {15.0f};
    constexpr float sCellWidth {74.0f};
    constexpr float sCellHeight {44.0f};
    constexpr float sColumnGap {22.0f};
    constexpr float sRowGap {12.0f};
    constexpr int sMinimumRings {6};
    constexpr int sMaximumDrawnRings {24};

    constexpr unsigned int sCardFill {0x26262BFF};
    constexpr unsigned int sCardBorder {0x505059FF};
    constexpr unsigned int sBoxFill {0x1D1D22FF};
    constexpr unsigned int sBoxBorder {0x45454DFF};
    constexpr unsigned int sHairlineColor {0x37373EFF};
    constexpr unsigned int sShapeFill {0x34343CFF};
    constexpr unsigned int sShapeBorder {0x4C4C56FF};
    constexpr unsigned int sRingColor {0xE8E8EEFF};
    constexpr unsigned int sErrorColor {0xE05252FF};
    constexpr unsigned int sErrorFill {0x2A1416FF};
    constexpr unsigned int sMutedColor {0xA0A0AAFF};
    constexpr unsigned int sTitleColor {0xF2F2F5FF};

    std::string statusText(const PasscodeEntry::Status status)
    {
        switch (status) {
            case PasscodeEntry::Status::TooShort:
                return _("AT LEAST 6 DIGITS");
            case PasscodeEntry::Status::SaveFailed:
                return _("THE PASSCODE COULD NOT BE SAVED");
            case PasscodeEntry::Status::Mismatch:
            case PasscodeEntry::Status::Wrong:
                // The red ring box is the only cue for these.
            case PasscodeEntry::Status::None:
                break;
        }
        return "";
    }
} // namespace

GuiPasscodePrompt::GuiPasscodePrompt(std::string storedHash,
                                     std::function<void()> onVerified,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::Verify}
    , mStoredHash {std::move(storedHash)}
    , mOnVerified {std::move(onVerified)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {false}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(SavedCallback onSaved,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::Set}
    , mOnSaved {std::move(onSaved)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {true}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(std::string storedHash,
                                     CollectedCallback onVerifiedDigits,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::VerifyDigits}
    , mStoredHash {std::move(storedHash)}
    , mOnCollected {std::move(onVerifiedDigits)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {false}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(Mode mode,
                                     CollectedCallback onCollected,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {mode}
    , mOnCollected {std::move(onCollected)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {mode == Mode::CollectNew}
{
    buildUi();
}

void GuiPasscodePrompt::buildUi()
{
    const float fontScale {mRenderer->getScreenWidth() / sReferenceWidth};
    mTitle = std::make_shared<TextComponent>("", Font::get(sTitleFontSize * fontScale),
                                             sTitleColor, ALIGN_CENTER, ALIGN_CENTER);
    mStep = std::make_shared<TextComponent>("", Font::get(sStepFontSize * fontScale), sMutedColor,
                                            ALIGN_CENTER, ALIGN_CENTER);
    mStatus = std::make_shared<TextComponent>("", Font::get(sStatusFontSize * fontScale),
                                              sMutedColor, ALIGN_CENTER, ALIGN_CENTER);
    // The native help glyphs give the pads their real shapes; the face buttons
    // follow the configured controller type and the swap setting.
    const std::string controller {Settings::getInstance()->getString("InputControllerType")};
    std::string suffix {"XBOX"};
    if (controller == "snes")
        suffix = "SNES";
    else if (controller == "switchpro")
        suffix = "switch";
    else if (controller == "ps123" || controller == "ps4" || controller == "ps5")
        suffix = "PS";
    const bool swapped {Settings::getInstance()->getBool("InputSwapButtons")};
    const std::string face[4] {
        std::string {":/graphics/help/button_"} + (swapped ? "b" : "a") + "_" + suffix + ".svg",
        std::string {":/graphics/help/button_"} + (swapped ? "a" : "b") + "_" + suffix + ".svg",
        std::string {":/graphics/help/button_"} + (swapped ? "y" : "x") + "_" + suffix + ".svg",
        std::string {":/graphics/help/button_"} + (swapped ? "x" : "y") + "_" + suffix + ".svg"};
    const std::string paths[10] {":/graphics/help/dpad_up.svg",   ":/graphics/help/dpad_down.svg",
                                 ":/graphics/help/dpad_left.svg", ":/graphics/help/dpad_right.svg",
                                 face[0],                         face[1],
                                 face[2],                         face[3],
                                 ":/graphics/help/button_r.svg",  ":/graphics/help/button_l.svg"};

    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    for (std::size_t index {0}; index < mGlyphs.size(); ++index) {
        mGlyphs[index] = std::make_shared<ImageComponent>(false, false);
        mGlyphs[index]->setImage(paths[index]);
        mGlyphs[index]->setResize(0.0f, 34.0f * scale);
    }

    // Placeholder text gives every reserved row its height before the first refresh.
    mTitle->setText(_("SET PASSCODE"));
    mStep->setText(_("STEP 1 OF 2"));
    mStatus->setText(_("AT LEAST 6 DIGITS"));

    addChild(mTitle.get());
    addChild(mStep.get());
    addChild(mStatus.get());
    for (const std::shared_ptr<ImageComponent>& glyph : mGlyphs)
        addChild(glyph.get());

    calculateSize();
    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() - mSize.y) / 2.0f);
    refresh();
}

void GuiPasscodePrompt::calculateSize()
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const float width {std::min(sCardWidth * scale, mRenderer->getScreenWidth() * 0.9f)};
    // The card is the mock's fixed 620x365 at 1280x720; every row is a reserved
    // slot, so a changing title, entry or status never moves the card.
    setSize(std::round(width), std::round(sCardHeight * scale));
}

void GuiPasscodePrompt::layout()
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    // The entry box and the hairline are inset from the card edge by 44px at 1280x720.
    const float inset {sBoxInset * scale};

    mTitle->setPosition(std::round((mSize.x - mTitle->getSize().x) / 2.0f),
                        std::round(sTitleCenter * scale - mTitle->getSize().y / 2.0f));
    mStep->setPosition(std::round((mSize.x - mStep->getSize().x) / 2.0f),
                       std::round(sStepCenter * scale - mStep->getSize().y / 2.0f));

    mRingBoxX = inset;
    mRingBoxY = sBoxTop * scale;
    mRingBoxWidth = mSize.x - inset * 2.0f;
    mRingBoxHeight = sBoxHeight * scale;

    mStatus->setPosition(std::round((mSize.x - mStatus->getSize().x) / 2.0f),
                         std::round(sStatusCenter * scale - mStatus->getSize().y / 2.0f));

    // The hairline separates the entry from the glyph grid.
    mHairlineY = sHairlineTop * scale;
    const float y {sGridTop * scale};

    // Five columns by two rows, 74x44 cells with 22px between columns and 12px
    // between rows, grouped under the hairline.
    const float startX {(mSize.x - (5.0f * sCellWidth + 4.0f * sColumnGap) * scale) / 2.0f};
    for (std::size_t column {0}; column < 5; ++column) {
        for (std::size_t row {0}; row < 2; ++row) {
            const std::size_t index {column * 2 + row};
            const std::shared_ptr<ImageComponent>& glyph {mGlyphs[index]};
            const float cellX {startX + column * (sCellWidth + sColumnGap) * scale};
            const float cellY {y + row * (sCellHeight + sRowGap) * scale};
            mGlyphCenters[index] =
                glm::vec2 {cellX + sCellWidth * scale / 2.0f, cellY + sCellHeight * scale / 2.0f};
            glyph->setPosition(std::round(mGlyphCenters[index].x - glyph->getSize().x / 2.0f),
                               std::round(mGlyphCenters[index].y - glyph->getSize().y / 2.0f));
        }
    }
}

void GuiPasscodePrompt::refresh()
{
    if (mMode == Mode::Verify || mMode == Mode::Collect || mMode == Mode::VerifyDigits) {
        mTitle->setText(_("ENTER PASSCODE"));
        // The space keeps the reserved step row at full height while hiding it.
        mStep->setText(" ");
        mStep->setVisible(false);
    }
    else if (mEntry.phase() == PasscodeEntry::Phase::Confirm) {
        mTitle->setText(_("CONFIRM PASSCODE"));
        mStep->setText(_("STEP 2 OF 2"));
        mStep->setVisible(true);
    }
    else {
        mTitle->setText(_("SET PASSCODE"));
        mStep->setText(_("STEP 1 OF 2"));
        mStep->setVisible(true);
    }

    mStatus->setText(statusText(mEntry.status()));
    mStatus->setVisible(!mStatus->getValue().empty());
    layout();
}

void GuiPasscodePrompt::appendDigit(const char digit)
{
    if (mEntry.appendDigit(digit))
        refresh();
}

void GuiPasscodePrompt::eraseDigit()
{
    if (mEntry.eraseDigit())
        refresh();
}

void GuiPasscodePrompt::submit()
{
    switch (mEntry.submit()) {
        case PasscodeEntry::Submit::TooShort:
        case PasscodeEntry::Submit::Mismatch:
        case PasscodeEntry::Submit::Continue:
            refresh();
            return;
        case PasscodeEntry::Submit::Complete:
            break;
    }

    if (mMode == Mode::Collect || mMode == Mode::CollectNew) {
        // The authority owns both checks: it verifies a login and hashes a
        // first-login passcode. The modal only hands over the digits.
        CollectedCallback callback {mOnCollected};
        const std::string digits {mEntry.digits()};
        finish([callback, digits] {
            if (callback)
                callback(digits);
        });
        return;
    }

    if (mMode == Mode::VerifyDigits) {
        if (!PasscodeHash::verify(mStoredHash, mEntry.digits())) {
            mEntry.clearEntry();
            mEntry.setStatus(PasscodeEntry::Status::Wrong);
            refresh();
            return;
        }
        CollectedCallback callback {mOnCollected};
        const std::string digits {mEntry.digits()};
        finish([callback, digits] {
            if (callback)
                callback(digits);
        });
        return;
    }

    if (mMode == Mode::Verify) {
        const bool verified {PasscodeHash::verify(mStoredHash, mEntry.digits())};
        if (!verified) {
            mEntry.clearEntry();
            mEntry.setStatus(PasscodeEntry::Status::Wrong);
            refresh();
            return;
        }
        finish(mOnVerified);
        return;
    }

    std::string stored;
    std::string error;
    if (!PasscodeHash::hash(mEntry.digits(), stored, error)) {
        mEntry.clearEntry();
        mEntry.setStatus(PasscodeEntry::Status::SaveFailed);
        refresh();
        return;
    }
    SavedCallback callback {mOnSaved};
    finish([callback, stored] {
        if (callback)
            callback(stored);
    });
}

void GuiPasscodePrompt::back()
{
    // Back on the confirmation returns to the first entry with both entries
    // cleared; anywhere else it cancels the prompt when the caller allows it.
    if (mEntry.stepBack()) {
        refresh();
        return;
    }
    cancel();
}

void GuiPasscodePrompt::cancel()
{
    if (!mCancelAllowed)
        return;
    finish(mOnCancelled);
}

void GuiPasscodePrompt::finish(std::function<void()> action)
{
    std::function<void()> callback {std::move(action)};
    delete this;
    if (callback)
        callback();
}

bool GuiPasscodePrompt::input(InputConfig* config, Input input)
{
    // The modal owns the input while it is open: everything is consumed, so a
    // digit can never leak into the gamelist underneath.
    if (input.value == 0)
        return true;

    if (config->getDeviceId() == DEVICE_KEYBOARD) {
        if (input.type == TYPE_KEY) {
            if (const std::optional<char> digit {PasscodeInput::digitForKey(input.id)}) {
                appendDigit(*digit);
                return true;
            }
            if (input.id == SDLK_BACKSPACE) {
                eraseDigit();
                return true;
            }
            if (input.id == SDLK_RETURN || input.id == SDLK_KP_ENTER) {
                submit();
                return true;
            }
            if (input.id == SDLK_ESCAPE) {
                back();
                return true;
            }
        }
        return true;
    }

    for (const char* action : {"start", "lefttrigger", "back"}) {
        if (!config->isMappedLike(action, input))
            continue;
        switch (PasscodeInput::controlForAction(action)) {
            case PasscodeInput::Control::Submit:
                submit();
                return true;
            case PasscodeInput::Control::Delete:
                eraseDigit();
                return true;
            case PasscodeInput::Control::Back:
                back();
                return true;
            case PasscodeInput::Control::Digit:
            case PasscodeInput::Control::Ignore:
                break;
        }
    }
    for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit) {
        // The directions also match the sticks and the keyboard arrows.
        if (config->isMappedLike(PasscodeInput::actionsInDigitOrder()[digit], input)) {
            appendDigit(static_cast<char>('0' + digit));
            return true;
        }
    }
    return true;
}

void GuiPasscodePrompt::textInput(const std::string& text, const bool)
{
    // USB keyboards type digits as text. Only digits and the backspace sentinel
    // are accepted, so a paste cannot smuggle other characters into the code.
    for (const char character : text) {
        if (character == '\b')
            eraseDigit();
        else if (character >= '0' && character <= '9')
            appendDigit(character);
    }
}

void GuiPasscodePrompt::render(const glm::mat4& parentTrans)
{
    const glm::mat4 trans {parentTrans * getTransform()};
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    mRenderer->setMatrix(trans);

    // Dark rounded card with a thin light border.
    CardDraw::rounded(mRenderer, 0.0f, 0.0f, mSize.x, mSize.y, sCardRadius * scale,
                      std::max(1.0f, 1.0f * scale), sCardFill, sCardBorder);

    const bool error {mEntry.status() == PasscodeEntry::Status::Mismatch ||
                      mEntry.status() == PasscodeEntry::Status::Wrong};
    CardDraw::rounded(mRenderer, mRingBoxX, mRingBoxY, mRingBoxWidth, mRingBoxHeight,
                      6.0f * scale, std::max(1.0f, 1.0f * scale), error ? sErrorFill : sBoxFill,
                      error ? sErrorColor : sBoxBorder);
    drawRings(trans);

    const float inset {sBoxInset * scale};
    mRenderer->drawRect(inset, mHairlineY, mSize.x - inset * 2.0f, std::max(1.0f, 1.0f * scale),
                        sHairlineColor, sHairlineColor);

    mTitle->render(trans);
    mStep->render(trans);
    if (mStatus->isVisible())
        mStatus->render(trans);

    // Rounded rectangles for the directions and shoulders, pills for the face
    // buttons, all behind the native glyphs.
    for (std::size_t index {0}; index < mGlyphs.size(); ++index) {
        const bool pill {index >= 4 && index <= 7};
        const float width {sCellWidth * scale};
        const float height {sCellHeight * scale};
        const float radius {pill ? height / 2.0f : 6.0f * scale};
        mRenderer->setMatrix(trans);
        CardDraw::rounded(mRenderer, mGlyphCenters[index].x - width / 2.0f,
                          mGlyphCenters[index].y - height / 2.0f, width, height, radius,
                          std::max(1.0f, 1.0f * scale), sShapeFill, sShapeBorder);
    }
    for (const std::shared_ptr<ImageComponent>& glyph : mGlyphs)
        glyph->render(trans);
}

void GuiPasscodePrompt::drawRings(const glm::mat4& trans)
{
    mRenderer->setMatrix(trans);

    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const bool error {mEntry.status() == PasscodeEntry::Status::Mismatch ||
                      mEntry.status() == PasscodeEntry::Status::Wrong};
    const int digits {static_cast<int>(mEntry.digitCount())};
    const int rings {std::max(sMinimumRings, digits)};
    const int shown {std::min(rings, sMaximumDrawnRings)};

    const float radius {9.0f * scale};
    float gap {40.0f * scale - radius * 2.0f};
    const float available {mRingBoxWidth - 40.0f * scale};
    if (shown > 1 && shown * radius * 2.0f + (shown - 1) * gap > available)
        gap = std::max(2.0f * scale, (available - shown * radius * 2.0f) / (shown - 1));
    const float total {shown * radius * 2.0f + (shown - 1) * gap};
    float x {mRingBoxX + (mRingBoxWidth - total) / 2.0f + radius};
    const float y {mRingBoxY + mRingBoxHeight / 2.0f};
    const float thickness {std::max(1.0f, 1.25f * scale)};
    const unsigned int color {error ? sErrorColor : sRingColor};

    for (int index {0}; index < shown; ++index) {
        const bool filled {!error && index < digits};
        CardDraw::circle(mRenderer, x, y, radius, thickness, filled, color);
        x += radius * 2.0f + gap;
    }
}

void GuiPasscodePrompt::onSizeChanged()
{
    layout();
}

std::vector<HelpPrompt> GuiPasscodePrompt::getHelpPrompts()
{
    return {HelpPrompt("start", _("Submit")), HelpPrompt("lt", _("Delete")),
            HelpPrompt("back", _("Back"))};
}

std::string GuiPasscodePrompt::sceneState() const
{
    const char* mode {"verify"};
    switch (mMode) {
        case Mode::Verify:
            mode = "verify";
            break;
        case Mode::Set:
            mode = "set";
            break;
        case Mode::Collect:
            mode = "collect";
            break;
        case Mode::CollectNew:
            mode = "collect-new";
            break;
        case Mode::VerifyDigits:
            mode = "verify-digits";
            break;
    }
    const char* status {"none"};
    switch (mEntry.status()) {
        case PasscodeEntry::Status::None:
            status = "none";
            break;
        case PasscodeEntry::Status::TooShort:
            status = "too-short";
            break;
        case PasscodeEntry::Status::Mismatch:
            status = "mismatch";
            break;
        case PasscodeEntry::Status::Wrong:
            status = "wrong";
            break;
        case PasscodeEntry::Status::SaveFailed:
            status = "save-failed";
            break;
    }
    const glm::vec2 origin {getOrigin()};
    const int x {static_cast<int>(std::lround(getPosition().x - mSize.x * origin.x))};
    const int y {static_cast<int>(std::lround(getPosition().y - mSize.y * origin.y))};
    const int width {static_cast<int>(std::lround(mSize.x))};
    const int height {static_cast<int>(std::lround(mSize.y))};
    return std::string {"passcode-state="} + mode +
           " phase=" + (mEntry.phase() == PasscodeEntry::Phase::Confirm ? "confirm" : "enter") +
           " count=" + std::to_string(mEntry.digitCount()) + " status=" + status + " card=" +
           std::to_string(x) + "," + std::to_string(y) + " " + std::to_string(width) + "x" +
           std::to_string(height);
}
