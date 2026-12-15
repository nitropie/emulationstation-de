//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditor.cpp
//

#include "profiles/LaunchPresetEditor.h"

#include "rapidjson/document.h"
#include "rapidjson/error/en.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>

namespace
{
    bool parseValue(const rapidjson::Value& input, Configurator::Value& value)
    {
        if (input.IsBool()) {
            value.kind = Configurator::ValueKind::Bool;
            value.boolean = input.GetBool();
            return true;
        }
        if (input.IsString()) {
            value.kind = Configurator::ValueKind::String;
            value.text = std::string {input.GetString(), input.GetStringLength()};
            return true;
        }
        if (input.IsInt64()) {
            value.kind = Configurator::ValueKind::Integer;
            value.integer = input.GetInt64();
            return true;
        }
        if (input.IsUint64() &&
            input.GetUint64() <=
                static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) {
            value.kind = Configurator::ValueKind::Integer;
            value.integer = static_cast<long long>(input.GetUint64());
            return true;
        }
        if (input.IsDouble()) {
            value.kind = Configurator::ValueKind::Number;
            value.number = input.GetDouble();
            return true;
        }
        return false;
    }

    template <typename Writer>
    void writeValue(Writer& writer, const Configurator::Value& value)
    {
        switch (value.kind) {
            case Configurator::ValueKind::Bool:
                writer.Bool(value.boolean);
                break;
            case Configurator::ValueKind::String:
                writer.String(value.text.c_str(),
                              static_cast<rapidjson::SizeType>(value.text.size()));
                break;
            case Configurator::ValueKind::Integer:
                writer.Int64(value.integer);
                break;
            case Configurator::ValueKind::Number:
                writer.Double(value.number);
                break;
        }
    }

} // namespace

namespace LaunchPresets
{
    namespace
    {
        bool readOptionSet(const std::string& text,
                           const std::string& expectedSystem,
                           std::map<std::string, EditorComponent>& components,
                           std::string& error)
        {
            rapidjson::Document document;
            const rapidjson::ParseResult parsed {
                document.Parse<rapidjson::kParseValidateEncodingFlag>(text.c_str(), text.size())};
            if (parsed.IsError()) {
                error = "invalid option set JSON at offset " +
                        std::to_string(parsed.Offset()) + ": " +
                        rapidjson::GetParseError_En(parsed.Code());
                return false;
            }
            if (!document.IsObject()) {
                error = "the option set is not an object";
                return false;
            }
            const auto schema {document.FindMember("schema")};
            const auto version {document.FindMember("version")};
            const auto system {document.FindMember("system")};
            const auto componentMember {document.FindMember("components")};
            if (schema == document.MemberEnd() || !schema->value.IsString() ||
                std::string {schema->value.GetString(), schema->value.GetStringLength()} !=
                    "nitropie.option-set") {
                error = "the option set has an invalid schema";
                return false;
            }
            if (version == document.MemberEnd() || !version->value.IsInt() ||
                version->value.GetInt() != 1) {
                error = "the option set has an invalid version";
                return false;
            }
            if (system == document.MemberEnd() || !system->value.IsString() ||
                std::string {system->value.GetString(), system->value.GetStringLength()} !=
                    expectedSystem) {
                error = "the option set names a different system";
                return false;
            }
            if (componentMember == document.MemberEnd() || !componentMember->value.IsObject() ||
                componentMember->value.MemberCount() == 0) {
                error = "the option set has no components";
                return false;
            }

            components.clear();
            for (rapidjson::Value::ConstMemberIterator component {
                     componentMember->value.MemberBegin()};
                 component != componentMember->value.MemberEnd(); ++component) {
                if (!component->value.IsObject()) {
                    error = "an option-set component is not an object";
                    return false;
                }
                const auto componentVersion {component->value.FindMember("version")};
                const auto values {component->value.FindMember("values")};
                if (componentVersion == component->value.MemberEnd() ||
                    !componentVersion->value.IsInt() || componentVersion->value.GetInt() < 1 ||
                    values == component->value.MemberEnd() || !values->value.IsObject()) {
                    error = "an option-set component has an invalid version or values";
                    return false;
                }
                EditorComponent data;
                data.version = componentVersion->value.GetInt();
                for (rapidjson::Value::ConstMemberIterator value {values->value.MemberBegin()};
                     value != values->value.MemberEnd(); ++value) {
                    Configurator::Value parsedValue;
                    if (!parseValue(value->value, parsedValue)) {
                        error = "an option-set value is not a supported scalar";
                        return false;
                    }
                    data.values[std::string {value->name.GetString(),
                                             value->name.GetStringLength()}] =
                        std::move(parsedValue);
                }
                components[std::string {component->name.GetString(),
                                        component->name.GetStringLength()}] = std::move(data);
            }
            return true;
        }
    } // namespace

