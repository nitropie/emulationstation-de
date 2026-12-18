//  SPDX-License-Identifier: MIT

#include "CodecUiTest.h"

#include "UiTestCapture.h"
#include "Window.h"
#include "views/SystemView.h"
#include "views/ViewController.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace
{
    int readSetting(const char* name)
    {
        const char* value {std::getenv(name)};
        return value ? std::atoi(value) : 0;
    }
} // namespace

namespace UiTest
{
    class SystemViewAccess
    {
    public:
        static bool replaceAnimation(SystemView& view, const std::string& path)
        {
            if (!view.mPrimary)
                return false;
            const auto cursor {view.mPrimary->getCursor()};
            if (cursor < 0 || static_cast<size_t>(cursor) >= view.mSystemElements.size())
                return false;
            auto& animations {view.mSystemElements[cursor].GIFAnimComponents};
            if (animations.size() != 1)
                return false;
            animations.front()->setAnimation(path);
            return true;
        }
    };

    std::optional<int> codecFrameStep(int deltaTime)
    {
        const int fixedStep {readSetting("ES_DE_UI_FIXED_STEP_MS")};
        if (fixedStep <= 0)
            return deltaTime;

        static int tick {0};
        ++tick;
        if (const char* replacement {std::getenv("ES_DE_UI_GIF_REPLACEMENT")};
            replacement && tick == readSetting("ES_DE_UI_GIF_REPLACEMENT_TICK")) {
            const auto view {ViewController::getInstance()->getSystemListView()};
            if (!view || !SystemViewAccess::replaceAnimation(*view, replacement)) {
                std::printf("[ui-test] FAIL cannot replace GIF animation\n");
                return std::nullopt;
            }
        }

        const int warmupTicks {readSetting("ES_DE_UI_ANIMATION_WARMUP_TICKS")};
        const int pauseStart {readSetting("ES_DE_UI_ANIMATION_PAUSE_START")};
        const int pauseEnd {readSetting("ES_DE_UI_ANIMATION_PAUSE_END")};
        if (warmupTicks > 0 || pauseStart > 0)
            Window::getInstance()->setAllowFileAnimation(tick > warmupTicks &&
                                                         !(tick >= pauseStart && tick <= pauseEnd));

        const int step {tick == readSetting("ES_DE_UI_LATE_STEP_TICK") ?
                            std::max(1, readSetting("ES_DE_UI_LATE_STEP_MS")) :
                            fixedStep};
        return step;
    }

    bool saveCodecFrame(const std::string& name,
                        int width,
                        int height,
                        const std::vector<unsigned char>& pixels)
    {
        if (!std::getenv("ES_DE_UI_SAVE_FRAMES"))
            return true;

        int left {0}, top {0}, cropWidth {width}, cropHeight {height};
        if (const char* rect {std::getenv("ES_DE_UI_CAPTURE_RECT")}; rect) {
            std::istringstream input {rect};
            std::string extra;
            if (!(input >> left >> top >> cropWidth >> cropHeight) || input >> extra || left < 0 ||
                top < 0 || cropWidth <= 0 || cropHeight <= 0 || left > width || top > height ||
                cropWidth > width - left || cropHeight > height - top) {
                std::printf("[ui-test] FAIL capture rectangle is outside the framebuffer\n");
                return false;
            }
        }

        std::string error;
        if (!UiTestCapture::writePpm(name + ".ppm", pixels.data(), width, height, left, top,
                                     cropWidth, cropHeight, error)) {
            std::printf("[ui-test] FAIL could not write frame capture: %s\n", error.c_str());
            return false;
        }
        return true;
    }
} // namespace UiTest
