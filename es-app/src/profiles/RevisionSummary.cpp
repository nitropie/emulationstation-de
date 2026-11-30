//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  RevisionSummary.cpp
//

#include "profiles/RevisionSummary.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace
{
    struct Member {
        std::string value;
        std::string type;
    };

    std::map<std::string, Member> members(const std::string& payload)
    {
        rapidjson::Document document;
        document.Parse(payload.c_str(), payload.size());
        std::map<std::string, Member> result;
        if (document.HasParseError() || !document.IsObject())
            return result;
        for (rapidjson::Value::ConstMemberIterator member {document.MemberBegin()};
             member != document.MemberEnd(); ++member) {
            Member entry;
            if (member->value.IsObject()) {
                // ui_settings payloads wrap every value as {"type": ..., "value": ...}.
                const rapidjson::Value::ConstMemberIterator value {
                    member->value.FindMember("value")};
                const rapidjson::Value::ConstMemberIterator type {
                    member->value.FindMember("type")};
                if (value != member->value.MemberEnd() && value->value.IsString())
                    entry.value = value->value.GetString();
                if (type != member->value.MemberEnd() && type->value.IsString())
                    entry.type = type->value.GetString();
            }
            else if (member->value.IsString()) {
                entry.type = "string";
                entry.value = member->value.GetString();
            }
            else if (member->value.IsBool()) {
                entry.type = "bool";
                entry.value = member->value.GetBool() ? "true" : "false";
            }
            else if (member->value.IsInt64()) {
                entry.type = "int";
                entry.value = std::to_string(member->value.GetInt64());
            }
            else if (member->value.IsDouble()) {
                entry.type = "float";
                entry.value = std::to_string(member->value.GetDouble());
            }
            else if (member->value.IsNull()) {
                // A cleared field still counts as a member so removing or setting it diffs.
                entry.type = "null";
            }
            result.emplace(member->name.GetString(), entry);
        }
        return result;
    }

    std::vector<std::string> changedKeys(const std::map<std::string, Member>& head,
                                         const std::map<std::string, Member>& next)
    {
        std::vector<std::string> changed;
        for (const auto& entry : next) {
            const auto found {head.find(entry.first)};
            if (found == head.end() || found->second.value != entry.second.value ||
                found->second.type != entry.second.type)
                changed.push_back(entry.first);
        }
        for (const auto& entry : head) {
            if (next.find(entry.first) == next.end())
                changed.push_back(entry.first);
        }
        std::sort(changed.begin(), changed.end());
        return changed;
    }

    std::string join(const std::vector<std::string>& keys, std::size_t count)
    {
        std::string text;
        for (std::size_t index {0}; index < count; ++index)
            text += (index == 0 ? "" : ", ") + keys[index];
        return text;
    }
} // namespace

namespace RevisionSummary
{
    std::string rollback(const std::string& scopeSummary, const std::string& createdAt)
    {
        return "Restored " + scopeSummary + " from " + createdAt;
    }

    std::string resetToSeed()
    {
        return "Reset to Nix seed defaults";
    }

    std::string uiSettings(const std::string& headPayload,
                           const std::string& newPayload,
                           const std::map<std::string, std::string>& compiledDefaults)
    {
        const std::map<std::string, Member> head {members(headPayload)};
        const std::map<std::string, Member> next {members(newPayload)};
        const std::vector<std::string> changed {changedKeys(head, next)};
        if (changed.empty())
            return "UI settings";

        // The menu resolves these from the theme on first visit. The revision is still shown.
        const std::set<std::string> themeKeys {
            "ThemeColorScheme", "ThemeFontSize", "ThemeVariant"};
        bool themeResolved {true};
        for (const std::string& key : changed) {
            const auto defaultValue {compiledDefaults.find(key)};
            const auto headValue {head.find(key)};
            if (themeKeys.count(key) == 0 || defaultValue == compiledDefaults.end() ||
                headValue == head.end() || headValue->second.value != defaultValue->second) {
                themeResolved = false;
                break;
            }
        }
        if (themeResolved)
            return "Theme options resolved by the theme";

        const std::size_t shown {std::min<std::size_t>(3, changed.size())};
        std::string text {"UI settings: " + join(changed, shown)};
        if (changed.size() > shown)
            text += " and " + std::to_string(changed.size() - shown) + " more";
        return text;
    }

    std::string scoped(const std::string& displaySummary,
                       const std::string& headPayload,
                       const std::string& newPayload)
    {
        const std::vector<std::string> changed {
            changedKeys(members(headPayload), members(newPayload))};
        if (changed.empty())
            return displaySummary;
        return displaySummary + ": " + join(changed, changed.size());
    }
} // namespace RevisionSummary
