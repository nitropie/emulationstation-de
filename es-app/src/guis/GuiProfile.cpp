//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfile.cpp
//

#include "guis/GuiProfile.h"

#include "Settings.h"
#include "Window.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiAvatarPicker.h"
#include "guis/GuiCardDialog.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/AvatarManifest.h"
#include "profiles/ProfileMode.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"

#include <memory>
#include <utility>

namespace
{
    std::shared_ptr<TextComponent> makeValueGap()
    {
        const float scale {Renderer::getInstance()->getScreenWidth() / 1280.0f};
        auto gap = std::make_shared<TextComponent>(
            "", Font::get(FONT_SIZE_SMALL), 0x00000000, ALIGN_CENTER, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
            glm::vec2 {10.0f * scale, 1.0f});
        gap->setSelectable(false);
        return gap;
    }
} // namespace

GuiProfile::GuiProfile()
    : GuiSettings(_("PROFILE INFO"))
    , mWindow {Window::getInstance()}
{
    if (ProfileMode::metadata() != nullptr) {
        mDraft = std::make_unique<ProfileInfoDraft>(ProfileMode::metadata()->displayName(),
                                                    ProfileMode::metadata()->avatarId());
    }

    mMessage = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_SMALL), 0xFF8A80FF,
                                               ALIGN_CENTER, ALIGN_CENTER);
    addChild(mMessage.get());
    buildRows();
    refreshValues();
    centerMenu(560.0f);
}

GuiProfile::~GuiProfile()
{
    // Leaving by any route destroys the screen. Commit here, while the draft is
    // still alive: GuiSettings::~GuiSettings runs after the derived members are
    // gone, so a save function would see a dangling draft.
    commitOnExit();
    discardPendingSaves();
}

void GuiProfile::buildRows()
{
    if (mDraft == nullptr) {
        addWithLabel(_("THE PROFILE IS NOT USABLE"),
                     std::make_shared<TextComponent>(ProfileMode::error(),
                                                     Font::get(FONT_SIZE_SMALL),
                                                     mMenuColorSecondary));
        return;
    }

    {
        ComponentListRow row;
        row.makeAcceptInputHandler([this] { openNameEditor(); });
        auto label = std::make_shared<TextComponent>(_("DISPLAY NAME"),
                                                     Font::get(FONT_SIZE_MEDIUM),
                                                     mMenuColorPrimary);
        label->setSelectable(true);
        row.addElement(label, true);
        mDisplayNameValue = std::make_shared<TextComponent>(
            mDraft->displayName(), Font::get(FONT_SIZE_MEDIUM), mMenuColorSecondary);
        row.addElement(mDisplayNameValue, false);
        row.addElement(makeValueGap(), false);
        row.addElement(getMenu().makeArrow(), false);
        addRow(row);
    }

    {
        ComponentListRow row;
        row.makeAcceptInputHandler([this] { openAvatarPicker(); });
        auto label = std::make_shared<TextComponent>(_("AVATAR"), Font::get(FONT_SIZE_MEDIUM),
                                                     mMenuColorPrimary);
        label->setSelectable(true);
        row.addElement(label, true);
        mAvatarValue = std::make_shared<ImageComponent>();
        if (ProfileMode::manifest() != nullptr) {
            const ProfileAvatars::AvatarEntry& entry {
                ProfileMode::manifest()->displayFor(mDraft->avatarId())};
            mAvatarValue->setImage(ProfileMode::manifest()->pathFor(entry));
            const float size {Font::get(FONT_SIZE_MEDIUM)->getLetterHeight() * 1.5f};
            mAvatarValue->setResize(size, size);
        }
        row.addElement(mAvatarValue, false);
        row.addElement(makeValueGap(), false);
        row.addElement(getMenu().makeArrow(), false);
        addRow(row);
    }
}

void GuiProfile::refreshValues()
{
    if (mDraft == nullptr)
        return;
    if (mDisplayNameValue != nullptr)
        mDisplayNameValue->setText(mDraft->displayName());
    if (mAvatarValue != nullptr && ProfileMode::manifest() != nullptr) {
        const ProfileAvatars::AvatarEntry& entry {
            ProfileMode::manifest()->displayFor(mDraft->avatarId())};
        mAvatarValue->setImage(ProfileMode::manifest()->pathFor(entry));
        const float size {Font::get(FONT_SIZE_MEDIUM)->getLetterHeight() * 1.5f};
        mAvatarValue->setResize(size, size);
    }
    // The value widgets changed width, so let the row layout place them again.
    getMenu().onSizeChanged();
}

