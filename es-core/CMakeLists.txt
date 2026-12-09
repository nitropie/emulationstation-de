#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  CMakeLists.txt (es-core)
#
#  CMake configuration for es-core
#

project(core)

set(CORE_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ApplicationVersion.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AsyncHandle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AudioManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AudioRecovery.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GuiComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GifDecoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GifPlayback.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/HttpReq.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ImageIO.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/InputConfig.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/InputManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Log.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MameNames.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Settings.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Sound.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemStatus.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ThemeData.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Window.h

    # Audio
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioOutputManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioSinkList.h

    # Bluetooth
    ${CMAKE_CURRENT_SOURCE_DIR}/src/bluetooth/BluetoothManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/bluetooth/BluetoothManagerNitropied.h

    # Daemon session credentials, shared by the request writer and the Bluetooth thin client
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DaemonRpcSession.h

    # Wi-Fi
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiManagerNitropied.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiMessageParser.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiSecretBuffer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiState.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiTestHooks.h

    # Animations
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animations/Animation.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animations/AnimationController.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animations/LambdaAnimation.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animations/MoveCameraAnimation.h

    # Primary GUI components
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/primary/CarouselComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/primary/GridComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/primary/PrimaryComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/primary/TextListComponent.h

    # Secondary GUI components
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/AnimatedImageComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BackgroundComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BadgeComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BusyComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ButtonComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ComponentGrid.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ComponentList.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/DateTimeComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/DateTimeEditComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/FlexboxComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/GameSelectorComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/GIFAnimComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/HelpComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/IList.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ImageComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/LottieAnimComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/MenuComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/NinePatchComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/OptionListComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/RatingComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ScrollableContainer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ScrollIndicatorComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SliderComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SwitchComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SystemStatusComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/TextComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/TextEditComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/VideoComponent.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/VideoFFmpegComponent.h

    # GUIs
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDetectDevice.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiInfoPopup.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiInputConfig.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMsgBox.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiTextEditKeyboardPopup.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiTextEditPopup.h

    # Renderers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/Renderer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/RendererOpenGL.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/ShaderOpenGL.h

    # Resources
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/Font.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/ResourceManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureData.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureDataManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureResource.h

    # Utils
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/CImgUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/FileSystemUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/LocalizationUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/MathUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/StringUtil.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/TimeUtil.h
)

set(CORE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AudioRecovery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GuiComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GifDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/HttpReq.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ImageIO.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/InputConfig.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/InputManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Log.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/MameNames.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Scripting.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Settings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Sound.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SystemStatus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ThemeData.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Window.cpp

    # Audio
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioOutputManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioSinkList.cpp

    # Bluetooth
    ${CMAKE_CURRENT_SOURCE_DIR}/src/bluetooth/BluetoothManager.cpp

    # Wi-Fi
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiState.cpp

    # Animations
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animations/AnimationController.cpp

    # Secondary GUI components
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/AnimatedImageComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BackgroundComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BadgeComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/BusyComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ButtonComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ComponentGrid.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ComponentList.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/DateTimeComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/DateTimeEditComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/FlexboxComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/GIFAnimComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/HelpComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ImageComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/LottieAnimComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/MenuComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/NinePatchComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/RatingComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/ScrollableContainer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SliderComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SwitchComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/SystemStatusComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/TextComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/TextEditComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/VideoComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/components/VideoFFmpegComponent.cpp

    # GUIs
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiDetectDevice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiInfoPopup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiInputConfig.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiMsgBox.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiTextEditKeyboardPopup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/guis/GuiTextEditPopup.cpp

    # Renderer
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/Renderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/RendererOpenGL.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/renderers/ShaderOpenGL.cpp

    # Resources
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/Font.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/ResourceManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureData.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/TextureDataManager.cpp

    # Daemon session credentials
    ${CMAKE_CURRENT_SOURCE_DIR}/src/profiles/DaemonRpcSession.cpp

    # Utils
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/CImgUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/FileSystemUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/LocalizationUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/MathUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/StringUtil.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/TimeUtil.cpp
)

if(ANDROID)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/InputOverlay.h)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtilAndroid.h)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/InputOverlay.cpp)
    set(CORE_SOURCES ${CORE_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtilAndroid.cpp)
endif()

if(APPLE AND NOT IOS)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/BluetoothStatusApple.m)
endif()

