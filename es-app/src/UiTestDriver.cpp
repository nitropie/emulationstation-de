//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestDriver.cpp
//
//  Native UI test driver. See UiTestDriver.h and es-app/tests/ui/README.md.
//

#include "UiTestDriver.h"
#if defined(ES_DE_CODEC_UI_TESTS)
#include "CodecUiTest.h"
#endif

#include "FileData.h"
#include "GuiComponent.h"
#include "UiTestCapture.h"
#include "UiTestScript.h"
#include "Window.h"
#include "components/BadgedGlyphComponent.h"
#include "components/MenuComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiAvatarPicker.h"
#include "guis/GuiLaunchPresets.h"
#include "guis/GuiOnboarding.h"
#include "guis/GuiOptionEditor.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/GuiProfile.h"
#include "guis/GuiProfileChooser.h"
#include "guis/GuiProfileSecurity.h"
#include "guis/GuiSettingScopeDialog.h"
#include "guis/GuiWelcome.h"
#include "profiles/PasscodeHash.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/PlatformUtil.h"
#include "utils/StringUtil.h"
#include "views/GamelistView.h"
#include "views/ViewController.h"

#if defined(USE_OPENGLES)
#include <GLES3/gl3.h>
#else
#include <SDL2/SDL_opengl.h>
#endif

