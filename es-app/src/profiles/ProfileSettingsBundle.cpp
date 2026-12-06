//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSettingsBundle.cpp
//
//  Exact parser for the profile settings bundle. Every level rejects unknown, missing and
//  duplicate keys, and every name is checked against the compiled Settings registry, so a
//  bundle that ES-DE cannot apply is rejected instead of partially applied.
//

#include "profiles/ProfileSettingsBundle.h"

#include "Log.h"

#include "rapidjson/document.h"

#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace
{
    // A bundle is a small appliance file; a larger one is treated as invalid rather than read.
    constexpr std::size_t kMaxBundleBytes {1024 * 1024};

    bool fail(std::string& error, const std::string& reason)
    {
        error = reason;
        return false;
    }

    // Rejects unknown, missing and duplicate keys at one object level.
    bool exactKeys(const rapidjson::Value& object,
                   std::initializer_list<const char*> required,
                   const std::string& where,
                   std::string& error)
    {
        if (!object.IsObject())
            return fail(error, where + " is not an object");

        std::set<std::string> seen;
        for (rapidjson::Value::ConstMemberIterator member {object.MemberBegin()};
             member != object.MemberEnd(); ++member) {
            if (!member->name.IsString())
                return fail(error, where + " has a non-string key");
            const std::string name {member->name.GetString(), member->name.GetStringLength()};
            if (!seen.insert(name).second)
                return fail(error, where + " has a duplicate key \"" + name + "\"");
        }

        for (const char* name : required) {
            if (seen.find(name) == seen.end())
                return fail(error, where + " is missing the key \"" + std::string {name} + "\"");
        }

        if (seen.size() != required.size()) {
            for (const std::string& name : seen) {
                bool known {false};
                for (const char* expected : required) {
                    if (name == expected)
                        known = true;
                }
                if (!known)
                    return fail(error,
                                where + " has an unknown key \"" + name + "\"");
            }
        }

        return true;
    }

    bool readString(const rapidjson::Value& object,
                    const char* name,
                    const std::string& where,
                    std::string& value,
                    std::string& error)
    {
        const rapidjson::Value::ConstMemberIterator member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsString())
            return fail(error, where + ": \"" + std::string {name} + "\" is not a string");
        value.assign(member->value.GetString(), member->value.GetStringLength());
        return true;
    }

    // Validates and reads an array of {name,type,value} entries. `seed` rejects skip-listed
    // names; policy entries only need a registered key of the matching type.
    bool readEntries(const rapidjson::Value& array,
                     const std::string& where,
                     const bool seed,
                     std::vector<ProfileSettings::BundleEntry>& entries,
                     std::string& error)
    {
        if (!array.IsArray())
            return fail(error, where + " is not an array");

        std::set<std::string> names;
        for (rapidjson::SizeType index {0}; index < array.Size(); ++index) {
            const rapidjson::Value& item {array[index]};
            const std::string itemWhere {where + "[" + std::to_string(index) + "]"};
            if (!exactKeys(item, {"name", "type", "value"}, itemWhere, error))
                return false;

            ProfileSettings::BundleEntry entry;
            if (!readString(item, "name", itemWhere, entry.name, error) ||
                !readString(item, "type", itemWhere, entry.type, error) ||
                !readString(item, "value", itemWhere, entry.value, error))
                return false;

            if (entry.name.empty())
                return fail(error, itemWhere + ": the name is empty");
            if (!names.insert(entry.name).second)
                return fail(error, where + " has a duplicate name \"" + entry.name + "\"");

            Settings::Type type;
            if (!ProfileSettings::typeFromName(entry.type, type))
                return fail(error,
                            itemWhere + ": unknown type \"" + entry.type + "\"");
            if (Settings::isSkippedKey(entry.name) && seed)
                return fail(error,
                            itemWhere + ": \"" + entry.name + "\" is not a persistable setting");

            Settings::Type registeredType;
            if (!Settings::getInstance()->settingType(entry.name, registeredType))
                return fail(error,
                            itemWhere + ": \"" + entry.name + "\" is not a Settings key");
            if (registeredType != type)
                return fail(error,
                            itemWhere + ": \"" + entry.name + "\" is not of type \"" + entry.type +
                                "\"");

            Settings::Value parsed;
            std::string parseError;
            if (!ProfileSettings::parseValueText(type, entry.value, parsed, parseError))
                return fail(error, itemWhere + ": " + parseError);

            entries.push_back(std::move(entry));
        }

        return true;
    }
} // namespace