    std::string generatePresetUuidV4()
    {
        std::random_device device;
        unsigned char bytes[16] {};
        for (unsigned char& byte : bytes)
            byte = static_cast<unsigned char>(device() & 0xffU);
        bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0fU) | 0x40U);
        bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3fU) | 0x80U);
        char text[37] {};
        std::snprintf(text, sizeof(text),
                      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
                      bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
                      bytes[14], bytes[15]);
        return text;
    }

    bool PresetEditor::load(const Configurator::OptionDescriptor& descriptor,
                            const std::string& system,
                            const std::string& sourcePresetUuid,
                            const std::string& sourcePresetName,
                            const std::string& launcherLabel,
                            const std::string& sourceOptionSetJson,
                            std::string& error)
    {
        error.clear();
        if (!descriptor.system.empty() && descriptor.system != system) {
            error = "the option descriptor names system \"" + descriptor.system +
                    "\", expected \"" + system + "\"";
            return false;
        }
        std::map<std::string, EditorComponent> components;
        if (!readOptionSet(sourceOptionSetJson, system, components, error))
            return false;

        // Keep descriptor components available even when the source omitted one (the option
        // defaults fill its values).
        for (const Configurator::DescriptorComponent& component : descriptor.components) {
            if (components.find(component.id) == components.end()) {
                EditorComponent data;
                data.version = component.version;
                components.emplace(component.id, std::move(data));
            }
        }

        std::vector<EditorOption> options;
        options.reserve(descriptor.options.size());
        for (const Configurator::DescriptorOption& descriptorOption : descriptor.options) {
            EditorComponent& component {components[descriptorOption.component]};
            EditorOption option;
            option.id = descriptorOption.id;
            option.component = descriptorOption.component;
            option.type = descriptorOption.type;
            option.label = descriptorOption.label;
            option.values = descriptorOption.values;
            option.visibleWhen = descriptorOption.visibleWhen;
            option.available = descriptorOption.availability.available;
            option.unavailableReason = descriptorOption.availability.reason;

            const auto stored {component.values.find(descriptorOption.id)};
            if (stored != component.values.end())
                option.value = stored->second;
            else {
                option.value = descriptorOption.defaultValue;
                component.values[descriptorOption.id] = option.value;
            }
            if (option.type == Configurator::OptionType::Bool &&
                option.value.kind != Configurator::ValueKind::Bool) {
                error = "option \"" + option.id + "\" has a non-boolean value";
                return false;
            }
            if (option.type == Configurator::OptionType::Enum &&
                option.value.kind != Configurator::ValueKind::String) {
                error = "option \"" + option.id + "\" has a non-string value";
                return false;
            }
            options.push_back(std::move(option));
        }

        mSystem = system;
        mSourcePresetUuid = sourcePresetUuid;
        mSourcePresetName = sourcePresetName;
        mLauncherLabel = launcherLabel;
        mSourceOptionSetJson = sourceOptionSetJson;
        mComponents = std::move(components);
        mOptions = std::move(options);
        refreshVisibility();
        return true;
    }

    const EditorOption* PresetEditor::findOption(const std::string& id) const
    {
        const auto found {std::find_if(mOptions.cbegin(), mOptions.cend(),
                                       [&id](const EditorOption& option) { return option.id == id; })};
        return found == mOptions.cend() ? nullptr : &*found;
    }

    void PresetEditor::refreshVisibility()
    {
        for (EditorOption& option : mOptions) {
            if (!option.visibleWhen.has_value()) {
                option.visible = true;
                continue;
            }
            const EditorOption* controlling {findOption(option.visibleWhen->option)};
            option.visible = controlling != nullptr &&
                             controlling->value == option.visibleWhen->value;
        }
    }

    bool PresetEditor::setValue(const std::string& optionId,
                                const Configurator::Value& value,
                                std::string& error)
    {
        error.clear();
        for (EditorOption& option : mOptions) {
            if (option.id != optionId)
                continue;
            if (!option.available) {
                error = "option \"" + optionId + "\" is unavailable" +
                        (option.unavailableReason.empty() ? "" :
                                                            ": " + option.unavailableReason);
                return false;
            }
            if (!option.visible) {
                error = "option \"" + optionId + "\" is not visible";
                return false;
            }
            if (option.type == Configurator::OptionType::Bool) {
                if (value.kind != Configurator::ValueKind::Bool) {
                    error = "option \"" + optionId + "\" needs a boolean value";
                    return false;
                }
            }
            else {
                if (value.kind != Configurator::ValueKind::String ||
                    std::find(option.values.cbegin(), option.values.cend(), value.text) ==
                        option.values.cend()) {
                    error = "option \"" + optionId + "\" does not allow that value";
                    return false;
                }
            }
            option.value = value;
            mComponents[option.component].values[option.id] = value;
            refreshVisibility();
            return true;
        }
        error = "unknown option \"" + optionId + "\"";
        return false;
    }

    bool PresetEditor::setBool(const std::string& optionId, const bool value, std::string& error)
    {
        Configurator::Value raw;
        raw.kind = Configurator::ValueKind::Bool;
        raw.boolean = value;
        return setValue(optionId, raw, error);
    }

    bool PresetEditor::setEnum(const std::string& optionId,
                               const std::string& value,
                               std::string& error)
    {
        Configurator::Value raw;
        raw.kind = Configurator::ValueKind::String;
        raw.text = value;
        return setValue(optionId, raw, error);
    }

    std::string PresetEditor::optionSetJson() const
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>,
                          rapidjson::CrtAllocator, rapidjson::kWriteValidateEncodingFlag>
            writer {buffer};
        writer.StartObject();
        writer.Key("schema");
        writer.String("nitropie.option-set");
        writer.Key("version");
        writer.Int(1);
        writer.Key("system");
        writer.String(mSystem.c_str(), static_cast<rapidjson::SizeType>(mSystem.size()));
        writer.Key("components");
        writer.StartObject();
        for (const auto& [name, component] : mComponents) {
            writer.Key(name.c_str(), static_cast<rapidjson::SizeType>(name.size()));
            writer.StartObject();
            writer.Key("version");
            writer.Int(component.version);
            writer.Key("values");
            writer.StartObject();
            for (const auto& [key, value] : component.values) {
                writer.Key(key.c_str(), static_cast<rapidjson::SizeType>(key.size()));
                writeValue(writer, value);
            }
            writer.EndObject();
            writer.EndObject();
        }
        writer.EndObject();
        writer.EndObject();
        return std::string {buffer.GetString(), buffer.GetSize()};
    }

    bool PresetEditor::saveAsPreset(ProfilePresets::Store& store,
                                    const std::string& name,
                                    std::string& newUuid,
                                    std::string& error) const
    {
        error.clear();
        if (name.empty()) {
            error = "a preset name is required";
            return false;
        }
        const std::string uuid {generatePresetUuidV4()};
        ProfilePresets::UserPreset preset {
            uuid, name, mSystem, mLauncherLabel, optionSetJson()};
        if (!store.createUserPreset(preset, error))
            return false;
        newUuid = uuid;
        return true;
    }
} // namespace LaunchPresets
