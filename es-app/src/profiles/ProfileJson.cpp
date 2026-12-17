//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileJson.cpp
//
//  Shared JSON helpers for the profile files.
//

#include "profiles/ProfileJson.h"

#include "profiles/ConfiguratorClient.h"

#include "rapidjson/error/en.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>

namespace
{
    bool findDuplicateKeys(const rapidjson::Value& value, std::string& duplicate)
    {
        if (value.IsObject()) {
            std::set<std::string> keys;
            for (rapidjson::Value::ConstMemberIterator member {value.MemberBegin()};
                 member != value.MemberEnd(); ++member) {
                const std::string key {member->name.GetString(),
                                       member->name.GetStringLength()};
                if (!keys.insert(key).second) {
                    duplicate = key;
                    return true;
                }
                if (findDuplicateKeys(member->value, duplicate))
                    return true;
            }
            return false;
        }
        if (value.IsArray()) {
            for (const rapidjson::Value& element : value.GetArray()) {
                if (findDuplicateKeys(element, duplicate))
                    return true;
            }
        }
        return false;
    }
} // namespace

bool ProfileJson::parseObject(const std::string& bytes,
                              rapidjson::Document& document,
                              std::string& error)
{
    error.clear();

    if (bytes.empty()) {
        error = "the file is empty";
        return false;
    }

    const rapidjson::ParseResult result {
        document.Parse<rapidjson::kParseValidateEncodingFlag>(bytes.c_str(), bytes.size())};
    if (result.IsError()) {
        error = std::string {"invalid JSON at offset "} + std::to_string(result.Offset()) + ": " +
                rapidjson::GetParseError_En(result.Code());
        return false;
    }

    if (!document.IsObject()) {
        error = "the file root is not an object";
        return false;
    }

    return true;
}

bool ProfileJson::hasDuplicateKeys(const rapidjson::Value& value, std::string& duplicate)
{
    return findDuplicateKeys(value, duplicate);
}