namespace ProfileSettings
{
    bool typeFromName(const std::string& name, Settings::Type& type)
    {
        if (name == "bool")
            type = Settings::Type::Bool;
        else if (name == "int")
            type = Settings::Type::Int;
        else if (name == "float")
            type = Settings::Type::Float;
        else if (name == "string")
            type = Settings::Type::String;
        else
            return false;

        return true;
    }

    const char* typeName(const Settings::Type type)
    {
        switch (type) {
            case Settings::Type::Bool:
                return "bool";
            case Settings::Type::Int:
                return "int";
            case Settings::Type::Float:
                return "float";
            case Settings::Type::String:
                return "string";
        }

        return "string";
    }

    bool parseValueText(const Settings::Type type,
                        const std::string& text,
                        Settings::Value& value,
                        std::string& error)
    {
        value = Settings::Value {};
        value.type = type;

        switch (type) {
            case Settings::Type::Bool: {
                if (text == "true") {
                    value.boolean = true;
                    return true;
                }
                if (text == "false") {
                    value.boolean = false;
                    return true;
                }
                return fail(error, "the value is not \"true\" or \"false\"");
            }
            case Settings::Type::Int: {
                if (text.empty())
                    return fail(error, "the value is not a decimal integer");
                int parsed {0};
                const std::from_chars_result result {
                    std::from_chars(text.data(), text.data() + text.size(), parsed)};
                if (result.ec != std::errc() || result.ptr != text.data() + text.size())
                    return fail(error, "the value is not a decimal integer");
                value.integer = parsed;
                return true;
            }
            case Settings::Type::Float: {
                if (text.empty())
                    return fail(error, "the value is not a decimal float");
                float parsed {0.0f};
                const std::from_chars_result result {
                    std::from_chars(text.data(), text.data() + text.size(), parsed)};
                if (result.ec != std::errc() || result.ptr != text.data() + text.size() ||
                    !std::isfinite(parsed))
                    return fail(error, "the value is not a finite decimal float");
                value.floating = parsed;
                return true;
            }
            case Settings::Type::String:
                value.text = text;
                return true;
        }

        return fail(error, "the value type is unknown");
    }

    std::string formatValueText(const Settings::Value& value)
    {
        switch (value.type) {
            case Settings::Type::Bool:
                return value.boolean ? "true" : "false";
            case Settings::Type::Int:
                return std::to_string(value.integer);
            case Settings::Type::Float: {
                // Shortest decimal that round-trips to the same float, so text -> float -> text
                // is stable. The buffer is far larger than any shortest float form.
                char buffer[64];
                const std::to_chars_result result {
                    std::to_chars(buffer, buffer + sizeof(buffer), value.floating)};
                if (result.ec != std::errc())
                    return std::to_string(value.floating);
                return std::string {buffer, result.ptr};
            }
            case Settings::Type::String:
                return value.text;
        }

        return std::string {};
    }

    bool readFile(const std::string& path, std::string& bytes, std::string& error)
    {
        bytes.clear();
        const int fd {::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
        if (fd < 0)
            return fail(error,
                        "the profile settings bundle \"" + path + "\" cannot be read");

        struct stat info {};
        if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
            static_cast<std::size_t>(info.st_size) > kMaxBundleBytes) {
            ::close(fd);
            if (S_ISREG(info.st_mode))
                return fail(error, "the profile settings bundle is too large");
            return fail(error,
                        "the profile settings bundle \"" + path + "\" cannot be read");
        }

        char buffer[4096];
        while (true) {
            const ssize_t readBytes {::read(fd, buffer, sizeof(buffer))};
            if (readBytes < 0) {
                if (errno == EINTR)
                    continue;
                ::close(fd);
                return fail(error,
                            "the profile settings bundle \"" + path + "\" cannot be read");
            }
            if (readBytes == 0)
                break;
            bytes.append(buffer, static_cast<std::size_t>(readBytes));
            if (bytes.size() > kMaxBundleBytes) {
                ::close(fd);
                return fail(error, "the profile settings bundle is too large");
            }
        }
        ::close(fd);
        error.clear();
        return true;
    }

