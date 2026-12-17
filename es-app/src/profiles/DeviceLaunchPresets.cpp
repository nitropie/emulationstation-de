//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceLaunchPresets.cpp
//
//

#include "profiles/DeviceLaunchPresets.h"

#include "profiles/ProfileJson.h"
#include "utils/FileSystemUtil.h"
#include "utils/StringUtil.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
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

    bool parsePreset(const rapidjson::Value& value,
                     const std::string& system,
                     LaunchPresets::DevicePreset& preset,
                     std::string& error)
    {
        if (!value.IsObject()) {
            error = "a device preset is not an object";
            return false;
        }
        if (!ProfileJson::onlyAllowedKeys(
                value, {"uuid", "name", "label", "aliases", "systemDefault", "optionSet"}, error,
                "device preset"))
            return false;
        if (!ProfileJson::readStringMember(value, "uuid", preset.uuid, error, "device preset") ||
            !ProfileJson::readStringMember(value, "name", preset.name, error, "device preset") ||
            !ProfileJson::readStringMember(value, "label", preset.label, error, "device preset") ||
            !ProfileJson::readBoolMember(value, "systemDefault", preset.systemDefault, error,
                                         "device preset"))
            return false;

        const auto aliases {value.FindMember("aliases")};
        if (aliases != value.MemberEnd()) {
            if (!aliases->value.IsArray()) {
                error = "a device preset has a non-array aliases field";
                return false;
            }
            for (const rapidjson::Value& alias : aliases->value.GetArray()) {
                if (!alias.IsString() || alias.GetStringLength() == 0) {
                    error = "a device preset has an invalid alias";
                    return false;
                }
                preset.aliases.emplace_back(alias.GetString(), alias.GetStringLength());
            }
        }

        const rapidjson::Value* optionSet {nullptr};
        if (!ProfileJson::requireMember(value, "optionSet", optionSet, error, "device preset"))
            return false;
        if (!ProfileJson::validateOptionSet(*optionSet, system, error, "device optionSet"))
            return false;
        preset.optionSetJson = ProfileJson::fragment(*optionSet);
        return true;
    }
} // namespace

namespace LaunchPresets
{
    std::string DevicePresetReader::defaultPresetsPath()
    {
        return Utils::FileSystem::getAppDataDirectory() + "/custom_systems/launch_presets.json";
    }

    std::string DevicePresetReader::defaultLaunchDefaultsPath()
    {
        return Utils::FileSystem::getAppDataDirectory() + "/custom_systems/launch_defaults.json";
    }

    void DevicePresetReader::clear()
    {
        mSystems.clear();
        mLaunchDefaults.clear();
    }

    bool DevicePresetReader::loadFile(const std::string& path, std::string& error)
    {
        std::string text;
        if (!readTextFile(path, text, error))
            return false;
        return loadFromJson(text, error);
    }