if(IOS)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/InputOverlay.h)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtilIOS.h)
    set(CORE_HEADERS ${CORE_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/src/InputOverlay.cpp)
    set(CORE_SOURCES ${CORE_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/PlatformUtilIOS.cpp)
endif()

#---------------------------------------------------------------------------------------------------
# Bluetooth and Wi-Fi network management.
#
# The interfaces are platform independent and are always compiled. The thin-client Bluetooth backend
# needs only the session socket; the wpa_supplicant Wi-Fi backend is compiled when libsystemd was
# found.

if(BLUETOOTH_MANAGER)
    set(CORE_SOURCES ${CORE_SOURCES}
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/bluetooth/BluetoothManagerNitropied.cpp)
endif()

if(WIFI_MANAGER)
    set(CORE_SOURCES ${CORE_SOURCES}
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiMessageParser.cpp
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiManagerNitropied.cpp
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiManagerWpaSupplicant.cpp
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiSecretBuffer.cpp)
    list(APPEND COMMON_INCLUDE_DIRS ${LIBSYSTEMD_INCLUDE_DIRS})
    list(APPEND COMMON_LIBRARIES ${LIBSYSTEMD_LINK_LIBRARIES})
endif()

#---------------------------------------------------------------------------------------------------
# Audio output device management.
#
# The interface is platform independent and is always compiled. The libpulse implementation is only
# compiled when the build option enabled it, which configure only allows when libpulse was found.

if(AUDIO_OUTPUT_MANAGER)
    set(CORE_SOURCES ${CORE_SOURCES}
                     ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioOutputManagerPulse.cpp)
    list(APPEND COMMON_INCLUDE_DIRS ${LIBPULSE_INCLUDE_DIRS})
    list(APPEND COMMON_LIBRARIES ${LIBPULSE_LINK_LIBRARIES})
endif()

#---------------------------------------------------------------------------------------------------
# Miscellaneous configuration.

include_directories(${COMMON_INCLUDE_DIRS})
add_library(es-core STATIC ${CORE_SOURCES} ${CORE_HEADERS})
target_link_libraries(es-core ${COMMON_LIBRARIES})

# Wi-Fi test environment hooks are target-specific: shipped binaries link the
# no-op stub while es-core-tests and es-de-ui-test link the environment hooks.
add_library(es-core-wifi-test-stub OBJECT
            ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiTestHooksStub.cpp)
set_target_properties(es-core-wifi-test-stub PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(es-core-wifi-test-stub PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(es-core-wifi-test-hooks OBJECT
            ${CMAKE_CURRENT_SOURCE_DIR}/src/wifi/WifiTestHooks.cpp)
set_target_properties(es-core-wifi-test-hooks PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(es-core-wifi-test-hooks PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(ANDROID)
    set_target_properties(es-core PROPERTIES ARCHIVE_OUTPUT_DIRECTORY
                          ${PROJECT_SOURCE_DIR}/../android_${ANDROID_ABI})
endif()

#---------------------------------------------------------------------------------------------------
# Tests.

if(BUILD_TESTS)
    add_executable(es-core-tests
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/TestHarness.h
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/TestMain.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/AudioOutputManagerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/BluetoothAudioPromptTrackerTests.cpp
                   # The prompt tracker is es-app code, but it only depends on the manager
                   # interfaces, so its timing decisions are covered from here.
                   ${CMAKE_CURRENT_SOURCE_DIR}/../es-app/src/BluetoothAudioPromptTracker.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/AudioRecoveryTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/AudioSinkListTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/BluetoothManagerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/BluetoothMockServer.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/FakeWpaSupplicantServer.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/FileSystemUtilTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/ImageIOTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiManagerTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiMessageParserTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiManagerNitropiedTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiStateTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/WifiMockServer.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/StringUtilTests.cpp
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/SystemStatusEthernetTests.cpp)
    target_include_directories(es-core-tests PRIVATE
                               ${CMAKE_CURRENT_SOURCE_DIR}/tests
                               ${CMAKE_CURRENT_SOURCE_DIR}/../es-app/src)
    # The Ethernet icon test reads the bundled SVG from the source tree, and the Bluetooth manager
    # tests read the canonical golden fixtures.
    target_compile_definitions(es-core-tests PRIVATE
                               ES_CORE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
                               ES_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    # Same link line as es-app, as linking es-core pulls in the static LunaSVG library.
    target_link_libraries(es-core-tests ${COMMON_LIBRARIES} ${CMAKE_DL_LIBS} es-core
                          es-core-wifi-test-hooks lunasvg::lunasvg)
    add_test(NAME es-core-tests COMMAND es-core-tests)
    # The Bluetooth manager test starts the backend worker, which must shut down again.
    set_tests_properties(es-core-tests PROPERTIES TIMEOUT 120)
endif()