bool ProfileJson::onlyAllowedKeys(const rapidjson::Value& object,
                                  const std::initializer_list<const char*>& allowed,
                                  std::string& error,
                                  const std::string& context)
{
    if (!object.IsObject()) {
        error = context + " is not an object";
        return false;
    }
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

bool ProfileJson::requireMember(const rapidjson::Value& object,
                                const char* key,
                                const rapidjson::Value*& value,
                                std::string& error,
                                const std::string& context)
{
    if (!object.IsObject()) {
        error = context + " is not an object";
        return false;
    }
    const auto member {object.FindMember(key)};
    if (member == object.MemberEnd()) {
        error = context + " is missing \"" + key + "\"";
        return false;
    }
    value = &member->value;
    return true;
}

bool ProfileJson::readStringMember(const rapidjson::Value& object,
                                   const char* key,
                                   std::string& value,
                                   std::string& error,
                                   const std::string& context,
                                   const bool nonEmpty)
{
    const rapidjson::Value* field {nullptr};
    if (!requireMember(object, key, field, error, context))
        return false;
    if (!field->IsString()) {
        error = context + " has a non-string \"" + key + "\"";
        return false;
    }
    value = std::string {field->GetString(), field->GetStringLength()};
    if (nonEmpty && value.empty()) {
        error = context + " has an empty \"" + key + "\"";
        return false;
    }
    return true;
}

bool ProfileJson::readIntMember(const rapidjson::Value& object,
                                const char* key,
                                int& value,
                                std::string& error,
                                const std::string& context,
                                const int minimum)
{
    const rapidjson::Value* field {nullptr};
    if (!requireMember(object, key, field, error, context))
        return false;
    if (!field->IsInt() || field->GetInt() < minimum) {
        error = context + " has an invalid \"" + key + "\"";
        return false;
    }
    value = field->GetInt();
    return true;
}

bool ProfileJson::readBoolMember(const rapidjson::Value& object,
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

bool ProfileJson::parseValue(const rapidjson::Value& input, Configurator::Value& value)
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

bool ProfileJson::isScalarValue(const rapidjson::Value& input)
{
    Configurator::Value ignored;
    return parseValue(input, ignored);
}

bool ProfileJson::validateOptionSet(const rapidjson::Value& optionSet,
                                    const std::string& expectedSystem,
                                    std::string& error,
                                    const std::string& context)
{
    if (!optionSet.IsObject()) {
        error = context + " is not an object";
        return false;
    }
    if (!onlyAllowedKeys(optionSet, {"schema", "version", "system", "components"}, error,
                         context))
        return false;

    std::string schema;
    if (!readStringMember(optionSet, "schema", schema, error, context))
        return false;
    if (schema != "nitropie.option-set") {
        error = context + " has an invalid schema";
        return false;
    }

    int version {0};
    if (!readIntMember(optionSet, "version", version, error, context, 1))
        return false;
    if (version != 1) {
        error = context + " has an invalid version";
        return false;
    }

    std::string system;
    if (!readStringMember(optionSet, "system", system, error, context))
        return false;
    if (system != expectedSystem) {
        error = context + " names system \"" + system + "\", expected \"" + expectedSystem + "\"";
        return false;
    }

    const rapidjson::Value* components {nullptr};
    if (!requireMember(optionSet, "components", components, error, context))
        return false;
    if (!components->IsObject() || components->Empty()) {
        error = context + " has no components";
        return false;
    }

    for (rapidjson::Value::ConstMemberIterator component {components->MemberBegin()};
         component != components->MemberEnd(); ++component) {
        const std::string componentId {component->name.GetString(),
                                       component->name.GetStringLength()};
        if (componentId.empty()) {
            error = context + " has an empty component id";
            return false;
        }
        const std::string componentContext {context + " component \"" + componentId + "\""};
        if (!component->value.IsObject()) {
            error = componentContext + " is not an object";
            return false;
        }
        if (!onlyAllowedKeys(component->value, {"version", "values"}, error, componentContext))
            return false;

        int componentVersion {0};
        if (!readIntMember(component->value, "version", componentVersion, error,
                           componentContext, 1))
            return false;

        const rapidjson::Value* values {nullptr};
        if (!requireMember(component->value, "values", values, error, componentContext))
            return false;
        if (!values->IsObject()) {
            error = componentContext + " has invalid values";
            return false;
        }
        for (rapidjson::Value::ConstMemberIterator value {values->MemberBegin()};
             value != values->MemberEnd(); ++value) {
            const std::string key {value->name.GetString(), value->name.GetStringLength()};
            if (key.empty()) {
                error = componentContext + " has an empty value key";
                return false;
            }
            if (!isScalarValue(value->value)) {
                error = componentContext + " has a non-scalar value \"" + key + "\"";
                return false;
            }
        }
    }
    return true;
}

bool ProfileJson::parseOptionSet(const std::string& text,
                                 const std::string& expectedSystem,
                                 rapidjson::Document& document,
                                 std::string& error,
                                 const std::string& context)
{
    if (!parseObject(text, document, error))
        return false;
    std::string duplicate;
    if (hasDuplicateKeys(document, duplicate)) {
        error = "duplicate JSON key \"" + duplicate + "\"";
        return false;
    }
    return validateOptionSet(document, expectedSystem, error, context);
}

std::string ProfileJson::fragment(const rapidjson::Value& value)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>,
                      rapidjson::CrtAllocator, rapidjson::kWriteValidateEncodingFlag>
        writer {buffer};
    value.Accept(writer);
    return std::string {buffer.GetString(), buffer.GetSize()};
}

bool ProfileJson::emitFragment(Writer& writer, const std::string& text)
{
    rapidjson::Document parsed;
    if (parsed.Parse<rapidjson::kParseValidateEncodingFlag>(text.c_str(), text.size())
            .HasParseError())
        return false;

    parsed.Accept(writer);
    return true;
}
