//  SPDX-License-Identifier: MIT

#ifndef ES_APP_CODEC_UI_TEST_H
#define ES_APP_CODEC_UI_TEST_H

#include <optional>
#include <string>
#include <vector>

namespace UiTest
{
    int adjustDeltaTime(int deltaTime);
    std::optional<int> codecFrameStep(int deltaTime);
    bool saveCodecFrame(const std::string& name,
                        int width,
                        int height,
                        const std::vector<unsigned char>& pixels);
}

#endif
