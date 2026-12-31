#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  CMakeLists.txt (es-app)
#
#  CMake configuration for es-app
#  Also contains the application packaging configuration.
#

project(es-de)

#---------------------------------------------------------------------------------------------------
# Embedded profile schema plan.
#
# The numbered SQL batches and plan.txt are the single source for the profile store schema.
# GenerateProfileSchema.cmake validates the plan and embeds the batches at build time. The
# CONFIGURE_DEPENDS glob and the configure-time stamp make a deleted, added or edited input
# regenerate the generated header and source in the build tree.

set(ES_PROFILE_SCHEMA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/schema)
set(ES_PROFILE_SCHEMA_PLAN ${ES_PROFILE_SCHEMA_DIR}/plan.txt)
set(ES_PROFILE_SCHEMA_GENERATOR ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateProfileSchema.cmake)
set(ES_PROFILE_SCHEMA_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(ES_PROFILE_SCHEMA_GENERATED_HEADER
    ${ES_PROFILE_SCHEMA_GENERATED_DIR}/profiles/ProfileSchemaGenerated.h)
set(ES_PROFILE_SCHEMA_GENERATED_SOURCE
    ${ES_PROFILE_SCHEMA_GENERATED_DIR}/profiles/ProfileSchemaGenerated.cpp)
file(GLOB ES_PROFILE_SCHEMA_SQL_FILES CONFIGURE_DEPENDS "${ES_PROFILE_SCHEMA_DIR}/*.sql")
set(ES_PROFILE_SCHEMA_STAMP ${CMAKE_CURRENT_BINARY_DIR}/es-profile-schema.stamp)
file(TOUCH ${ES_PROFILE_SCHEMA_STAMP})

add_custom_command(
    OUTPUT ${ES_PROFILE_SCHEMA_GENERATED_HEADER} ${ES_PROFILE_SCHEMA_GENERATED_SOURCE}
    COMMAND ${CMAKE_COMMAND}
            -DPLAN_MANIFEST=${ES_PROFILE_SCHEMA_PLAN}
            -DSCHEMA_DIR=${ES_PROFILE_SCHEMA_DIR}
            -DOUTPUT_HEADER=${ES_PROFILE_SCHEMA_GENERATED_HEADER}
            -DOUTPUT_SOURCE=${ES_PROFILE_SCHEMA_GENERATED_SOURCE}
            -P ${ES_PROFILE_SCHEMA_GENERATOR}
    DEPENDS ${ES_PROFILE_SCHEMA_PLAN} ${ES_PROFILE_SCHEMA_GENERATOR}
            ${ES_PROFILE_SCHEMA_SQL_FILES} ${ES_PROFILE_SCHEMA_STAMP}
    COMMENT "Generating the embedded profile schema plan"
    VERBATIM)
add_custom_target(es-profile-schema-generated
    DEPENDS ${ES_PROFILE_SCHEMA_GENERATED_HEADER} ${ES_PROFILE_SCHEMA_GENERATED_SOURCE})
include_directories(${ES_PROFILE_SCHEMA_GENERATED_DIR})

set(ES_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ApplicationUpdater.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BluetoothAudioPrompt.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BluetoothAudioPromptTracker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CollectionSystemsManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileData.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileFilterIndex.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileSorts.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GamelistDualRoot.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GamelistFileParser.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MediaViewer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MetaData.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MiximageGenerator.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlatformId.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PDFViewer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Screensaver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemCommand.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemCommandParser.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemData.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UIModeController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/VolumeControl.h

    # GUIs
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAlternativeEmulators.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiBluetoothSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDisplayConfirmation.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGraphicsSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiWifiSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiApplicationUpdater.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiCollectionSystemsOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGameImporter.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGamelistFilter.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGamelistOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiLaunchPresets.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/LaunchMenuLayout.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiLaunchScreen.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMediaViewerOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiHistory.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiKioskMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/MainMenuFooter.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfile.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileChooser.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDeviceSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileSecurity.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMetaDataEd.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGuestMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOfflineGenerator.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOnboarding.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOptionEditor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOrphanedDataCleanup.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiPasscodePrompt.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperMulti.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperSearch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperSingle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScreensaverOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSettingScopeDialog.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAccountsMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/ProfileHeaderStrip.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiChooserSystemMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiWelcome.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAvatarPicker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSoundSettings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSystemStatusOptions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiThemeDownloader.h

    # Scrapers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/GamesDBJSONScraper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/GamesDBJSONScraperResources.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/Scraper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/ScreenScraper.h

    # Views
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/GamelistBase.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/GamelistView.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/SystemView.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/ViewController.h

    # Profiles
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/AccountSwitch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/AvatarManifest.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ConfiguratorClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ConfiguratorRunner.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DaemonRpcClient.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DevicePresets.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DeviceSettingsStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DisplaySettingsModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/GuestExit.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/IntegratedLaunch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/KioskExit.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchExecution.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetEditor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetMarker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetPicker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetResolver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/OptionEditorMenu.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PasscodeEntry.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PasscodeHash.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PortsSmartFolder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileDatabase.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSchema.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSnapshot.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileJson.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileMetadata.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfilePresetStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSqlite.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/TemporaryFile.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileChooserModel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileChooserController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileMode.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileRbac.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileRecordKey.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSettingsBundle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSettingsStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateFile.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateJson.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateSqliteStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/HistoryRefresh.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/HistoryRefreshApply.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileInfoDraft.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSwitch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSwitchUi.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiActionGuard.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/RevisionStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/RevisionSummary.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/SessionAction.h
)

set(ES_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ApplicationUpdater.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BluetoothAudioPrompt.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/BluetoothAudioPromptTracker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/CollectionSystemsManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileData.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileFilterIndex.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FileSorts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GamelistDualRoot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GamelistFileParser.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MediaViewer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MetaData.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MiximageGenerator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlatformId.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PDFViewer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Screensaver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemCommandParser.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemData.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UIModeController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/VolumeControl.cpp

    # GUIs
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAlternativeEmulators.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiBluetoothSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDisplayConfirmation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGraphicsSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiWifiSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiApplicationUpdater.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiCollectionSystemsOptions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGameImporter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGamelistFilter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGamelistOptions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiLaunchPresets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/LaunchMenuLayout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiLaunchScreen.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiHistory.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiKioskMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/MainMenuFooter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfile.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileChooser.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDeviceSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiProfileSecurity.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMediaViewerOptions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMetaDataEd.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiGuestMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOfflineGenerator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOnboarding.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOptionEditor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOptionEditorRows.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiOrphanedDataCleanup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiPasscodePrompt.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperMulti.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScraperSingle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiScreensaverOptions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSettingScopeDialog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAccountsMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/ProfileHeaderStrip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiChooserSystemMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiWelcome.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiAvatarPicker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSoundSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiSystemStatusOptions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiThemeDownloader.cpp

    # Scrapers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/GamesDBJSONScraper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/GamesDBJSONScraperResources.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/Scraper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scrapers/ScreenScraper.cpp

    # Views
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/GamelistBase.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/GamelistView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/SystemView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/views/ViewController.cpp

    # Profiles
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/AvatarManifest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ConfiguratorClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ConfiguratorRunner.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DevicePresets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/IntegratedLaunch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchExecution.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetEditor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetMarker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetPicker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/LaunchPresetResolver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/OptionEditorMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PortsSmartFolder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileDatabase.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSchema.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSnapshot.cpp
    ${ES_PROFILE_SCHEMA_GENERATED_SOURCE}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileJson.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileMetadata.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfilePresetStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileChooserModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileChooserController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PasscodeEntry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/PasscodeHash.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileMode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileRbac.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileRecordKey.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSettingsBundle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSettingsStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateFile.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateJson.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileStateSqliteStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileInfoDraft.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/GuestExit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DaemonRpcClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DeviceSettingsStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DisplaySettingsModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/KioskExit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSwitch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/ProfileSwitchUi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiActionGuard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/RevisionStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/SessionAction.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/RevisionSummary.cpp
)

if(WIN32)
    list(APPEND ES_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.rc)
endif()

#---------------------------------------------------------------------------------------------------
# Shared application objects.
#
# The frontend binary and the test executable compile the same translation units, so the tests can
# construct the gamelist data structures. Only main() stays target-specific.
# POSITION_INDEPENDENT_CODE is required because Android links these objects into a MODULE.
# IOS defines its own target and does not use this library.

if(NOT IOS)
    set(ES_APP_OBJECT_SOURCES ${ES_SOURCES})
    # main() and the Windows resource file belong to the executable, not the object library.
    list(REMOVE_ITEM ES_APP_OBJECT_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
                     ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.rc)
    add_library(es-app-objects OBJECT ${ES_APP_OBJECT_SOURCES} ${ES_HEADERS})
    set_target_properties(es-app-objects PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(es-app-objects PUBLIC ${COMMON_INCLUDE_DIRS}
                                                     ${CMAKE_CURRENT_SOURCE_DIR}/src
                                                     ${ES_PROFILE_SCHEMA_GENERATED_DIR})
    add_dependencies(es-app-objects es-profile-schema-generated)

    # The UI test driver is target-specific. The shipped frontend links the no-op
    # stub; only es-de-ui-test links the real driver and its environment strings.
    add_library(es-app-ui-test-stub OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestDriverStub.cpp)
    set_target_properties(es-app-ui-test-stub PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(es-app-ui-test-stub PUBLIC ${COMMON_INCLUDE_DIRS}
                                                          ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_dependencies(es-app-ui-test-stub es-profile-schema-generated)

    add_library(es-app-ui-test-driver OBJECT
                ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestDriver.cpp
                ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestCapture.cpp
                ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestScript.cpp)
    set_target_properties(es-app-ui-test-driver PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(es-app-ui-test-driver PUBLIC ${COMMON_INCLUDE_DIRS}
                                                            ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_dependencies(es-app-ui-test-driver es-profile-schema-generated)
endif()

#---------------------------------------------------------------------------------------------------
# OS-specific installation and package generation setup.

# Define target.
if(IOS)
    include(${CMAKE_SOURCE_DIR}/ios/cmake/ios.cmake)
elseif(APPLE)
    include_directories(${COMMON_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_executable(ES-DE ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp ${ES_HEADERS})
    target_link_libraries(ES-DE ${COMMON_LIBRARIES} "-framework CoreFoundation -framework IOKit"
                                                    "-framework SystemConfiguration"
                                                    "-framework IOBluetooth" es-app-objects
                                                    es-app-ui-test-stub es-core
                                                    lunasvg::lunasvg)
    add_dependencies(ES-DE es-profile-schema-generated)
    set_target_properties(ES-DE PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    if(CMAKE_CXX_COMPILER_VERSION GREATER_EQUAL 15.0.0)
        target_link_options(ES-DE PRIVATE LINKER:-no_warn_duplicate_libraries)
    endif()
elseif(WIN32)
    include_directories(${COMMON_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_executable(ES-DE WIN32 ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.rc ${ES_HEADERS})
    target_link_libraries(ES-DE ${COMMON_LIBRARIES} es-app-objects es-app-ui-test-stub es-core
                          lunasvg::lunasvg)
    add_dependencies(ES-DE es-profile-schema-generated)
    set_target_properties(ES-DE PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
elseif(ANDROID)
    include_directories(${COMMON_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_library(main MODULE ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp ${ES_HEADERS})
    target_link_libraries(main PRIVATE ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS}
                          es-app-objects es-app-ui-test-stub es-core
                          es-pdf-convert lunasvg::lunasvg)
    add_dependencies(main es-profile-schema-generated)
else()
    include_directories(${COMMON_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_executable(es-de ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp ${ES_HEADERS})
    target_link_libraries(es-de ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS} es-app-objects
                          es-app-ui-test-stub es-core lunasvg::lunasvg)
    add_dependencies(es-de es-profile-schema-generated)
    set_target_properties(es-de PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

# Setup for installation and package generation.
if(WIN32)
    install(TARGETS ES-DE RUNTIME DESTINATION .)
    install(TARGETS es-pdf-convert RUNTIME DESTINATION es-pdf-converter)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
    if(CMAKE_BUILD_TYPE MATCHES Debug)
        set(CMAKE_INSTALL_DEBUG_LIBRARIES TRUE)
    endif()
    install(FILES ../avcodec-62.dll
                  ../avfilter-11.dll
                  ../avformat-62.dll
                  ../avutil-60.dll
                  ../swresample-6.dll
                  ../swscale-9.dll
                  ../freetype.dll
                  ../git2.dll
                  ../glew32.dll
                  ../harfbuzz.dll
                  ../icudt78.dll
                  ../icuin78.dll
                  ../icuuc78.dll
                  ../libcrypto-4-x64.dll
                  ../libcurl-x64.dll
                  ../libiconv-2.dll
                  ../libintl-8.dll
                  ../libssl-4-x64.dll
                  ../lunasvg.dll
                  ../plutovg.dll
                  ../pugixml.dll
                  ../rlottie.dll
                  ../SDL2.dll
                  ../vcomp140.dll
                  DESTINATION .)
    install(FILES ../es-pdf-converter/charset.dll
                  ../es-pdf-converter/deflate.dll
                  ../es-pdf-converter/freetype.dll
                  ../es-pdf-converter/iconv.dll
                  ../es-pdf-converter/jpeg8.dll
                  ../es-pdf-converter/lcms2.dll
                  ../es-pdf-converter/Lerc.dll
                  ../es-pdf-converter/libcrypto-3-x64.dll
                  ../es-pdf-converter/libcurl.dll
                  ../es-pdf-converter/liblzma.dll
                  ../es-pdf-converter/libpng16.dll
                  ../es-pdf-converter/libssh2.dll
                  ../es-pdf-converter/openjp2.dll
                  ../es-pdf-converter/poppler.dll
                  ../es-pdf-converter/poppler-cpp.dll
                  ../es-pdf-converter/tiff.dll
                  ../es-pdf-converter/zlib.dll
                  ../es-pdf-converter/zstd.dll
                  DESTINATION es-pdf-converter)

    install(FILES ../LICENSE DESTINATION .)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/licenses DESTINATION .)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/linear-es-de DESTINATION themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/modern-es-de DESTINATION themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/slate-es-de DESTINATION themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/resources DESTINATION .)
elseif(APPLE AND NOT IOS)
    # For completely unknown reasons, when generating a Bundle using cpack, an extra 'Resources'
    # directory is added to the target path. Simply adding the two dots as a prefix fixes the
    # problem, but doing so would break 'make install' which was actually behaving correctly.
    # So an extra 'Resources' directory was added to the CMAKE_INSTALL_PREFIX variable as well
    # to compensate for this. It's a bad solution to the problem and there must surely be a
    # better way to fix this.
    install(TARGETS ES-DE RUNTIME DESTINATION ../MacOS)
    install(TARGETS es-pdf-convert RUNTIME DESTINATION ../MacOS)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.icns DESTINATION ../Resources)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE_Info.plist DESTINATION .. RENAME Info.plist)

    set(APPLE_DYLIB_PERMISSIONS OWNER_WRITE OWNER_READ OWNER_EXECUTE
                                GROUP_READ GROUP_EXECUTE
                                WORLD_READ WORLD_EXECUTE)

    install(FILES ${CMAKE_SOURCE_DIR}/libavcodec.62.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libavfilter.11.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libavformat.62.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libavutil.60.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libswresample.6.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libswscale.9.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libdav1d.7.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libfontconfig.1.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libfreetype.6.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libgit2.1.9.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libharfbuzz.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libicudata.78.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libicui18n.78.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libicuuc.78.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libintl.8.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libjpeg.62.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libopenjp2.7.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libpoppler-cpp.3.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libpoppler.161.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libtiff.6.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libzstd.1.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)
    install(FILES ${CMAKE_SOURCE_DIR}/libSDL2-2.0.0.dylib
        PERMISSIONS ${APPLE_DYLIB_PERMISSIONS} DESTINATION ../MacOS)

    install(FILES ${CMAKE_SOURCE_DIR}/LICENSE DESTINATION ../Resources)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/resources DESTINATION ../Resources)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/linear-es-de DESTINATION ../Resources/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/modern-es-de DESTINATION ../Resources/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/slate-es-de DESTINATION ../Resources/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/licenses DESTINATION ../Resources)
elseif(HAIKU)
    install(TARGETS es-de RUNTIME DESTINATION apps)
    install(TARGETS es-pdf-convert RUNTIME DESTINATION apps)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/es-de.6.gz
        DESTINATION documentation/man/man6)
    install(FILES ${CMAKE_SOURCE_DIR}/LICENSE
        DESTINATION data/es-de)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/licenses
        DESTINATION data/es-de)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/linear-es-de
        DESTINATION data/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/modern-es-de
        DESTINATION data/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/slate-es-de
        DESTINATION data/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/resources
        DESTINATION data/es-de)
elseif(NOT ANDROID AND NOT IOS)
    install(TARGETS es-de RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/bin)
    install(TARGETS es-pdf-convert RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/bin)
    if(CMAKE_SYSTEM_NAME MATCHES Linux OR CMAKE_SYSTEM_NAME MATCHES FreeBSD)
        install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/es-de.6.gz
            DESTINATION ${CMAKE_INSTALL_PREFIX}/share/man/man6)
    else()
        install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/es-de.6.gz
            DESTINATION ${CMAKE_INSTALL_PREFIX}/man/man6)
    endif()
    install(FILES ${CMAKE_SOURCE_DIR}/LICENSE
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/org.es_de.frontend.desktop
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/applications)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/org.es_de.frontend.svg
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/pixmaps)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/org.es_de.frontend.svg
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor/scalable/apps)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/org.es_de.frontend.appdata.xml
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/metainfo)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/licenses
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/linear-es-de
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/modern-es-de
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/themes/slate-es-de
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de/themes)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/resources
        DESTINATION ${CMAKE_INSTALL_PREFIX}/share/es-de)