    bool loadFromEnvironment(const std::string& profileId, Bundle& bundle, std::string& error)
    {
        const char* path {std::getenv("NITROPIE_PROFILE_SETTINGS")};
        if (path == nullptr || *path == '\0')
            return fail(error, "NITROPIE_PROFILE_SETTINGS is not set");

        std::string bytes;
        if (!readFile(path, bytes, error))
            return false;

        return parse(bytes, profileId, bundle, error);
    }

    bool parse(const std::string& json,
               const std::string& profileId,
               Bundle& bundle,
               std::string& error)
    {
        bundle = Bundle {};

        rapidjson::Document document;
        document.Parse(json.c_str(), json.size());
        if (document.HasParseError() || !document.IsObject())
            return fail(error, "the profile settings bundle is not a JSON object");

        const bool hasAdminPolicy {document.HasMember("adminPolicy")};
        if (!(hasAdminPolicy ?
                  exactKeys(document, {"schema", "version", "policy", "profiles", "adminPolicy"},
                            "the bundle", error) :
                  exactKeys(document, {"schema", "version", "policy", "profiles"}, "the bundle",
                            error)))
            return false;

        std::string schema;
        if (!readString(document, "schema", "the bundle", schema, error))
            return false;
        if (schema != "nitropie.profile-settings")
            return fail(error, "the bundle schema is not \"nitropie.profile-settings\"");

        const rapidjson::Value& version {document["version"]};
        if (!version.IsInt() || version.GetInt() != 1)
            return fail(error, "the bundle version is not 1");

        if (!readEntries(document["policy"], "the bundle policy", false, bundle.policy, error))
            return false;
        if (hasAdminPolicy &&
            !readEntries(document["adminPolicy"], "the bundle administrator policy", false,
                         bundle.adminPolicy, error))
            return false;

        const rapidjson::Value& profiles {document["profiles"]};
        if (!profiles.IsArray())
            return fail(error, "the bundle profiles is not an array");

        std::set<std::string> profileIds;
        bool foundProfile {false};

        for (rapidjson::SizeType index {0}; index < profiles.Size(); ++index) {
            const rapidjson::Value& item {profiles[index]};
            const std::string where {"the bundle profiles[" + std::to_string(index) + "]"};
            if (!exactKeys(item, {"id", "settingsSeed", "metadataSeed"}, where, error))
                return false;

            std::string id;
            if (!readString(item, "id", where, id, error))
                return false;
            if (id.empty())
                return fail(error, where + ": the id is empty");
            if (!profileIds.insert(id).second)
                return fail(error, "the bundle has a duplicate profile id \"" + id + "\"");

            const rapidjson::Value& metadata {item["metadataSeed"]};
            if (!exactKeys(metadata, {"displayName", "avatar"}, where + " metadataSeed", error))
                return false;
            std::string displayName;
            std::string avatar;
            if (!readString(metadata, "displayName", where + " metadataSeed", displayName,
                            error) ||
                !readString(metadata, "avatar", where + " metadataSeed", avatar, error))
                return false;

            std::vector<BundleEntry> seed;
            if (!readEntries(item["settingsSeed"], where + " settingsSeed", true, seed, error))
                return false;

            // A name may not be both policy and seed, in any profile: the producer asserts the
            // same rule, so a bundle that violates it is invalid.
            for (const BundleEntry& entry : seed) {
                for (const BundleEntry& policy : bundle.policy) {
                    if (policy.name == entry.name)
                        return fail(error,
                                    "the bundle has \"" + entry.name +
                                        "\" in both policy and a settingsSeed");
                }
            }

            if (id == profileId) {
                bundle.seed = std::move(seed);
                bundle.seedDisplayName = displayName;
                bundle.seedAvatar = avatar;
            }

            foundProfile = foundProfile || id == profileId;
        }

        if (!foundProfile)
            return fail(error,
                        "the profile settings bundle has no entry for this profile");

        return true;
    }
} // namespace ProfileSettings
