//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettingScopeDialog.h
//
//  Pattern B: the per-setting scope modal reached with Y. A profile value can be
//  set or reset to inherit the device default; an admin edits the device default
//  with the same native control the setting uses, enforces it, or resets it.
//

#ifndef ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H
#define ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H

#include "GuiComponent.h"
#include "Settings.h"
#include "components/BackgroundComponent.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class GuiSettings;
class Renderer;
class SwitchComponent;
class TextComponent;
class Window;
template <typename T> class OptionListComponent;

class GuiSettingScopeDialog : public GuiComponent
{
public:
    GuiSettingScopeDialog(std::string key,
                          std::shared_ptr<GuiComponent> control,
                          GuiSettings* parent = nullptr);
    ~GuiSettingScopeDialog() override;

    bool input(InputConfig* config, Input input) override;
    void update(int deltaTime) override;
    void render(const glm::mat4& parentTrans) override;
    std::vector<HelpPrompt> getHelpPrompts() override;
    std::string sceneState() const;

private:
    struct Row {
        glm::vec4 rect {0.0f, 0.0f, 0.0f, 0.0f};
        std::shared_ptr<TextComponent> label;
        std::shared_ptr<TextComponent> value;
        std::shared_ptr<GuiComponent> control;
        std::function<void()> onAccept;
    };

    bool publishDefault(const std::optional<std::string>& value, const std::string& summary);
    void applyPendingProfileChange();
    void refreshProfileControl();
    void positionRowControl(std::size_t rowIndex, const std::shared_ptr<GuiComponent>& control);
    void updateRowVisuals();

    Renderer* mRenderer;
    Window* mWindow;
    GuiSettings* mParent;
    BackgroundComponent mBackground;
    std::string mKey;
    std::shared_ptr<GuiComponent> mParentControl;
    std::shared_ptr<OptionListComponent<std::string>> mProfileControl;
    std::shared_ptr<GuiComponent> mDeviceControl;
    std::shared_ptr<SwitchComponent> mEnforcement;
    std::shared_ptr<TextComponent> mTitleText;
    std::vector<std::shared_ptr<TextComponent>> mSectionHeaders;
    std::vector<Row> mRows;
    float mScale {1.0f};
    float mTitleDividerY {0.0f};
    float mSectionDividerY {0.0f};
    int mFocus {0};
    std::string mProfileInitial;
    std::string mDeviceInitial;
    std::string mFactoryValue;
    bool mEnforced {false};
    Settings::Type mType {Settings::Type::Bool};
    bool mApplyDevice {false};
};

#endif // ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H
