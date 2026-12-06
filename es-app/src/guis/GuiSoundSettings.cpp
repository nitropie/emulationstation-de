//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSoundSettings.cpp
//

#include "guis/GuiSoundSettings.h"

#include "AudioManager.h"
#include "VolumeControl.h"
#include "audio/AudioOutputManager.h"
#include "Settings.h"
#include "UIModeController.h"
#include "components/OptionListComponent.h"
#include "components/SliderComponent.h"
#include "components/SwitchComponent.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>

namespace
{
    // The audio output picker of the sound settings. Selecting an output changes the sound server's
    // default right away, and the entries are rebuilt when the manager publishes a new snapshot, so
    // a Bluetooth sink that appears while the screen is open shows up in the list.
    class AudioOutputComponent : public OptionListComponent<std::string>
    {
    public:
        AudioOutputComponent()
            : OptionListComponent<std::string>(_("AUDIO OUTPUT"), false)
        {
            // The list is filled before the callback is set, so that adding the entries does not
            // look like a selection.
            rebuild();

            setCallback([this](const std::string& outputId) {
                if (mRebuilding)
                    return;

                AudioOutputManager::getInstance().setDefault(outputId);
                // The live stream is pinned to the sink it was opened on, so the device is
                // reopened once the sound server confirms the new default.
                AudioManager::getInstance().requestAudioReopenForOutput(outputId);
            });
        }

        void update(int deltaTime) override
        {
            OptionListComponent<std::string>::update(deltaTime);

            if (AudioOutputManager::getInstance().getSequence() != mSequence)
                rebuild();
        }

    private:
        void rebuild()
        {
            AudioOutputManager& manager {AudioOutputManager::getInstance()};
            const std::shared_ptr<const AudioSnapshot> snapshot {manager.getSnapshot()};

            // The snapshot's own sequence, so that the entries on the screen cannot be older than
            // the sequence recorded for them.
            mSequence = snapshot != nullptr ? snapshot->sequence : manager.getSequence();

            if (snapshot == nullptr)
                return;

            // Filling the entries fires the selection callback, which must not reach the manager.
            mRebuilding = true;
            clearEntries();

            if (snapshot->outputs.empty()) {
                // The row is already on the screen, so it has to say something even when the sound
                // server is gone.
                add(_("NO AUDIO OUTPUTS"), std::string {}, true);
                mRebuilding = false;
                return;
            }

            bool foundDefault {false};
            for (const AudioOutput& output : snapshot->outputs) {
                const bool isDefault {!snapshot->defaultId.empty() &&
                                      output.id == snapshot->defaultId};
                foundDefault = foundDefault || isDefault;

                const std::string label {output.description.empty() ? output.id :
                                                                     output.description};
                add(label, output.id, isDefault);
            }

            // When the default output is not part of the list any more nothing would be selected,
            // and the row would keep showing the old text.
            if (!foundDefault)
                selectEntry(0);

            mRebuilding = false;
        }

        std::uint64_t mSequence {0};
        bool mRebuilding {false};
    };
} // namespace

