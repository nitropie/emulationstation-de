//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DaemonRpcWire.h
//
//  Framed JSON transport and JSON field helpers shared by the nitropied thin-client backends.
//

#ifndef ES_CORE_PROFILES_DAEMON_RPC_WIRE_H
#define ES_CORE_PROFILES_DAEMON_RPC_WIRE_H

#include "rapidjson/document.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DaemonRpcWire
{
    inline constexpr const char* RequestSchema {"nitropie.rpc-request"};
    inline constexpr const char* ResponseSchema {"nitropie.rpc-response"};
    inline constexpr const char* EventSchema {"nitropie.rpc-event"};
    inline constexpr int Version {1};
    inline constexpr std::uint32_t MaxFrameBytes {1024U * 1024U};

    enum class FrameResult {
        frame,
        idle,
        closed
    };

    bool sendAll(int fd, const std::string& frame, int timeoutMs, std::string& error);
    std::string frame(const std::string& body);
    FrameResult readFrame(
        int fd, std::string& buffer, std::string& body, int timeoutMs, std::string& error);
    bool sendFrame(int fd, const std::string& body, int timeoutMs, std::string& error);
    int connectSocket(const std::string& path, int timeoutMs, std::string& error);
    std::string randomRequestId();

    bool parseJson(const std::string& body, rapidjson::Document& document, std::string& error);
    bool checkEnvelope(const rapidjson::Value& document, const char* schema, std::string& error);

    bool getString(const rapidjson::Value& object,
                   const char* name,
                   std::string& value,
                   const char* subject,
                   std::string& error);
    bool getBool(const rapidjson::Value& object,
                 const char* name,
                 bool& value,
                 const char* subject,
                 std::string& error);
    bool getUnsigned(const rapidjson::Value& object,
                     const char* name,
                     std::uint64_t& value,
                     const char* subject,
                     std::string& error);
    bool getSigned(const rapidjson::Value& object,
                   const char* name,
                   std::int64_t& value,
                   const char* subject,
                   std::string& error);
    bool getStrings(const rapidjson::Value& object,
                    const char* name,
                    std::vector<std::string>& values,
                    const char* subject,
                    std::string& error);
} // namespace DaemonRpcWire

#endif // ES_CORE_PROFILES_DAEMON_RPC_WIRE_H
