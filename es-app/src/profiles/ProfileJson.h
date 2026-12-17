//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileJson.h
//
//  Shared JSON helpers for the profile files: validated parsing, duplicate-key detection,
//  compact fragments and UTF-8 validated output. Both the personal-state store and the profile
//  metadata file use these so the rules live in one place.
//

#ifndef ES_APP_PROFILES_PROFILE_JSON_H
#define ES_APP_PROFILES_PROFILE_JSON_H

#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"

#include <initializer_list>
#include <string>

namespace ProfileJson
{
    // The writer used for every profile file: two-space indentation, UTF-8 validated output.
    using Writer = rapidjson::PrettyWriter<rapidjson::StringBuffer,
                                           rapidjson::UTF8<>,
                                           rapidjson::UTF8<>,
                                           rapidjson::CrtAllocator,
                                           rapidjson::kWriteValidateEncodingFlag>;

    // Parses a JSON object with UTF-8 validation. Returns false and sets `error` for invalid
    // JSON, a non-object root or trailing data.
    bool parseObject(const std::string& bytes, rapidjson::Document& document, std::string& error);

    // True when the value or any nested object has a duplicate member name; `duplicate` is set
    // to the first duplicate name found.
    bool hasDuplicateKeys(const rapidjson::Value& value, std::string& duplicate);

    // Rejects any member of `object` whose name is not in `allowed`. The object must itself be
    // an object.
    bool onlyAllowedKeys(const rapidjson::Value& object,
                         const std::initializer_list<const char*>& allowed,
                         std::string& error,
                         const std::string& context);

    // Looks up a required member of `object` and points `value` at it.
    bool requireMember(const rapidjson::Value& object,
                       const char* key,
                       const rapidjson::Value*& value,
                       std::string& error,
                       const std::string& context);

    // Typed member readers. Missing, wrong-typed and (for strings) empty values are rejected.
    bool readStringMember(const rapidjson::Value& object,
                          const char* key,
                          std::string& value,
                          std::string& error,
                          const std::string& context,
                          bool nonEmpty = true);
    bool readIntMember(const rapidjson::Value& object,
                       const char* key,
                       int& value,
                       std::string& error,
                       const std::string& context,
                       int minimum);
    bool readBoolMember(const rapidjson::Value& object,
                        const char* key,
                        bool& value,
                        std::string& error,
                        const std::string& context);

    // Compact JSON text of a value.
    std::string fragment(const rapidjson::Value& value);

    // Re-emits a compact fragment through a pretty writer, preserving unknown values.
    bool emitFragment(Writer& writer, const std::string& text);
} // namespace ProfileJson

#endif // ES_APP_PROFILES_PROFILE_JSON_H
