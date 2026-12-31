//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiDisplayConfirmation.cpp
//
//  Modal confirmation dialog for a pending display mode change.
//

#include "guis/GuiDisplayConfirmation.h"

#include "Window.h"
#include "display/DisplayManager.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <utility>

namespace
{
    std::string confirmationText(const int seconds)
    {
        return std::string {_("KEEP THIS DISPLAY MODE?")} + "\n\n" +
               Utils::String::format(_("REVERTING IN %i SECONDS"), seconds);
    }
} // namespace

GuiDisplayConfirmation::GuiDisplayConfirmation(std::function<void()> onClosed)
    : GuiMsgBox {confirmationText(10),
                 _("KEEP"),
                 [this] { handleKeep(); },
                 _("REVERT"),
                 [this] { handleRevert(); },
                 "",
                 nullptr,
                 "",
                 nullptr,
                 nullptr,
                 true,
                 false}
    , mOnClosed {std::move(onClosed)}
{
    const std::shared_ptr<const DisplaySnapshot> snapshot {
        DisplayManager::getInstance().getSnapshot()};
    if (snapshot != nullptr)
        mModel.begin(snapshot->pending.has_value(), snapshot->errorSequence);
    else
        mModel.begin(false, 0);
    mShownSeconds = mModel.remainingSeconds();
    setButtonDestructive(1);
    setFocusButton(0);
}

bool GuiDisplayConfirmation::input(InputConfig* config, Input input)
{
    if (mClosing)
        return true;
    if (config->isMappedTo("b", input) && input.value != 0) {
        handleBack();
        return true;
    }
    return GuiMsgBox::input(config, input);
}

void GuiDisplayConfirmation::update(int deltaTime)
{
    GuiMsgBox::update(deltaTime);
    if (mClosing)
        return;

    DisplayManager& manager {DisplayManager::getInstance()};
    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
    if (snapshot != nullptr) {
        const DisplayModeConfirmation::Event observed {
            mModel.observe(snapshot->pending.has_value(), snapshot->errorSequence)};
        if (observed == DisplayModeConfirmation::Event::serverClosed ||
            observed == DisplayModeConfirmation::Event::applyFailed) {
            mClosing = true;
            closeLater();
            return;
        }
    }

    const DisplayModeConfirmation::Event timed {mModel.tick(deltaTime)};
    if (timed == DisplayModeConfirmation::Event::timeout) {
        manager.revert();
        mClosing = true;
        closeLater();
        return;
    }

    const int seconds {mModel.remainingSeconds()};
    if (seconds != mShownSeconds) {
        mShownSeconds = seconds;
        changeText(confirmationText(seconds));
    }
}

void GuiDisplayConfirmation::handleKeep()
{
    if (mClosing)
        return;
    mClosing = true;
    const DisplayModeConfirmation::Event event {mModel.keep()};
    if (event == DisplayModeConfirmation::Event::keep)
        DisplayManager::getInstance().confirm();
    closeLater();
}

void GuiDisplayConfirmation::handleRevert()
{
    if (mClosing)
        return;
    mClosing = true;
    const DisplayModeConfirmation::Event event {mModel.revert()};
    if (event == DisplayModeConfirmation::Event::revert)
        DisplayManager::getInstance().revert();
    closeLater();
}

void GuiDisplayConfirmation::handleBack()
{
    if (mClosing)
        return;
    mClosing = true;
    const DisplayModeConfirmation::Event event {mModel.back()};
    if (event == DisplayModeConfirmation::Event::revert)
        DisplayManager::getInstance().revert();
    closeLater();
}

void GuiDisplayConfirmation::closeLater()
{
    const std::function<void()> callback {mOnClosed};
    mWindow->defer([this, callback] {
        delete this;
        if (callback)
            callback();
    });
}

std::vector<HelpPrompt> GuiDisplayConfirmation::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts {GuiMsgBox::getHelpPrompts()};
    prompts.push_back(HelpPrompt("b", _("revert")));
    return prompts;
}