endif()

include(InstallRequiredSystemLibraries)

#---------------------------------------------------------------------------------------------------
# General CPack settings.

set(CPACK_PACKAGE_NAME es-de)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Gaming frontend")
set(CPACK_PACKAGE_DESCRIPTION "ES-DE is a frontend for browsing and launching games from your multi-platform collection.")
set(CPACK_PACKAGE_VERSION ${ES_VERSION})

if(APPLE)
    # Shorter line length license file to be able to fit inside the drag-and-drop installer window without introducing extra line breaks.
    set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE_LICENSE_macOS)
elseif(WIN32)
    # The installer window looks a bit different on Windows so a specific file for this OS is required.
    set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE_LICENSE_Windows)
else()
    set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_SOURCE_DIR}/LICENSE)
endif()
set(CPACK_PACKAGE_VENDOR "Northwestern Software AB")

# Use the shorter x64 descriptor for the x86_64/AMD64 architecture.
if(CMAKE_SYSTEM_PROCESSOR MATCHES x86_64 OR CMAKE_SYSTEM_PROCESSOR MATCHES AMD64)
    set(CPU_ARCHITECTURE x64)
else()
    set(CPU_ARCHITECTURE ${CMAKE_SYSTEM_PROCESSOR})
endif()

# Settings per operating system and generator type.
if(APPLE)
    # In case we're cross-compiling for x86_64 using an ARM processor.
    if(CPU_ARCHITECTURE MATCHES arm64 AND CMAKE_OSX_ARCHITECTURES MATCHES x86_64)
        set(CPU_ARCHITECTURE x64)
    endif()

    set(CPACK_GENERATOR Bundle)
    set(CPACK_PACKAGE_FILE_NAME ES-DE_${CPACK_PACKAGE_VERSION}-${CPU_ARCHITECTURE})
    set(CPACK_DMG_VOLUME_NAME "ES-DE ${CPACK_PACKAGE_VERSION}")
    set(CPACK_PACKAGE_ICON ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.icns)
    set(CPACK_DMG_DS_STORE ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE_DS_Store)
    set(CPACK_BUNDLE_NAME "ES-DE")
    set(CPACK_BUNDLE_ICON ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.icns)
    set(CPACK_BUNDLE_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE_Info.plist)
    if(MACOS_CODESIGN_IDENTITY)
        set(CPACK_BUNDLE_APPLE_CERT_APP "Developer ID Application: ${MACOS_CODESIGN_IDENTITY}")
        set(CPACK_BUNDLE_APPLE_CODESIGN_PARAMETER "--deep --force --options runtime")
    endif()
