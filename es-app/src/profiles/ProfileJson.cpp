//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileJson.cpp
//
//  Shared JSON helpers for the profile files.
//

#include "profiles/ProfileJson.h"

#include "rapidjson/error/en.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <set>

namespace
{
    bool findDuplicateKeys(const rapidjson::Value& value, std::string& duplicate)
    {
        if (value.IsObject()) {
            std::set<std::string> keys;
            for (rapidjson::Value::ConstMemberIterator member {value.MemberBegin()};
                 member != value.MemberEnd(); ++member) {
                const std::string key {member->name.GetString(), member->name.GetStringLength()};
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
        if (std::find_if(allowed.begin(), allowed.end(),
                         [&name](const char* key) { return name == key; }) == allowed.end()) {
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