GuiSoundSettings::GuiSoundSettings()
    : GuiSettings(_("SOUND SETTINGS"))
{
    auto s = new GuiSettings(_("SOUND SETTINGS"));

#if defined(__ANDROID__)
    // Audio driver.
    auto audioDriver = std::make_shared<OptionListComponent<std::string>>(_("AUDIO DRIVER"), false);
    std::string selectedDriver {Settings::getInstance()->getString("AudioDriver")};
    audioDriver->add("OPENSL ES", "openslES", selectedDriver == "openslES");
    audioDriver->add("AAUDIO", "AAudio", selectedDriver == "AAudio");
    // If there are no objects returned, then there must be a manually modified entry in the
    // configuration file. Simply set the audio driver to "openslES" in this case.
    if (audioDriver->getSelectedObjects().size() == 0)
        audioDriver->selectEntry(0);
    s->addWithLabel(_("AUDIO DRIVER (REQUIRES RESTART)"), audioDriver);
    s->lockPolicyRow("AudioDriver", audioDriver.get());
    s->addSaveFunc([audioDriver, s] {
        if (audioDriver->getSelected() != Settings::getInstance()->getString("AudioDriver")) {
            Settings::getInstance()->setString("AudioDriver", audioDriver->getSelected());
            s->setNeedsSaving();
        }
    });
#endif

    // Audio output. Choosing one changes the sound server's default, which the navigation sounds
    // and the games follow, so there is nothing to save when the screen closes.
    if (UIModeController::getInstance()->isUIModeFull() &&
        !UIModeController::getInstance()->isUIModeKid() &&
        AudioOutputManager::getInstance().isAvailable()) {
        s->addWithLabel(_("AUDIO OUTPUT"), std::make_shared<AudioOutputComponent>());
    }

    // What happens when a Bluetooth audio device connects. The change applies immediately, so
    // there is nothing to save when the screen closes.
    if (UIModeController::getInstance()->isUIModeFull() &&
        !UIModeController::getInstance()->isUIModeKid()) {
        auto bluetoothAudioMode {std::make_shared<OptionListComponent<std::string>>(
            _("BLUETOOTH AUDIO"), false)};
        const std::string currentMode {Settings::getInstance()->getString("BluetoothAudioMode")};
        bluetoothAudioMode->add(_("ASK"), "ask", currentMode == "ask");
        bluetoothAudioMode->add(_("AUTO"), "auto", currentMode == "auto");
        bluetoothAudioMode->add(_("OFF"), "off", currentMode == "off");

        // A manually edited setting that matches none of the entries leaves nothing selected.
        if (bluetoothAudioMode->getSelectedObjects().size() == 0)
            bluetoothAudioMode->selectEntry(0);

        bluetoothAudioMode->setCallback([](const std::string& value) {
            Settings::getInstance()->setString("BluetoothAudioMode", value);
            Settings::getInstance()->saveFile();
        });

        s->addWithLabel(_("BLUETOOTH AUDIO"), bluetoothAudioMode);
    }

// TODO: Implement system volume support for macOS and Android.
#if !defined(__APPLE__) && !defined(__ANDROID__) && !defined(__FreeBSD__) && !defined(__HAIKU__)
    // System volume.
    // The reason to create the VolumeControl object every time instead of making it a singleton
    // is that this is the easiest way to detect new default audio devices or changes to the
    // audio volume done by the operating system. And we don't really need this object laying
    // around anyway as it's only used here.
    VolumeControl volumeControl;
    int currentVolume {volumeControl.getVolume()};

    auto systemVolume = std::make_shared<SliderComponent>(0.0f, 100.0f, 1.0f, "%");
    systemVolume->setValue(static_cast<float>(currentVolume));
    s->addWithLabel(_("SYSTEM VOLUME"), systemVolume);
    s->lockPolicyRow("SoundVolumeNavigation", systemVolume.get());
    s->addSaveFunc([systemVolume, currentVolume] {
        // No need to create the VolumeControl object unless the volume has actually been changed.
        if (static_cast<int>(systemVolume->getValue()) != currentVolume) {
            VolumeControl volumeControl;
            volumeControl.setVolume(static_cast<int>(std::round(systemVolume->getValue())));
        }
    });
#endif

    // Volume for navigation sounds.
    auto soundVolumeNavigation = std::make_shared<SliderComponent>(0.0f, 100.0f, 1.0f, "%");
    soundVolumeNavigation->setValue(
        static_cast<float>(Settings::getInstance()->getInt("SoundVolumeNavigation")));
    s->addWithLabel(_("NAVIGATION SOUNDS VOLUME"), soundVolumeNavigation);
    s->lockPolicyRow("SoundVolumeNavigation", soundVolumeNavigation.get());
    s->addSaveFunc([soundVolumeNavigation, s] {
        if (soundVolumeNavigation->getValue() !=
            static_cast<float>(Settings::getInstance()->getInt("SoundVolumeNavigation"))) {
            Settings::getInstance()->setInt("SoundVolumeNavigation",
                                            static_cast<int>(soundVolumeNavigation->getValue()));
            s->setNeedsSaving();
        }
    });

    // Volume for videos.
    auto soundVolumeVideos = std::make_shared<SliderComponent>(0.0f, 100.0f, 1.0f, "%");
    soundVolumeVideos->setValue(
        static_cast<float>(Settings::getInstance()->getInt("SoundVolumeVideos")));
    s->addWithLabel(_("VIDEO PLAYER VOLUME"), soundVolumeVideos);
    s->lockPolicyRow("SoundVolumeVideos", soundVolumeVideos.get());
    s->addSaveFunc([soundVolumeVideos, s] {
        if (soundVolumeVideos->getValue() !=
            static_cast<float>(Settings::getInstance()->getInt("SoundVolumeVideos"))) {
            Settings::getInstance()->setInt("SoundVolumeVideos",
                                            static_cast<int>(soundVolumeVideos->getValue()));
            s->setNeedsSaving();
        }
    });

    if (UIModeController::getInstance()->isUIModeFull()) {
        // Play audio for gamelist videos.
        auto viewsVideoAudio = std::make_shared<SwitchComponent>();
        viewsVideoAudio->setState(Settings::getInstance()->getBool("ViewsVideoAudio"));
        s->addWithLabel(_("PLAY AUDIO FOR GAMELIST AND SYSTEM VIEW VIDEOS"), viewsVideoAudio);
    s->lockPolicyRow("ViewsVideoAudio", viewsVideoAudio.get());
        s->addSaveFunc([viewsVideoAudio, s] {
            if (viewsVideoAudio->getState() !=
                Settings::getInstance()->getBool("ViewsVideoAudio")) {
                Settings::getInstance()->setBool("ViewsVideoAudio", viewsVideoAudio->getState());
                s->setNeedsSaving();
            }
        });

        // Play audio for media viewer videos.
        auto mediaViewerVideoAudio = std::make_shared<SwitchComponent>();
        mediaViewerVideoAudio->setState(Settings::getInstance()->getBool("MediaViewerVideoAudio"));
        s->addWithLabel(_("PLAY AUDIO FOR MEDIA VIEWER VIDEOS"), mediaViewerVideoAudio);
    s->lockPolicyRow("MediaViewerVideoAudio", mediaViewerVideoAudio.get());
        s->addSaveFunc([mediaViewerVideoAudio, s] {
            if (mediaViewerVideoAudio->getState() !=
                Settings::getInstance()->getBool("MediaViewerVideoAudio")) {
                Settings::getInstance()->setBool("MediaViewerVideoAudio",
                                                 mediaViewerVideoAudio->getState());
                s->setNeedsSaving();
            }
        });

        // Play audio for screensaver videos.
        auto screensaverVideoAudio = std::make_shared<SwitchComponent>();
        screensaverVideoAudio->setState(Settings::getInstance()->getBool("ScreensaverVideoAudio"));
        s->addWithLabel(_("PLAY AUDIO FOR SCREENSAVER VIDEOS"), screensaverVideoAudio);
    s->lockPolicyRow("ScreensaverVideoAudio", screensaverVideoAudio.get());
        s->addSaveFunc([screensaverVideoAudio, s] {
            if (screensaverVideoAudio->getState() !=
                Settings::getInstance()->getBool("ScreensaverVideoAudio")) {
                Settings::getInstance()->setBool("ScreensaverVideoAudio",
                                                 screensaverVideoAudio->getState());
                s->setNeedsSaving();
            }
        });

        // Navigation sounds.
        auto navigationSounds = std::make_shared<SwitchComponent>();
        navigationSounds->setState(Settings::getInstance()->getBool("NavigationSounds"));
        s->addWithLabel(_("ENABLE NAVIGATION SOUNDS"), navigationSounds);
    s->lockPolicyRow("NavigationSounds", navigationSounds.get());
        s->addSaveFunc([navigationSounds, s] {
            if (navigationSounds->getState() !=
                Settings::getInstance()->getBool("NavigationSounds")) {
                Settings::getInstance()->setBool("NavigationSounds", navigationSounds->getState());
                s->setNeedsSaving();
            }
        });
    }

    s->setSize(mSize);
}