elseif(WIN32)
    set(CPACK_GENERATOR NSIS)
    set(CPACK_PACKAGE_FILE_NAME ES-DE_${CPACK_PACKAGE_VERSION}-${CPU_ARCHITECTURE})
    set(CPACK_PACKAGE_INSTALL_DIRECTORY ES-DE)
    set(CPACK_PACKAGE_EXECUTABLES ES-DE ES-DE)
    set(CPACK_NSIS_INSTALL_ROOT ${PROGRAMFILES64})
    set(CPACK_NSIS_EXECUTABLES_DIRECTORY .)
    set(CPACK_NSIS_MUI_ICON ${CMAKE_CURRENT_SOURCE_DIR}/assets/ES-DE.ico)
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_DISPLAY_NAME "ES-DE ${CPACK_PACKAGE_VERSION}")
    set(CPACK_NSIS_PACKAGE_NAME "ES-DE")
    set(CPACK_NSIS_INSTALLED_ICON_NAME ES-DE.exe)
    set(CPACK_NSIS_WELCOME_TITLE "ES-DE Installer")
    set(CPACK_NSIS_FINISH_TITLE "ES-DE Installation Completed")
    set(CPACK_NSIS_MANIFEST_DPI_AWARE ON)
    set(CPACK_NSIS_MENU_LINKS "https://es-de.org" "ES-DE Website")
