//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceSettingsStore.cpp
//

#include "profiles/DeviceSettingsStore.h"

#include "profiles/DaemonRpcClient.h"
#include "profiles/DaemonRpcSession.h"
#include "profiles/ProfileSession.h"

#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace
{
    constexpr const char* sRequestSchema {"nitropie.rpc-request"};
    constexpr const char* sResponseSchema {"nitropie.rpc-response"};
    constexpr int sVersion {1};

    bool sInitialized {false};
    bool sActive {false};

    bool isPermanentSource(const std::string& source)
    {
        return !source.empty() && source != "chooser" && source != "onboarding" &&
               source != ProfileSession::GUEST_PROFILE_ID;
    }

    std::string randomRequestId()
    {
        std::random_device device;
        constexpr const char* digits {"0123456789abcdef"};
        std::string id;
        id.reserve(32);
        for (int index {0}; index < 32; ++index)
            id.push_back(digits[device() % 16]);
        return id;
    }

    bool stringMember(const rapidjson::Value& object,
                      const char* name,
                      std::string& value,
                      std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd()) {
            error = std::string {"the session daemon reply is missing "} + name;
            return false;
        }
        if (!member->value.IsString()) {
            error = std::string {"the session daemon reply has an invalid "} + name;
            return false;
        }
        value = member->value.GetString();
        return true;
    }

    bool int64Member(const rapidjson::Value& object,
                     const char* name,
                     long long& value,
                     std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd()) {
            error = std::string {"the session daemon reply is missing "} + name;
            return false;
        }
        if (member->value.IsInt64()) {
            value = member->value.GetInt64();
            return true;
        }
        if (member->value.IsUint64() &&
            member->value.GetUint64() <=
                static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) {
            value = static_cast<long long>(member->value.GetUint64());
            return true;
        }
        error = std::string {"the session daemon reply has an invalid "} + name;
        return false;
    }

    bool boolMember(const rapidjson::Value& object,
                    const char* name,
                    bool& value,
                    std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd()) {
            error = std::string {"the session daemon reply is missing "} + name;
            return false;
        }
        if (!member->value.IsBool()) {
            error = std::string {"the session daemon reply has an invalid "} + name;
            return false;
        }
        value = member->value.GetBool();
        return true;
    }

    bool parseRevision(const rapidjson::Value& object,
                       DeviceSettings::Revision& revision,
                       std::string& error)
    {
        if (!object.IsObject()) {
            error = "the session daemon reply has an invalid revision";
            return false;
        }
        DeviceSettings::Revision parsed;
        if (!int64Member(object, "id", parsed.id, error) ||
            !stringMember(object, "scope", parsed.scope, error))
            return false;
        const auto parent {object.FindMember("parentId")};
        if (parent == object.MemberEnd()) {
            error = "the session daemon reply is missing parentId";
            return false;
        }
        if (parent->value.IsNull()) {
            parsed.hasParent = false;
            parsed.parentId = 0;
        }
        else {
            std::string parentError;
            if (!int64Member(object, "parentId", parsed.parentId, parentError)) {
                error = "the session daemon reply has an invalid parentId";
                return false;
            }
            parsed.hasParent = true;
        }
        if (!stringMember(object, "actorId", parsed.actorId, error) ||
            !stringMember(object, "summary", parsed.summary, error) ||
            !stringMember(object, "createdAt", parsed.createdAt, error))
            return false;
        revision = std::move(parsed);
        return true;
    }

    bool call(const std::string& action,
              const std::string& scope,
              rapidjson::Document& result,
              std::string& error)
    {
        DeviceSettings::initialize();
        if (!sActive) {
            error = "the session daemon is not available";
            return false;
        }
        const DaemonRpcSession::Credentials& credentials {DaemonRpcSession::capture()};
        const std::string requestId {randomRequestId()};

        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer {buffer};
        writer.StartObject();
        writer.Key("schema");
        writer.String(sRequestSchema);
        writer.Key("version");
        writer.Int(sVersion);
        writer.Key("requestId");
        writer.String(requestId.c_str());
        writer.Key("action");
        writer.String(action.c_str());
        if (!credentials.source.empty()) {
            writer.Key("sourceProfileId");
            writer.String(credentials.source.c_str());
        }
        if (!credentials.nonce.empty()) {
            writer.Key("sessionNonce");
            writer.String(credentials.nonce.c_str());
        }
        writer.Key("payload");
        writer.StartObject();
        writer.Key("scope");
        writer.String(scope.c_str(), static_cast<rapidjson::SizeType>(scope.size()));
        writer.EndObject();
        writer.EndObject();
        const std::string body {buffer.GetString(), buffer.GetSize()};

        std::string reply;
        if (!DaemonRpcClient::send(credentials.socketPath, body, reply, error))
            return false;

        rapidjson::Document document;
        document.Parse(reply.c_str(), reply.size());
        if (document.HasParseError() || !document.IsObject()) {
            error = "the session daemon returned an unreadable reply";
            return false;
        }
        std::string schema;
        long long version {0};
        if (!stringMember(document, "schema", schema, error) ||
            !int64Member(document, "version", version, error))
            return false;
        if (schema != sResponseSchema || version != sVersion) {
            error = "the session daemon reply has an unexpected schema or version";
            return false;
        }
        std::string actualId;
        if (!stringMember(document, "requestId", actualId, error))
            return false;
        if (actualId != requestId) {
            error = "the session daemon reply does not match the request";
            return false;
        }
        std::string status;
        if (!stringMember(document, "status", status, error))
            return false;
        if (status == "refused") {
            std::string message;
            if (!stringMember(document, "error", message, error))
                error = "the session daemon refused the request";
            else
                error = message;
            return false;
        }
        if (status != "ok") {
            error = "the session daemon returned status " + status;
            return false;
        }
        const auto resultMember {document.FindMember("result")};
        if (resultMember == document.MemberEnd() || !resultMember->value.IsObject()) {
            error = "the session daemon reply has no result object";
            return false;
        }
        result.CopyFrom(resultMember->value, result.GetAllocator());
        return true;
    }
} // namespace

