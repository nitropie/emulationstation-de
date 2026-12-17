//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DevicePresets.cpp
//
//  Device preset lookup tables built from the protocol v2 presets document, and the legacy
//  launch_defaults.json label overrides.
//

#include "profiles/DevicePresets.h"

#include "profiles/ProfileJson.h"
#include "utils/FileSystemUtil.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

namespace
{
    bool readTextFile(const std::string& path, std::string& text, std::string& error)
    {
#if defined(_WIN64)
        std::ifstream input {Utils::String::stringToWideString(path).c_str(), std::ios::binary};
#else
        std::ifstream input {path, std::ios::binary};
#endif
        if (!input.is_open()) {
            error = "cannot read \"" + path + "\"";
            return false;
        }
        text.assign(std::istreambuf_iterator<char> {input}, std::istreambuf_iterator<char> {});
        if (!input.good() && !input.eof()) {
            error = "cannot read \"" + path + "\"";
            return false;
        }
        return true;
    }
} // namespace

namespace LaunchPresets
{
    bool DevicePresets::loadSystem(const Configurator::Client& client,
                                   const std::string& launcherPrefix,
                                   const std::string& system,
                                   std::string& error)
    {
        error.clear();
        Configurator::PresetsDocument document;
        Configurator::Error clientError;
        if (!client.presets(launcherPrefix, system, document, clientError)) {
            error = clientError.describe();
            return false;
        }
        mSystems[system] = std::move(document);
        return true;
    }

    bool DevicePresets::setDocument(Configurator::PresetsDocument document, std::string& error)
    {
        error.clear();
        if (document.system.empty()) {
            error = "the presets document has an empty system";
            return false;
        }
        if (document.presets.empty()) {
            error = "the presets document has no presets";
            return false;
        }
        const std::string system {document.system};
        mSystems[system] = std::move(document);
        return true;
    }

    std::string DevicePresets::defaultLaunchDefaultsPath()
    {
        return Utils::FileSystem::getAppDataDirectory() + "/custom_systems/launch_defaults.json";
    }

    void DevicePresets::clear()
    {
        mSystems.clear();
        mLaunchDefaults.clear();
    }

    bool DevicePresets::loadLaunchDefaultsFile(const std::string& path, std::string& error)
    {
        std::string text;
        if (!readTextFile(path, text, error))
            return false;
        return loadLaunchDefaultsFromJson(text, error);
    }

    bool DevicePresets::loadLaunchDefaultsFromJson(const std::string& json, std::string& error)
    {
        rapidjson::Document document;
        if (!ProfileJson::parseObject(json, document, error))
            return false;
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate)) {
            error = "duplicate JSON key \"" + duplicate + "\"";
            return false;
        }

        std::map<std::string, std::map<std::string, std::string>> parsed;
        for (rapidjson::Value::ConstMemberIterator system {document.MemberBegin()};
             system != document.MemberEnd(); ++system) {
            const std::string systemName {system->name.GetString(), system->name.GetStringLength()};
            if (systemName.empty()) {
                error = "launch_defaults.json has an empty system name";
                return false;
            }
            if (!system->value.IsObject()) {
                error = "launch_defaults.json system \"" + systemName + "\" is not an object";
                return false;
            }
            std::map<std::string, std::string> games;
            for (rapidjson::Value::ConstMemberIterator game {system->value.MemberBegin()};
                 game != system->value.MemberEnd(); ++game) {
                const std::string gameKey {game->name.GetString(), game->name.GetStringLength()};
                if (gameKey.empty()) {
                    error = "launch_defaults.json has an empty game key for system \"" +
                            systemName + "\"";
                    return false;
                }
                if (!game->value.IsString() || game->value.GetStringLength() == 0) {
                    error = "launch_defaults.json label for \"" + systemName + "\" is invalid";
                    return false;
                }
                games[gameKey] =
                    std::string {game->value.GetString(), game->value.GetStringLength()};
            }
            parsed[systemName] = std::move(games);
        }
        mLaunchDefaults = std::move(parsed);
        return true;
    }

    const Configurator::PresetsDocument* DevicePresets::findSystem(const std::string& system) const
    {
        const auto found {mSystems.find(system)};
        return found == mSystems.end() ? nullptr : &found->second;
    }

    const Configurator::Preset* DevicePresets::findPreset(const std::string& system,
                                                          const std::string& uuid) const
    {
        const Configurator::PresetsDocument* document {findSystem(system)};
        return document == nullptr ? nullptr : document->findPreset(uuid);
    }

    const Configurator::Preset* DevicePresets::findSystemDefault(const std::string& system) const
    {
        const Configurator::PresetsDocument* document {findSystem(system)};
        if (document == nullptr || document->systemDefault.empty())
            return nullptr;
        return document->findPreset(document->systemDefault);
    }

    const Configurator::Preset* DevicePresets::findAlias(const std::string& system,
                                                         const std::string& value) const
    {
        const Configurator::PresetsDocument* document {findSystem(system)};
        if (document == nullptr)
            return nullptr;
        for (const Configurator::Preset& preset : document->presets) {
            if (std::find(preset.aliases.cbegin(), preset.aliases.cend(), value) !=
                preset.aliases.cend())
                return &preset;
        }
        return nullptr;
    }

    const Configurator::Preset* DevicePresets::resolveAltEmulatorValue(
        const std::string& system, const std::string& value) const
    {
        return findAlias(system, value);
    }

    const Configurator::Preset* DevicePresets::resolveLaunchDefaultLabel(
        const std::string& system, const std::string& label) const
    {
        if (const Configurator::Preset* alias {findAlias(system, label)})
            return alias;
        const Configurator::PresetsDocument* document {findSystem(system)};
        if (document == nullptr)
            return nullptr;
        for (const Configurator::Preset& preset : document->presets) {
            if (preset.name == label)
                return &preset;
        }
        return nullptr;
    }

    const std::string* DevicePresets::launchDefaultLabel(const std::string& system,
                                                         const std::string& gameKey) const
    {
        const auto systemFound {mLaunchDefaults.find(system)};
        if (systemFound == mLaunchDefaults.end())
            return nullptr;
        const auto gameFound {systemFound->second.find(gameKey)};
        if (gameFound == systemFound->second.end())
            return nullptr;
        return &gameFound->second;
    }

    const Configurator::Preset* DevicePresets::resolveLaunchDefault(
        const std::string& system, const std::string& gameKey) const
    {
        const std::string* label {launchDefaultLabel(system, gameKey)};
        if (label == nullptr)
            return nullptr;
        return resolveLaunchDefaultLabel(system, *label);
    }
} // namespace LaunchPresets