else()
    set(CPACK_PACKAGE_INSTALL_DIRECTORY es-de_${CMAKE_PACKAGE_VERSION})
    set(CPACK_PACKAGE_EXECUTABLES es-de es-de)
    if(LINUX_CPACK_GENERATOR MATCHES DEB)
        set(CPACK_GENERATOR DEB)
    endif()
    set(CPACK_DEBIAN_FILE_NAME es-de_${CPACK_PACKAGE_VERSION}-${CPU_ARCHITECTURE}.deb)
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Leon Styhre <leon.styhre@nw-soft.com>")
    set(CPACK_DEBIAN_PACKAGE_HOMEPAGE https://es-de.org)
    set(CPACK_DEBIAN_PACKAGE_SECTION games)
    set(CPACK_DEBIAN_PACKAGE_PRIORITY optional)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    if(LINUX_CPACK_GENERATOR MATCHES RPM)
        set(CPACK_GENERATOR RPM)
    endif()
    set(CPACK_RPM_FILE_NAME es-de_${CPACK_PACKAGE_VERSION}-${CPU_ARCHITECTURE}.rpm)
    set(CPACK_RPM_PACKAGE_DESCRIPTION ${CPACK_PACKAGE_DESCRIPTION})
    set(CPACK_RPM_PACKAGE_LICENSE MIT)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX})
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/bin)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/icons)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor/scalable)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor/scalable/apps)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/man)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/man/man6)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/metainfo)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/pixmaps)
    list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION ${CMAKE_INSTALL_PREFIX}/share/applications)
