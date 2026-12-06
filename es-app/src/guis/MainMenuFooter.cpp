//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  MainMenuFooter.cpp
//

#include "guis/MainMenuFooter.h"

#include "ApplicationVersion.h"

#include "components/TextComponent.h"
#include "resources/Font.h"
#include "utils/StringUtil.h"

namespace
{
    constexpr const char* sApplicationName {"ES-DE"};
} // namespace

namespace MainMenuFooter
{
    std::string versionText()
    {
#if defined(IS_PRERELEASE)
#if defined(__ANDROID__)
        return std::string {sApplicationName} + "  " +
               Utils::String::toUpper(PROGRAM_VERSION_STRING) + "-" +
               std::to_string(ANDROID_VERSION_CODE) + " (Built " + __DATE__ + ")";
#else
        return std::string {sApplicationName} + "  " +
               Utils::String::toUpper(PROGRAM_VERSION_STRING) + " (Built " + __DATE__ + ")";
#endif
#else
#if defined(__ANDROID__)
        return std::string {sApplicationName} + "  " +
               Utils::String::toUpper(PROGRAM_VERSION_STRING) + "-" +
               std::to_string(ANDROID_VERSION_CODE);
#else
        return std::string {sApplicationName} + "  " +
               Utils::String::toUpper(PROGRAM_VERSION_STRING);
#endif
#endif
    }

    void apply(TextComponent& version, const unsigned int color)
    {
        version.setFont(Font::get(FONT_SIZE_SMALL));
        version.setAutoCalcExtent(glm::ivec2 {0, 0});
        version.setColor(color);
        version.setText(versionText());
        version.setHorizontalAlignment(ALIGN_CENTER);
    }
} // namespace MainMenuFooter