#include <SDL2/SDL_events.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    bool sEnabled {false};
    bool sFailed {false};
    bool sFinished {false};
    // The scenario expects the application to exit on its own, for example through a dialog that
    // quits. The runner accepts a clean exit instead of a PASS line in that case.
    bool sExitExpected {false};
    std::vector<UiTest::Step> sSteps;
    std::size_t sIndex {0};
    int sFrame {0};

    SDL_GameController* sController {nullptr};
    SDL_JoystickID sControllerId {-1};

    std::vector<std::string> sSceneText;
    int sSceneTextFrame {-1};

    // The passcode modal is opened by a scenario verb until the production flows
    // consume it in later slices. The outcome is exposed as scene text so a
    // scenario can assert what the real modal did with the real inputs.
    std::string sPasscodeMode;
    std::string sPasscodeResult;

    std::string glyphCodepoint(const std::string& glyph)
    {
        std::size_t cursor {0};
        const unsigned int codepoint {Utils::String::chars2Unicode(glyph, cursor)};
        std::ostringstream stream;
        stream << "U+" << std::uppercase << std::hex << codepoint;
        return stream.str();
    }

    // Test-only screen that puts the glyph vocabulary on a fixed cell board and
    // shows a ComponentListRow for each badge variant. It is compiled only into
    // the UI test driver.
    class GlyphTestScreen : public GuiComponent
    {
    public:
        GlyphTestScreen()
        {
            const glm::vec2 screenSize {Renderer::getScreenWidth(), Renderer::getScreenHeight()};
            setSize(screenSize);

            const std::shared_ptr<Font> boardFont {Font::get(80.0f, FONT_PATH_REGULAR)};
            const std::vector<std::pair<std::string, std::string>> cells {
                {"user", ViewController::USER_CHAR},
                {"shield", ViewController::SHIELD_CHAR},
                {"disc", ViewController::DISC_CHAR},
                {"controller", ViewController::CONTROLLER_CHAR},
                {"missing", "\U0010FFFF"}};
            for (std::size_t index {0}; index < cells.size(); ++index) {
                const glm::vec4 rect {40.0f + static_cast<float>(index) * 240.0f, 40.0f, 200.0f,
                                      120.0f};
                auto glyph {std::make_shared<TextComponent>(
                    cells[index].second, boardFont, 0xFFFFFFFF, ALIGN_CENTER, ALIGN_CENTER,
                    glm::ivec2 {0, 0}, glm::vec3 {rect.x, rect.y, 0.0f},
                    glm::vec2 {rect.z, rect.w})};
                addChild(glyph.get());
                mCells.push_back({cells[index].first, cells[index].second, glyph, rect});
            }

            mMenu = std::make_shared<MenuComponent>("GLYPH VOCABULARY");
            const std::shared_ptr<Font> rowFont {Font::get(FONT_SIZE_MEDIUM)};
            addBadgeRow("user", ViewController::USER_CHAR, "USER POLICY", rowFont);
            addBadgeRow("shield", ViewController::SHIELD_CHAR, "SHIELD POLICY", rowFont);
            mMenu->setPosition(std::round((screenSize.x - mMenu->getSize().x) / 2.0f), 230.0f);
            addChild(mMenu.get());
        }

        void render(const glm::mat4& parentTrans) override
        {
            if (!isVisible())
                return;

            const glm::mat4 trans {parentTrans * getTransform()};
            Renderer::getInstance()->setMatrix(trans);
            Renderer::getInstance()->drawRect(0.0f, 0.0f, mSize.x, mSize.y, 0x181A20FF, 0x181A20FF);
            GuiComponent::render(parentTrans);
        }

        std::vector<std::string> sceneState() const
        {
            std::vector<std::string> lines;
            for (const Cell& cell : mCells) {
                lines.push_back("glyph-board name=" + cell.name +
                                " value=" + glyphCodepoint(cell.glyph) +
                                " x=" + std::to_string(static_cast<int>(cell.rect.x)) +
                                " y=" + std::to_string(static_cast<int>(cell.rect.y)) +
                                " w=" + std::to_string(static_cast<int>(cell.rect.z)) +
                                " h=" + std::to_string(static_cast<int>(cell.rect.w)));
            }
            for (const BadgeRow& row : mBadgeRows) {
                const glm::vec2 mainPosition {row.component->getMainGlyphPosition()};
                const glm::vec2 badgePosition {row.component->getBadgeGlyphPosition()};
                const bool upperRight {badgePosition.x > mainPosition.x &&
                                       badgePosition.y < mainPosition.y};
                lines.push_back("badge-row variant=" + row.variant +
                                " main=" + glyphCodepoint(row.component->getMainGlyph()) +
                                " badge=" + glyphCodepoint(row.component->getBadgeGlyph()) +
                                " mainX=" + std::to_string(static_cast<int>(mainPosition.x)) +
                                " mainY=" + std::to_string(static_cast<int>(mainPosition.y)) +
                                " badgeX=" + std::to_string(static_cast<int>(badgePosition.x)) +
                                " badgeY=" + std::to_string(static_cast<int>(badgePosition.y)) +
                                " upperRight=" + (upperRight ? "1" : "0"));
            }
            return lines;
        }

    private:
        struct Cell {
            std::string name;
            std::string glyph;
            std::shared_ptr<TextComponent> component;
            glm::vec4 rect;
        };

        struct BadgeRow {
            std::string variant;
            std::shared_ptr<BadgedGlyphComponent> component;
        };

        void addBadgeRow(const std::string& variant,
                         const std::string& badgeGlyph,
                         const std::string& label,
                         const std::shared_ptr<Font>& rowFont)
        {
            auto component {std::make_shared<BadgedGlyphComponent>(
                ViewController::CONTROLLER_CHAR, badgeGlyph, rowFont, mMenuColorPrimary)};
            ComponentListRow row;
            row.addElement(component, false);
            row.addElement(std::make_shared<TextComponent>(label, rowFont, mMenuColorPrimary,
                                                           ALIGN_LEFT, ALIGN_CENTER,
                                                           glm::ivec2 {0, 0}),
                           true);
            mMenu->addRow(row);
            mBadgeRows.push_back({variant, component});
        }

        std::vector<Cell> mCells;
        std::vector<BadgeRow> mBadgeRows;
        std::shared_ptr<MenuComponent> mMenu;
    };

    std::uint64_t fnv1a(const unsigned char* data, const std::size_t size)
    {
        std::uint64_t hash {1469598103934665603ULL};
        for (std::size_t i {0}; i < size; ++i) {
            hash ^= data[i];
            hash *= 1099511628211ULL;
        }

        return hash;
    }

    void collectText(GuiComponent* component,
                     const bool parentVisible,
                     const glm::vec2 parentPosition,
                     std::vector<std::string>& out,
                     const int depth)
    {
        if (component == nullptr || depth > 40)
            return;

        const bool visible {parentVisible && component->isVisible()};
        if (!visible)
            return;

        const glm::vec3 position {component->getPosition()};
        const glm::vec2 absolute {parentPosition.x + position.x, parentPosition.y + position.y};
        const std::string value {component->getValue()};
        if (!value.empty()) {
            const glm::vec2 size {component->getSize()};
            out.emplace_back("[" + std::to_string(static_cast<int>(absolute.x)) + "," +
                             std::to_string(static_cast<int>(absolute.y)) + " " +
                             std::to_string(static_cast<int>(size.x)) + "x" +
                             std::to_string(static_cast<int>(size.y)) + "] " + value);
        }

        for (unsigned int i {0}; i < component->getChildCount(); ++i)
            collectText(component->getChild(i), visible, absolute, out, depth + 1);
    }

    const std::vector<std::string>& sceneText()
    {
        if (sSceneTextFrame != sFrame) {
            sSceneText.clear();
            GuiComponent* top {Window::getInstance()->peekGui()};
            collectText(top, true, {0.0f, 0.0f}, sSceneText, 0);
            collectText(Window::getInstance()->getInfoPopup(), true, {0.0f, 0.0f}, sSceneText, 0);
            // The chooser draws its focus graphically, so expose the selection state as text for
            // the scenario assertions. Only the UI test driver reads it.
            if (auto* chooser = dynamic_cast<GuiProfileChooser*>(top))
                sSceneText.push_back(chooser->sceneState());
            if (auto* welcome = dynamic_cast<GuiWelcome*>(top))
                sSceneText.push_back(welcome->sceneState());
            if (auto* picker = dynamic_cast<GuiAvatarPicker*>(top))
                sSceneText.push_back(picker->sceneState());
            if (auto* onboarding = dynamic_cast<GuiOnboarding*>(top))
                sSceneText.push_back(onboarding->sceneState());
            // The PROFILE screen has the same need: a capture cannot assert that the history
            // row is below the avatar grid, and a screenshot hash would not say why.
            if (auto* profile = dynamic_cast<GuiProfile*>(top))
                sSceneText.push_back(profile->sceneState());
            if (auto* security = dynamic_cast<GuiProfileSecurity*>(top))
                sSceneText.push_back(security->sceneState());
            if (auto* scope = dynamic_cast<GuiSettingScopeDialog*>(top))
                sSceneText.push_back(scope->sceneState());
            if (auto* picker = dynamic_cast<GuiLaunchPresets*>(top))
                sSceneText.push_back(picker->sceneState());
            if (auto* editor = dynamic_cast<GuiOptionEditor*>(top))
                sSceneText.push_back(editor->sceneState());
            if (auto* prompt = dynamic_cast<GuiPasscodePrompt*>(top))
                sSceneText.push_back(prompt->sceneState());
            if (auto* glyphScreen = dynamic_cast<GlyphTestScreen*>(top)) {
                for (const std::string& line : glyphScreen->sceneState())
                    sSceneText.push_back(line);
            }
            if (!sPasscodeMode.empty())
                sSceneText.push_back("passcode-mode=" + sPasscodeMode);
            if (!sPasscodeResult.empty())
                sSceneText.push_back("passcode-result=" + sPasscodeResult);
            std::sort(sSceneText.begin(), sSceneText.end());
            sSceneTextFrame = sFrame;
        }

        return sSceneText;
    }

    bool sceneHasView(const std::string& view)
    {
        const ViewController::ViewMode mode {ViewController::getInstance()->getState().viewing};

        if (view == "gamelist")
            return mode == ViewController::ViewMode::GAMELIST;

        return mode == ViewController::ViewMode::SYSTEM_SELECT;
    }

    bool sceneHasText(const std::string& needle)
    {
        for (const std::string& line : sceneText()) {
            if (line.find(needle) != std::string::npos)
                return true;
        }

        return false;
    }

    bool printScene(const std::string& name)
    {
        const int width {static_cast<int>(Renderer::getScreenWidth())};
        const int height {static_cast<int>(Renderer::getScreenHeight())};
        std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

#if defined(ES_DE_CODEC_UI_TESTS)
        if (!UiTest::saveCodecFrame(name, width, height, pixels))
            return false;
#else
        if (std::getenv("ES_DE_UI_SAVE_FRAMES") != nullptr) {
            std::string error;
            if (!UiTestCapture::writePpm(name + ".ppm", pixels.data(), width, height, 0, 0, width,
                                         height, error)) {
                std::printf("[ui-test] FAIL could not write frame capture: %s\n", error.c_str());
                return false;
            }
        }
#endif

        const std::uint64_t full {fnv1a(pixels.data(), pixels.size())};
        const std::uint64_t top {
            fnv1a(pixels.data(), static_cast<std::size_t>(width) * (height / 2) * 4)};
        const std::uint64_t bottom {
            fnv1a(pixels.data() + static_cast<std::size_t>(width) * (height / 2) * 4,
                  static_cast<std::size_t>(width) * (height - height / 2) * 4)};

        std::printf("[ui-test] capture %s frame %d %dx%d full=%016llx top=%016llx bottom=%016llx\n",
                    name.c_str(), sFrame, width, height, static_cast<unsigned long long>(full),
                    static_cast<unsigned long long>(top), static_cast<unsigned long long>(bottom));

        const std::vector<std::string>& text {sceneText()};
        std::printf("[ui-test] capture %s text-count %zu\n", name.c_str(), text.size());
        for (const std::string& line : text)
            std::printf("[ui-test] capture %s text %s\n", name.c_str(), line.c_str());

        // Opt-in: with ES_DE_UI_TEST_CAPTURE_DIR unset this block does nothing and
        // the output above is unchanged. The name is a scenario constant, so a
        // later capture with the same name in one run overwrites the earlier file.
        const char* captureDir {getenv("ES_DE_UI_TEST_CAPTURE_DIR")};
        if (captureDir != nullptr && *captureDir != '\0') {
            const std::filesystem::path target {std::filesystem::path {captureDir} /
                                                (UiTestCapture::sanitizeName(name) + ".png")};
            const bool existed {std::filesystem::exists(target)};
            std::string error;
            if (!UiTestCapture::writePng(target.string(), pixels.data(), width, height, error)) {
                std::printf("[ui-test] FAIL could not write the capture %s: %s\n",
                            target.string().c_str(), error.c_str());
                return false;
            }
            std::printf("[ui-test] capture %s png %s%s\n", name.c_str(), target.string().c_str(),
                        existed ? " (overwrote)" : "");
        }
        return true;
    }

    bool pushKey(const std::string& name, const bool down)
    {
        SDL_Keycode key {SDLK_UNKNOWN};

        if (name == "escape")
            key = SDLK_ESCAPE;
        else if (name == "return" || name == "enter")
            key = SDLK_RETURN;
        else if (name == "backspace")
            key = SDLK_BACKSPACE;
        else if (name == "delete")
            key = SDLK_DELETE;
        else if (name == "insert")
            key = SDLK_INSERT;
        else if (name == "up")
            key = SDLK_UP;
        else if (name == "down")
            key = SDLK_DOWN;
        else if (name == "left")
            key = SDLK_LEFT;
        else if (name == "right")
            key = SDLK_RIGHT;
        else if (name == "pageup")
            key = SDLK_PAGEUP;
        else if (name == "pagedown")
            key = SDLK_PAGEDOWN;
        else if (name == "home")
            key = SDLK_HOME;
        else if (name == "end")
            key = SDLK_END;
        else
            key = SDL_GetKeyFromName(name.c_str());

        if (key == SDLK_UNKNOWN) {
            std::printf("[ui-test] FAIL unknown key \"%s\"\n", name.c_str());
            return false;
        }

        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        event.key.repeat = 0;
        event.key.keysym.sym = key;
        event.key.keysym.scancode = SDL_GetScancodeFromKey(key);
        SDL_PushEvent(&event);

        return true;
    }

    bool controllerButton(const std::string& name, Uint8& button)
    {
        if (name == "a")
            button = SDL_CONTROLLER_BUTTON_A;
        else if (name == "b")
            button = SDL_CONTROLLER_BUTTON_B;
        else if (name == "x")
            button = SDL_CONTROLLER_BUTTON_X;
        else if (name == "y")
            button = SDL_CONTROLLER_BUTTON_Y;
        else if (name == "start")
            button = SDL_CONTROLLER_BUTTON_START;
        else if (name == "back")
            button = SDL_CONTROLLER_BUTTON_BACK;
        else if (name == "up")
            button = SDL_CONTROLLER_BUTTON_DPAD_UP;
        else if (name == "down")
            button = SDL_CONTROLLER_BUTTON_DPAD_DOWN;
        else if (name == "left")
            button = SDL_CONTROLLER_BUTTON_DPAD_LEFT;
        else if (name == "right")
            button = SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
        else if (name == "leftshoulder")
            button = SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
        else if (name == "rightshoulder")
            button = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
        else
            return false;

        return true;
    }

    bool attachController()
    {
        if (sController != nullptr)
            return true;

        // The triggers the kiosk and passcode paths read are axes, so the virtual
        // controller carries the full axis set as well as the buttons.
        const int index {SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                                   SDL_CONTROLLER_AXIS_MAX,
                                                   SDL_CONTROLLER_BUTTON_MAX, 0)};
        if (index < 0) {
            std::printf("[ui-test] FAIL could not attach a virtual controller: %s\n",
                        SDL_GetError());
            return false;
        }

        sController = SDL_GameControllerOpen(index);
        if (sController == nullptr) {
            std::printf("[ui-test] FAIL could not open the virtual controller: %s\n",
                        SDL_GetError());
            return false;
        }

        sControllerId = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(sController));
        std::printf("[ui-test] controller attached instance=%d\n", static_cast<int>(sControllerId));

        return true;
    }

    bool pushTrigger(const std::string& name, const bool down)
    {
        int axis {-1};
        if (name == "lefttrigger")
            axis = SDL_CONTROLLER_AXIS_TRIGGERLEFT;
        else if (name == "righttrigger")
            axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
        else
            return false;

        if (!attachController())
            return false;

        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_CONTROLLERAXISMOTION;
        event.caxis.which = sControllerId;
        event.caxis.axis = axis;
        event.caxis.value = down ? 32767 : 0;
        SDL_PushEvent(&event);

        return true;
    }

    bool pushController(const std::string& name, const bool down)
    {
        Uint8 button {0};
        if (!controllerButton(name, button)) {
            if (pushTrigger(name, down))
                return true;
            std::printf("[ui-test] FAIL unknown controller button \"%s\"\n", name.c_str());
            return false;
        }

        if (!attachController())
            return false;

        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
        event.cbutton.which = sControllerId;
        event.cbutton.button = button;
        event.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
        SDL_PushEvent(&event);

        return true;
    }

    void pushText(const std::string& text)
    {
        // A pushed SDL2 text event segfaults inside SDL_PushEvent: sdl2-compat bridges the
        // SDL2 event, whose text lives in an inline fixed-size buffer, to the SDL3 text event,
        // whose string has different ownership, and SDL3 dereferences the wrong pointer. Key and
        // controller events carry no pointer payload and are unaffected.
        //
        // Deliver the text through the same entry point main() uses for SDL_TEXTINPUT, so the
        // text still travels the application's real text-input path without the broken bridge.
        Window* window {Window::getInstance()};
        if (window != nullptr) {
            // The text component masks injected text while a key is being processed; real typing
            // works because SDL sends KEYDOWN (which unmasks) just before TEXTINPUT. A scenario
            // has no such key, so it takes the paste path, which the component accepts while
            // masked and which inserts the text the same way.
            window->textInput(text, true);
        }
    }

    void openPasscodePrompt(const std::string& mode, const std::string& expected)
    {
        sPasscodeMode = mode;
        sPasscodeResult.clear();
        Window* window {Window::getInstance()};
        if (window == nullptr) {
            sPasscodeResult = "no-window";
            return;
        }

        if (mode == "verify" || mode == "verify-nocancel") {
            const char* stored {std::getenv("ES_DE_UI_PASSCODE_HASH")};
            if (stored == nullptr || *stored == '\0') {
                std::printf("[ui-test] FAIL the scenario has no passcode.hash to verify\n");
                sPasscodeResult = "missing-hash";
                return;
            }
            window->pushGui(new GuiPasscodePrompt(
                std::string {stored}, [] { sPasscodeResult = "verified"; },
                [] { sPasscodeResult = "cancelled"; }, mode != "verify-nocancel"));
            return;
        }

        window->pushGui(new GuiPasscodePrompt(
            [expected](const std::string& stored) {
                std::vector<unsigned char> salt;
                std::vector<unsigned char> key;
                std::string error;
                const bool parsed {PasscodeHash::parseStored(stored, salt, key, error)};
                sPasscodeResult =
                    (parsed && PasscodeHash::verify(stored, expected)) ? "saved" : "saved-invalid";
            },
            [] { sPasscodeResult = "cancelled"; }, mode != "set-nocancel"));
    }

    void pushQuit()
    {
        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_QUIT;
        SDL_PushEvent(&event);
    }

    void fail(const UiTest::Step& step, const std::string& message)
    {
        sFailed = true;
        std::printf("[ui-test] FAIL line %d: %s\n", step.line, message.c_str());
        for (const std::string& line : sceneText())
            std::printf("[ui-test] scene %s\n", line.c_str());
        pushQuit();
    }

} // namespace