endif()

#---------------------------------------------------------------------------------------------------
# Tests.
#
# These cover es-app code that needs the gamelist metadata implementation, so they cannot live in
# the es-core test executable. The harness is the same plain one used there.

if(BUILD_TESTS)
    if(NOT TARGET es-app-objects)
        message(FATAL_ERROR "The es-app tests link es-app-objects, which this platform does not "
                            "build")
    endif()

    # REQUIRED: a missing interpreter must fail the configure, never skip the UI test.
    find_program(PYTHON3_EXECUTABLE python3 REQUIRED)

    # Give the codec suite its own frontend. The normal executable and the legacy UI suite
    # continue using the existing driver without codec test instrumentation.
    add_library(es-app-codec-test-objects OBJECT ${ES_APP_OBJECT_SOURCES} ${ES_HEADERS}
                src/UiTestDriver.cpp tests/ui/CodecUiTest.cpp)
    target_include_directories(es-app-codec-test-objects PUBLIC ${COMMON_INCLUDE_DIRS}
                               ${CMAKE_CURRENT_SOURCE_DIR}/src
                               ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui
                               ${ES_PROFILE_SCHEMA_GENERATED_DIR})
    target_compile_definitions(es-app-codec-test-objects PUBLIC ES_DE_CODEC_UI_TESTS
                                                              ES_DE_LAUNCH_TEST_HOOKS
                                                              ES_DE_PROFILE_DATABASE_TEST_HOOKS
                                                              ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS
                                                              ES_DE_VIEWCONTROLLER_TEST_ACCESS)
    add_dependencies(es-app-codec-test-objects es-profile-schema-generated)

    add_executable(es-app-tests
                   ${CMAKE_CURRENT_SOURCE_DIR}/../es-core/tests/TestHarness.h
                   ${CMAKE_CURRENT_SOURCE_DIR}/../es-core/tests/TestMain.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/GamelistSplitTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/GamelistPathTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/FileDataSortTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/LaunchCommandTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/LaunchPresetTestSupport.h
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/SystemCommandParserTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ConfiguratorClientTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ConfiguratorRunnerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/LaunchPresetTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/LaunchPresetEditorTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/OptionEditorMenuTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/LaunchPresetPickerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/IntegratedLaunchTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/MediaLookupTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ImageConsumerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/MiximageConsumerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileLoadTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSaveTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileDatabaseTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileMigrationRunnerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSnapshotTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfilePresetStoreTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/TestEnvironment.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/MetaDataOwnershipTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileRecordKeyTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileStateStoreTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileStateSqliteStoreTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSeededFixtureTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSettingsTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/PolicyLockTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileHistoryTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/AvatarManifestTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileMetadataTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSessionTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileInfoDraftTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/PasscodeHashTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestExitTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/KioskExitTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/DeviceSettingsStoreTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/DisplaySettingsModelTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/DaemonRpcClientTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileRbacTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSwitchUiTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiActionGuardTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileSwitchTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/SessionActionTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/BluetoothCredentialTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiCredentialTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/../es-core/tests/NitropiedMockServer.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileChooserModelTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ProfileChooserControllerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestCapture.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/src/UiTestScript.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/UiTestScriptTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/UiTestCaptureTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ViewControllerLifecycleTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/PortsModelTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/PortsSmartFolderTests.cpp)
    target_include_directories(es-app-tests PRIVATE
                               ${CMAKE_CURRENT_SOURCE_DIR}/src
                               ${CMAKE_CURRENT_SOURCE_DIR}/tests
                               ${CMAKE_CURRENT_SOURCE_DIR}/../es-core/tests)
    target_compile_definitions(es-app-tests PRIVATE
                               ES_APP_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
                               ES_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../es-core/tests/data"
                               ES_APP_UI_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/ui"
                               ES_APP_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources"
                               ES_APP_CMAKE_COMMAND="${CMAKE_COMMAND}"
                               ES_APP_PROFILE_SCHEMA_DIR="${ES_PROFILE_SCHEMA_DIR}"
                               ES_APP_PROFILE_SCHEMA_GENERATOR="${ES_PROFILE_SCHEMA_GENERATOR}"
                               PYTHON3_EXECUTABLE="${PYTHON3_EXECUTABLE}")
    add_dependencies(es-app-tests es-profile-schema-generated)
    # Same link line as es-app, as linking es-core pulls in the static LunaSVG library. The
    # application objects come first so the linker resolves their es-core references.
    target_link_libraries(es-app-tests ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS}
                          es-app-codec-test-objects es-core lunasvg::lunasvg)
    add_test(NAME es-app-tests COMMAND es-app-tests)
    set_tests_properties(es-app-tests PROPERTIES TIMEOUT 120)

    # The real UI test driver, built only for the check-phase scenarios and capture
    # helper. This target is never installed; the shipped es-de links the stub.
    add_executable(es-de-ui-test ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp ${ES_HEADERS})
    target_link_libraries(es-de-ui-test ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS} es-app-objects
                          es-app-ui-test-driver es-core lunasvg::lunasvg)
    add_dependencies(es-de-ui-test es-profile-schema-generated)
    set_target_properties(es-de-ui-test PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)

    add_executable(es-de-codec-ui-test src/main.cpp src/UiTestCapture.cpp src/UiTestScript.cpp)
    target_link_libraries(es-de-codec-ui-test ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS}
                          es-app-codec-test-objects es-core lunasvg::lunasvg)
    add_dependencies(es-de-codec-ui-test es-profile-schema-generated)

    # Runs the real frontend headless and drives it with injected SDL input.
    if(PYTHON3_EXECUTABLE)
        set(ES_UI_TEST_WORK_ROOT ${CMAKE_CURRENT_BINARY_DIR}/ui-tests)
        set(ES_UI_TEST_BASELINE_DIR ${ES_UI_TEST_WORK_ROOT}/baselines)
        add_test(NAME es-ui-tests-baseline
                 COMMAND ${PYTHON3_EXECUTABLE}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/run_ui_tests.py
                         --binary $<TARGET_FILE:es-de-ui-test>
                         --fixtures ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/fixtures
                         --scenarios ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/scenarios
                         --work-dir ${ES_UI_TEST_WORK_ROOT}/baseline
                         --scenario chooser-boot
                         --jobs 1
                         --write-baseline ${ES_UI_TEST_BASELINE_DIR}/chooser-boot.json)
        set_tests_properties(es-ui-tests-baseline PROPERTIES TIMEOUT 120
                             FIXTURES_SETUP es-ui-tests-baseline)
        foreach(shard RANGE 1 12)
            add_test(NAME es-ui-tests-${shard}
                     COMMAND ${PYTHON3_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/run_ui_tests.py
                             --binary $<TARGET_FILE:es-de-ui-test>
                             --fixtures ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/fixtures
                             --scenarios ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/scenarios
                             --work-dir ${ES_UI_TEST_WORK_ROOT}/shard-${shard}
                             --scenario-group legacy
                             --exclude-scenario chooser-boot
                             --shard ${shard}/12
                             --baseline-dir ${ES_UI_TEST_BASELINE_DIR}
                             --jobs 1)
            set_tests_properties(es-ui-tests-${shard} PROPERTIES TIMEOUT 300
                                 FIXTURES_REQUIRED es-ui-tests-baseline)
        endforeach()
        # No frontend or display: only the runner's temp-root cleanup and preservation helpers.
        add_test(NAME es-ui-runner-check
                 COMMAND ${PYTHON3_EXECUTABLE}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/runner_temp_root_check.py)
        set_tests_properties(es-ui-runner-check PROPERTIES TIMEOUT 60)
        # Guard against ticket/epic IDs and unguarded test env hooks in production sources.
        add_test(NAME es-hygiene-check
                 COMMAND ${PYTHON3_EXECUTABLE}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/hygiene_check.py
                         ${CMAKE_SOURCE_DIR})
        set_tests_properties(es-hygiene-check PROPERTIES TIMEOUT 60)
        foreach(shard RANGE 1 4)
            add_test(NAME es-codec-ui-tests-${shard}
                     COMMAND ${PYTHON3_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/run_ui_tests.py
                             --binary $<TARGET_FILE:es-de-codec-ui-test>
                             --fixtures ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/fixtures
                             --scenarios ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/scenarios
                             --work-dir ${CMAKE_CURRENT_BINARY_DIR}/codec-ui-tests/shard-${shard}
                             --scenario-group codec
                             --shard ${shard}/4
                             --jobs 1
                             --discard-passed-frames)
            set_tests_properties(es-codec-ui-tests-${shard} PROPERTIES TIMEOUT 240)
        endforeach()
    endif()
endif()

include(CPack)