    bool DevicePresetReader::loadFromJson(const std::string& json, std::string& error)
    {
        rapidjson::Document document;
        if (!ProfileJson::parseObject(json, document, error))
            return false;
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate)) {
            error = "duplicate JSON key \"" + duplicate + "\"";
            return false;
        }
        if (!ProfileJson::onlyAllowedKeys(document, {"schema", "version", "systems"}, error,
                                          "launch presets document"))
            return false;

        std::string schema;
        if (!ProfileJson::readStringMember(document, "schema", schema, error,
                                           "launch presets document"))
            return false;
        if (schema != "nitropie.launch-presets") {
            error = "the launch presets document has an invalid schema";
            return false;
        }
        const rapidjson::Value* version {nullptr};
        if (!ProfileJson::requireMember(document, "version", version, error,
                                        "launch presets document"))
            return false;
        if (!version->IsInt() || version->GetInt() != 1) {
            error = "the launch presets document has an invalid version";
            return false;
        }
        const rapidjson::Value* systems {nullptr};
        if (!ProfileJson::requireMember(document, "systems", systems, error,
                                        "launch presets document"))
            return false;
        if (!systems->IsObject()) {
            error = "the launch presets document has no systems object";
            return false;
        }

        std::map<std::string, DeviceSystem> parsedSystems;
        for (rapidjson::Value::ConstMemberIterator system {systems->MemberBegin()};
             system != systems->MemberEnd(); ++system) {
            const std::string systemName {system->name.GetString(),
                                          system->name.GetStringLength()};
            if (systemName.empty()) {
                error = "the launch presets document has an empty system name";
                return false;
            }
            if (!system->value.IsObject()) {
                error = "device system \"" + systemName + "\" is not an object";
                return false;
            }
            if (!ProfileJson::onlyAllowedKeys(system->value, {"presets"}, error,
                                              "device system \"" + systemName + "\""))
                return false;
            const rapidjson::Value* presets {nullptr};
            if (!ProfileJson::requireMember(system->value, "presets", presets, error,
                                            "device system \"" + systemName + "\""))
                return false;
            if (!presets->IsArray() || presets->Empty()) {
                error = "device system \"" + systemName + "\" has no presets";
                return false;
            }
            DeviceSystem parsedSystem;
            parsedSystem.name = systemName;
            std::set<std::string> uuids;
            std::set<std::string> names;
            std::set<std::string> aliases;
            bool foundSystemDefault {false};
            for (const rapidjson::Value& value : presets->GetArray()) {
                DevicePreset preset;
                if (!parsePreset(value, systemName, preset, error))
                    return false;
                if (!uuids.insert(preset.uuid).second) {
                    error = "device system \"" + systemName + "\" has duplicate preset uuid \"" +
                            preset.uuid + "\"";
                    return false;
                }
                if (!names.insert(preset.name).second) {
                    error = "device system \"" + systemName + "\" has duplicate preset name \"" +
                            preset.name + "\"";
                    return false;
                }
                for (const std::string& alias : preset.aliases) {
                    if (!aliases.insert(alias).second) {
                        error = "device system \"" + systemName +
                                "\" has duplicate preset alias \"" + alias + "\"";
                        return false;
                    }
                }
                if (preset.systemDefault) {
                    if (foundSystemDefault) {
                        error = "device system \"" + systemName +
                                "\" has multiple systemDefault presets";
                        return false;
                    }
                    foundSystemDefault = true;
                }
                parsedSystem.presets.push_back(std::move(preset));
            }
            parsedSystems.emplace(systemName, std::move(parsedSystem));
        }

        mSystems = std::move(parsedSystems);
        return true;
    }

    bool DevicePresetReader::loadLaunchDefaultsFile(const std::string& path, std::string& error)
    {
        std::string text;
        if (!readTextFile(path, text, error))
            return false;
        return loadLaunchDefaultsFromJson(text, error);
    }

    bool DevicePresetReader::loadLaunchDefaultsFromJson(const std::string& json,
                                                        std::string& error)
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
            const std::string systemName {system->name.GetString(),
                                          system->name.GetStringLength()};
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

    const DeviceSystem* DevicePresetReader::findSystem(const std::string& system) const
    {
        const auto found {mSystems.find(system)};
        return found == mSystems.end() ? nullptr : &found->second;
    }

    const DevicePreset* DevicePresetReader::findPreset(const std::string& system,
                                                       const std::string& uuid) const
    {
        const DeviceSystem* entry {findSystem(system)};
        if (entry == nullptr)
            return nullptr;
        const auto found {std::find_if(entry->presets.begin(), entry->presets.end(),
                                       [&uuid](const DevicePreset& preset) {
                                           return preset.uuid == uuid;
                                       })};
        return found == entry->presets.end() ? nullptr : &*found;
    }

    const DevicePreset* DevicePresetReader::findSystemDefault(const std::string& system) const
    {
        const DeviceSystem* entry {findSystem(system)};
        if (entry == nullptr)
            return nullptr;
        const auto found {std::find_if(entry->presets.begin(), entry->presets.end(),
                                       [](const DevicePreset& preset) {
                                           return preset.systemDefault;
                                       })};
        return found == entry->presets.end() ? nullptr : &*found;
    }

    const DevicePreset* DevicePresetReader::findAlias(const std::string& system,
                                                      const std::string& value) const
    {
        const DeviceSystem* entry {findSystem(system)};
        if (entry == nullptr)
            return nullptr;
        for (const DevicePreset& preset : entry->presets) {
            if (std::find(preset.aliases.begin(), preset.aliases.end(), value) !=
                preset.aliases.end())
                return &preset;
        }
        return nullptr;
    }

    const DevicePreset* DevicePresetReader::resolveAltEmulatorValue(const std::string& system,
                                                                    const std::string& value) const
    {
        return findAlias(system, value);
    }

    const DevicePreset* DevicePresetReader::resolveLaunchDefaultLabel(
        const std::string& system,
        const std::string& label) const
    {
        if (const DevicePreset* alias {findAlias(system, label)})
            return alias;
        const DeviceSystem* entry {findSystem(system)};
        if (entry == nullptr)
            return nullptr;
        for (const DevicePreset& preset : entry->presets) {
            if (preset.name == label)
                return &preset;
        }
        if (const DevicePreset* defaultPreset {findSystemDefault(system)};
            defaultPreset != nullptr && defaultPreset->label == label)
            return defaultPreset;
        for (const DevicePreset& preset : entry->presets) {
            if (preset.label == label)
                return &preset;
        }
        return nullptr;
    }

    const std::string* DevicePresetReader::launchDefaultLabel(const std::string& system,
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

    const DevicePreset* DevicePresetReader::resolveLaunchDefault(const std::string& system,
                                                                 const std::string& gameKey) const
    {
        const std::string* label {launchDefaultLabel(system, gameKey)};
        if (label == nullptr)
            return nullptr;
        return resolveLaunchDefaultLabel(system, *label);
    }
} // namespace LaunchPresets