bool UiTest::isActive()
{
    const char* scriptPath {getenv("ES_DE_UI_TEST_SCRIPT")};
    return scriptPath != nullptr && *scriptPath != '\0';
}

void UiTest::initialize()
{
    const char* scriptPath {getenv("ES_DE_UI_TEST_SCRIPT")};
    if (scriptPath == nullptr || *scriptPath == '\0')
        return;

    sEnabled = true;
    // A power action in a chooser scenario must never shut down the build host. Record the
    // command instead so the runner can assert which action was requested.
    Utils::Platform::setShutdownCommandRunnerForTesting([](const std::string& command) {
        std::printf("[ui-test] shutdown-command %s\n", command.c_str());
        return 0;
    });
    std::printf("[ui-test] WARNING: the UI test driver is active, script %s. "
                "The frontend is being driven by injected SDL events.\n",
                scriptPath);

    std::ifstream file {scriptPath};
    if (!file) {
        std::printf("[ui-test] FAIL could not read the script %s\n", scriptPath);
        sFailed = true;
        pushQuit();
        return;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    std::string error;
    if (!parseScript(buffer.str(), sSteps, error)) {
        std::printf("[ui-test] FAIL invalid script: %s\n", error.c_str());
        sFailed = true;
        pushQuit();
        return;
    }

    if (std::getenv("ES_DE_UI_TEST_GLYPH_CASE") != nullptr && Window::getInstance() != nullptr)
        Window::getInstance()->pushGui(new GlyphTestScreen());
}

#if defined(ES_DE_CODEC_UI_TESTS)
int UiTest::adjustDeltaTime(int deltaTime)
{
    if (!sEnabled || sFailed)
        return deltaTime;
    const auto step {codecFrameStep(deltaTime)};
    if (step)
        return *step;

    sFailed = true;
    pushQuit();
    return deltaTime;
}
#endif

void UiTest::frame()
{
    if (!sEnabled || sFailed || sFinished)
        return;

    ++sFrame;

    while (sIndex < sSteps.size()) {
        Step& step {sSteps[sIndex]};

        switch (step.verb) {
            case Verb::waitFrames: {
                if (step.frames > 0) {
                    --step.frames;
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::waitView: {
                if (sceneHasView(step.text)) {
                    ++sIndex;
                    break;
                }
                if (--step.frames <= 0) {
                    fail(step, "timed out waiting for the " + step.text + " view");
                    return;
                }
                return;
            }
            case Verb::waitFile: {
                std::error_code pathError;
                const std::filesystem::path root {
                    std::filesystem::canonical(std::filesystem::current_path(), pathError)};
                if (pathError) {
                    fail(step, "wait-file cannot resolve the run directory");
                    return;
                }
                const std::filesystem::path candidate {root / step.text};
                std::error_code statusError;
                const auto status {std::filesystem::status(candidate, statusError)};
                if (!statusError && std::filesystem::exists(status)) {
                    if (!std::filesystem::is_regular_file(status)) {
                        fail(step, "wait-file only reads a regular harness log");
                        return;
                    }
                    const auto target {std::filesystem::canonical(candidate, pathError)};
                    const auto relative {std::filesystem::relative(target, root, pathError)};
                    if (pathError || relative.empty() || *relative.begin() == "..") {
                        fail(step, "wait-file path escaped the run directory");
                        return;
                    }
                    const auto size {std::filesystem::file_size(target, pathError)};
                    if (pathError || size > 64U * 1024U) {
                        fail(step, "wait-file harness log exceeds 64 KiB");
                        return;
                    }
                    std::ifstream file {target, std::ios::binary};
                    std::string contents(static_cast<std::size_t>(size), '\0');
                    if (file && !contents.empty()) {
                        file.read(contents.data(), static_cast<std::streamsize>(contents.size()));
                        contents.resize(static_cast<std::size_t>(file.gcount()));
                        std::size_t position {contents.find(step.name)};
                        if (position != std::string::npos) {
                            if (contents.find(step.name, position + 1) != std::string::npos) {
                                fail(step, "wait-file matched more than one harness log line");
                                return;
                            }
                            const std::size_t lineStart {
                                position == 0 ? 0 : contents.rfind('\n', position - 1) + 1};
                            const std::size_t lineEnd {contents.find('\n', position)};
                            std::string line {contents.substr(
                                lineStart, lineEnd == std::string::npos ? std::string::npos :
                                                                          lineEnd - lineStart)};
                            while (!line.empty() && line.back() == '\r')
                                line.pop_back();
                            std::printf("[ui-test] wait-file matched: %s\n", line.c_str());
                            ++sIndex;
                            break;
                        }
                    }
                }
                if (--step.frames <= 0) {
                    fail(step, "timed out waiting for the file \"" + step.text +
                                   "\" to contain \"" + step.name + "\"");
                    return;
                }
                return;
            }
            case Verb::release: {
                std::error_code pathError;
                const std::filesystem::path root {
                    std::filesystem::canonical(std::filesystem::current_path(), pathError)};
                if (pathError) {
                    fail(step, "release cannot resolve the run directory");
                    return;
                }
                const auto directory {
                    std::filesystem::canonical(root / "fake-configurator", pathError)};
                std::error_code statusError;
                if (pathError || directory != root / "fake-configurator" ||
                    !std::filesystem::is_directory(
                        std::filesystem::status(directory, statusError))) {
                    fail(step, "release needs the staged fake-configurator directory");
                    return;
                }
                const auto target {directory / ("release-" + step.text)};
                if (target.parent_path() != directory) {
                    fail(step, "release marker escaped the fake-configurator directory");
                    return;
                }
                const auto existing {std::filesystem::symlink_status(target, statusError)};
                if (!statusError && std::filesystem::exists(existing)) {
                    fail(step, "release marker already exists");
                    return;
                }
                std::error_code createError;
                if (!std::filesystem::create_directory(target, createError) || createError) {
                    fail(step, "could not create the release marker directory");
                    return;
                }
                std::printf("[ui-test] release %s\n", step.text.c_str());
                ++sIndex;
                break;
            }
            case Verb::waitText: {
                if (sceneHasText(step.text)) {
                    ++sIndex;
                    break;
                }
                if (--step.frames <= 0) {
                    fail(step, "timed out waiting for \"" + step.text + "\"");
                    return;
                }
                return;
            }
            case Verb::assertText: {
                if (!sceneHasText(step.text)) {
                    fail(step, "the scene does not show \"" + step.text + "\"");
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::assertAbsent: {
                if (sceneHasText(step.text)) {
                    fail(step, "the scene still shows \"" + step.text + "\"");
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::assertCursor: {
                ViewController* controller {ViewController::getInstance()};
                const std::shared_ptr<GamelistView> view {
                    controller->getGamelistView(controller->getState().getSystem())};
                FileData* cursor {view ? view->getCursor() : nullptr};
                if (cursor == nullptr) {
                    fail(step, "there is no active gamelist cursor");
                    return;
                }
                if (cursor->getName() != step.text) {
                    fail(step, "the gamelist cursor is \"" + cursor->getName() + "\"");
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::assertGuiStack: {
                const int size {Window::getInstance()->getGuiStackSize()};
                if (size != step.count) {
                    fail(step, "the GUI stack has " + std::to_string(size) + " entries, expected " +
                                   std::to_string(step.count));
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::capture: {
                if (!printScene(step.text)) {
                    fail(step, "could not write the capture \"" + step.text + "\"");
                    return;
                }
                ++sIndex;
                break;
            }
            case Verb::key: {
                if (!pushKey(step.name, step.pressed)) {
                    fail(step, "could not push the key \"" + step.name + "\"");
                    return;
                }
                std::printf("[ui-test] key %s %s\n", step.name.c_str(),
                            step.pressed ? "down" : "up");
                ++sIndex;
                break;
            }
            case Verb::controller: {
                if (!pushController(step.name, step.pressed)) {
                    fail(step, "could not push the controller button \"" + step.name + "\"");
                    return;
                }
                std::printf("[ui-test] controller %s %s\n", step.name.c_str(),
                            step.pressed ? "down" : "up");
                ++sIndex;
                break;
            }
            case Verb::text: {
                pushText(step.text);
                std::printf("[ui-test] text %s\n", step.text.c_str());
                ++sIndex;
                break;
            }
            case Verb::passcodeVerify:
            case Verb::passcodeVerifyNoCancel: {
                const std::string mode {step.verb == Verb::passcodeVerify ? "verify" :
                                                                            "verify-nocancel"};
                std::printf("[ui-test] passcode-%s\n", mode.c_str());
                openPasscodePrompt(mode, "");
                ++sIndex;
                break;
            }
            case Verb::passcodeSet:
            case Verb::passcodeSetNoCancel: {
                const std::string mode {step.verb == Verb::passcodeSet ? "set" : "set-nocancel"};
                std::printf("[ui-test] passcode-%s %s\n", mode.c_str(), step.text.c_str());
                openPasscodePrompt(mode, step.text);
                ++sIndex;
                break;
            }
            case Verb::expectExit: {
                std::printf("[ui-test] expect-exit\n");
                sExitExpected = true;
                ++sIndex;
                break;
            }
            case Verb::quit: {
                std::printf("[ui-test] PASS %zu steps\n", sSteps.size());
                sFinished = true;
                ++sIndex;
                pushQuit();
                return;
            }
        }
    }

    if (!sFinished && sIndex >= sSteps.size() && !sExitExpected) {
        const Step last {sSteps.back()};
        fail(last, "the script ended without quit");
    }
}
