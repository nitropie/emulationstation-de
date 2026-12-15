//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceLaunchPresets.cpp
//

#include "profiles/DeviceLaunchPresets.h"

#include "profiles/ProfileJson.h"
#include "utils/FileSystemUtil.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <set>
#include <utility>

namespace
{
    bool readTextFile(const std::string& path, std::string& text, std::string& error)
    {
        std::ifstream input {path, std::ios::binary};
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

    bool onlyAllowedKeys(const rapidjson::Value& object,
                         const std::initializer_list<const char*>& allowed,
                         std::string& error,
                         const std::string& context)
    {
        for (rapidjson::Value::ConstMemberIterator member {object.MemberBegin()};
             member != object.MemberEnd(); ++member) {
            const std::string name {member->name.GetString(), member->name.GetStringLength()};
            if (std::find_if(allowed.begin(), allowed.end(), [&name](const char* key) {
                    return name == key;
                }) == allowed.end()) {
                error = context + " has an unexpected member \"" + name + "\"";
                return false;
            }
        }
        return true;
    }

    bool requireMember(const rapidjson::Value& object,
                       const char* key,
                       const rapidjson::Value*& value,
                       std::string& error,
                       const std::string& context)
    {
        const auto member {object.FindMember(key)};
        if (member == object.MemberEnd()) {
            error = context + " is missing \"" + key + "\"";
            return false;
        }
        value = &member->value;
        return true;
    }

    bool readStringMember(const rapidjson::Value& object,
                          const char* key,
                          std::string& value,
                          std::string& error,
                          const std::string& context)
    {
        const rapidjson::Value* field {nullptr};
        if (!requireMember(object, key, field, error, context))
            return false;
        if (!field->IsString()) {
            error = context + " has a non-string \"" + key + "\"";
            return false;
        }
        value = std::string {field->GetString(), field->GetStringLength()};
        if (value.empty()) {
            error = context + " has an empty \"" + key + "\"";
            return false;
        }
        return true;
    }

    bool readBoolMember(const rapidjson::Value& object,
                        const char* key,
                        bool& value,
                        std::string& error,
                        const std::string& context)
    {
        const rapidjson::Value* field {nullptr};
        if (!requireMember(object, key, field, error, context))
            return false;
        if (!field->IsBool()) {
            error = context + " has a non-boolean \"" + key + "\"";
            return false;
        }
        value = field->GetBool();
        return true;
    }

    bool validateOptionSet(const rapidjson::Value& optionSet,
                           const std::string& system,
                           std::string& error)
    {
        if (!optionSet.IsObject()) {
            error = "a device preset optionSet is not an object";
            return false;
        }
        if (!onlyAllowedKeys(optionSet, {"schema", "version", "system", "components"}, error,
                             "device optionSet"))
            return false;
        std::string schema;
        std::string optionSystem;
        if (!readStringMember(optionSet, "schema", schema, error, "device optionSet") ||
            schema != "nitropie.option-set" ||
            !readStringMember(optionSet, "system", optionSystem, error, "device optionSet") ||
            optionSystem != system) {
            error = "a device preset optionSet has an invalid schema or system";
            return false;
        }
        const rapidjson::Value* versionField {nullptr};
        if (!requireMember(optionSet, "version", versionField, error, "device optionSet") ||
            !versionField->IsInt() || versionField->GetInt() != 1) {
            error = "a device preset optionSet has an invalid version";
            return false;
        }
        const rapidjson::Value* components {nullptr};
        if (!requireMember(optionSet, "components", components, error, "device optionSet") ||
            !components->IsObject() || components->MemberCount() == 0) {
            error = "a device preset optionSet has no components";
            return false;
        }
        for (rapidjson::Value::ConstMemberIterator component {components->MemberBegin()};
             component != components->MemberEnd(); ++component) {
            if (!component->value.IsObject() ||
                !onlyAllowedKeys(component->value, {"version", "values"}, error,
                                 "device optionSet component"))
                return false;
            const rapidjson::Value* versionValue {nullptr};
            if (!requireMember(component->value, "version", versionValue, error,
                               "device optionSet component") ||
                !versionValue->IsInt() || versionValue->GetInt() < 1) {
                error = "a device optionSet component has an invalid version";
                return false;
            }
            const rapidjson::Value* values {nullptr};
            if (!requireMember(component->value, "values", values, error,
                               "device optionSet component") ||
                !values->IsObject()) {
                error = "a device optionSet component has invalid values";
                return false;
            }
            for (rapidjson::Value::ConstMemberIterator value {values->MemberBegin()};
                 value != values->MemberEnd(); ++value) {
                if (!(value->value.IsBool() || value->value.IsString() ||
                      value->value.IsInt() || value->value.IsUint() ||
                      value->value.IsInt64() || value->value.IsUint64() ||
                      value->value.IsDouble() || value->value.IsNull())) {
                    error = "a device optionSet value is not a scalar";
                    return false;
                }
            }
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
        if (!onlyAllowedKeys(value,
                             {"uuid", "name", "label", "aliases", "systemDefault", "optionSet"},
                             error, "device preset"))
            return false;
        if (!readStringMember(value, "uuid", preset.uuid, error, "device preset") ||
            !readStringMember(value, "name", preset.name, error, "device preset") ||
            !readStringMember(value, "label", preset.label, error, "device preset") ||
            !readBoolMember(value, "systemDefault", preset.systemDefault, error,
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
        if (!requireMember(value, "optionSet", optionSet, error, "device preset") ||
            !validateOptionSet(*optionSet, system, error))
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
        if (!onlyAllowedKeys(document, {"schema", "version", "systems"}, error,
                             "launch presets document"))
            return false;

        std::string schema;
        if (!readStringMember(document, "schema", schema, error, "launch presets document") ||
            schema != "nitropie.launch-presets") {
            error = "the launch presets document has an invalid schema";
            return false;
        }
        const rapidjson::Value* version {nullptr};
        if (!requireMember(document, "version", version, error, "launch presets document") ||
            !version->IsInt() || version->GetInt() != 1) {
            error = "the launch presets document has an invalid version";
            return false;
        }
        const rapidjson::Value* systems {nullptr};
        if (!requireMember(document, "systems", systems, error, "launch presets document") ||
            !systems->IsObject()) {
            error = "the launch presets document has no systems object";
            return false;
        }

        std::map<std::string, DeviceSystem> parsedSystems;
        for (rapidjson::Value::ConstMemberIterator system {systems->MemberBegin()};
             system != systems->MemberEnd(); ++system) {
            const std::string systemName {system->name.GetString(),
                                          system->name.GetStringLength()};
            if (systemName.empty() || !system->value.IsObject() ||
                !onlyAllowedKeys(system->value, {"presets"}, error,
                                 "device system \"" + systemName + "\""))
                return false;
            const rapidjson::Value* presets {nullptr};
            if (!requireMember(system->value, "presets", presets, error,
                               "device system \"" + systemName + "\"") ||
                !presets->IsArray() || presets->Empty()) {
                error = "device system \"" + systemName + "\" has no presets";
                return false;
            }
            DeviceSystem parsedSystem;
            parsedSystem.name = systemName;
            std::set<std::string> uuids;
            std::set<std::string> names;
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
            if (!system->value.IsObject()) {
                error = "launch_defaults.json system \"" + systemName + "\" is not an object";
                return false;
            }
            std::map<std::string, std::string> games;
            for (rapidjson::Value::ConstMemberIterator game {system->value.MemberBegin()};
                 game != system->value.MemberEnd(); ++game) {
                if (!game->value.IsString() || game->value.GetStringLength() == 0) {
                    error = "launch_defaults.json label for \"" + systemName + "\" is invalid";
                    return false;
                }
                games[std::string {game->name.GetString(), game->name.GetStringLength()}] =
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