void GuiProfile::openNameEditor()
{
    if (mDraft == nullptr)
        return;
    auto ok = [this](const std::string& value) {
        const std::string trimmed {Utils::String::trim(value)};
        if (trimmed.empty()) {
            setMessage(_("A NAME IS REQUIRED"), true);
            return;
        }
        mDraft->setDisplayName(trimmed);
        setMessage("", false);
        refreshValues();
    };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("DISPLAY NAME"),
                                                      mDraft->displayName(), ok, false));
    else
        mWindow->pushGui(new GuiTextEditPopup(_("DISPLAY NAME"), mDraft->displayName(), ok,
                                              false));
}

void GuiProfile::openAvatarPicker()
{
    if (mDraft == nullptr || ProfileMode::manifest() == nullptr)
        return;
    mWindow->pushGui(new GuiAvatarPicker(
        *ProfileMode::manifest(), mDraft->avatarId(),
        [this](const std::string& id) {
            // Back from the picker keeps whatever was chosen here but does not
            // commit; only leaving PROFILE INFO does.
            if (mDraft != nullptr) {
                mDraft->setAvatar(id);
                refreshValues();
            }
        },
        [] {}));
}

void GuiProfile::commitOnExit()
{
    if (mDraft == nullptr || !mDraft->changed())
        return;

    Window* window {mWindow};
    const auto refuse = [window](const std::string& message) {
        window->defer([window, message] {
            window->pushGui(new GuiCardDialog(_("PROFILE NOT UPDATED"), {message},
                                              {{_("OK"), nullptr}}));
        });
    };

    std::string error;
    if (SessionAction::isAvailable()) {
        // Supervised sessions: the supervisor owns the users row and the
        // metadata seed, so the change is submitted and never written locally.
        SessionAction::Request request;
        request.kind = SessionAction::Kind::UpdateProfile;
        request.displayName = mDraft->displayName();
        request.avatar = mDraft->avatarId();
        SessionAction::Result result;
        if (!SessionAction::publish(request, error, &result)) {
            refuse(error.empty() ? _("THE PROFILE WAS NOT UPDATED") : error);
            return;
        }
        // The supervisor owns the row; mirror its committed name in the live projection. The
        // avatar is not part of the summary, so the staged value is the committed one.
        if (ProfileMode::metadata() != nullptr) {
            ProfileMode::metadata()->applyCommittedProjection(
                result.displayName.empty() ? mDraft->displayName() : result.displayName,
                mDraft->avatarId());
        }
    }
    else {
        // A profile-mode session without a daemon (the capture fixtures) writes
        // the metadata row directly, exactly as the old inline editor did.
        ProfileMetadata* metadata {ProfileMode::metadata()};
        if (metadata == nullptr) {
            refuse(_("THE PROFILE WAS NOT UPDATED"));
            return;
        }
        if (!metadata->setDisplayName(mDraft->displayName(), error) ||
            !metadata->setAvatar(mDraft->avatarId(), error) || !ProfileMode::save(error)) {
            refuse(error.empty() ? _("THE PROFILE WAS NOT UPDATED") : error);
            ProfileMode::reloadMetadata();
            return;
        }
    }
    mDraft->commit();
    if (!SessionAction::isAvailable())
        ProfileMode::reloadMetadata();
}

void GuiProfile::setMessage(const std::string& text, const bool isError)
{
    mMessage->setColor(isError ? 0xFF8A80FF : mMenuColorSecondary);
    mMessage->setText(text);
    mMessage->setVisible(!text.empty());
    mMessage->setPosition((mSize.x - mMessage->getSize().x) / 2.0f, mSize.y - 40.0f);
}

std::string GuiProfile::sceneState() const
{
    if (mDraft == nullptr)
        return "profile-info unusable";
    return "profile-info name=" + mDraft->displayName() + " avatar=" + mDraft->avatarId() +
           " changed=" + (mDraft->changed() ? "true" : "false");
}