namespace DeviceSettings
{
    void initialize()
    {
        if (sInitialized)
            return;
        sInitialized = true;
        const DaemonRpcSession::Credentials& credentials {DaemonRpcSession::capture()};
        sActive = !credentials.socketPath.empty() && !credentials.nonce.empty() &&
                  isPermanentSource(credentials.source);
    }

    bool active()
    {
        initialize();
        return sActive;
    }

    bool readScope(const std::string& scope, std::vector<Setting>& settings, std::string& error)
    {
        settings.clear();
        rapidjson::Document result;
        if (!call("device-settings-scope", scope, result, error))
            return false;
        std::string actualScope;
        if (!stringMember(result, "scope", actualScope, error))
            return false;
        if (actualScope != scope) {
            error = "the session daemon replied with a different scope";
            return false;
        }
        const auto rows {result.FindMember("settings")};
        if (rows == result.MemberEnd() || !rows->value.IsArray()) {
            error = "the session daemon reply has an invalid settings list";
            return false;
        }
        std::vector<Setting> parsed;
        parsed.reserve(rows->value.Size());
        for (const rapidjson::Value& row : rows->value.GetArray()) {
            if (!row.IsObject()) {
                error = "the session daemon reply has an invalid setting";
                return false;
            }
            Setting setting;
            if (!stringMember(row, "name", setting.name, error) ||
                !stringMember(row, "type", setting.type, error) ||
                !stringMember(row, "value", setting.value, error) ||
                !boolMember(row, "enforced", setting.enforced, error))
                return false;
            parsed.push_back(std::move(setting));
        }
        settings = std::move(parsed);
        return true;
    }

    bool readRevisions(const std::string& scope,
                       std::vector<Revision>& revisions,
                       std::string& error)
    {
        revisions.clear();
        rapidjson::Document result;
        if (!call("device-settings-revisions", scope, result, error))
            return false;
        std::string actualScope;
        if (!stringMember(result, "scope", actualScope, error))
            return false;
        if (actualScope != scope) {
            error = "the session daemon replied with a different scope";
            return false;
        }
        const auto rows {result.FindMember("revisions")};
        if (rows == result.MemberEnd() || !rows->value.IsArray()) {
            error = "the session daemon reply has an invalid revisions list";
            return false;
        }
        std::vector<Revision> parsed;
        parsed.reserve(rows->value.Size());
        for (const rapidjson::Value& row : rows->value.GetArray()) {
            Revision revision;
            if (!parseRevision(row, revision, error))
                return false;
            parsed.push_back(std::move(revision));
        }
        revisions = std::move(parsed);
        return true;
    }

    bool readHead(const std::string& scope, Revision& revision, std::string& error)
    {
        rapidjson::Document result;
        if (!call("device-settings-head", scope, result, error))
            return false;
        std::string actualScope;
        if (!stringMember(result, "scope", actualScope, error))
            return false;
        if (actualScope != scope) {
            error = "the session daemon replied with a different scope";
            return false;
        }
        const auto head {result.FindMember("revision")};
        if (head == result.MemberEnd() || !head->value.IsObject()) {
            error = "the session daemon reply has an invalid head revision";
            return false;
        }
        return parseRevision(head->value, revision, error);
    }

    void resetForTesting()
    {
        sInitialized = false;
        sActive = false;
    }
} // namespace DeviceSettings
