//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  MainMenuFooter.h
//
//  The application version line shared by the main, kiosk and guest menus, so
//  every main menu has the same bottom chrome.
//

#ifndef ES_APP_GUIS_MAIN_MENU_FOOTER_H
#define ES_APP_GUIS_MAIN_MENU_FOOTER_H

#include <string>

class TextComponent;

namespace MainMenuFooter
{
    std::string versionText();
    void apply(TextComponent& version, unsigned int color);
} // namespace MainMenuFooter

#endif // ES_APP_GUIS_MAIN_MENU_FOOTER_H
