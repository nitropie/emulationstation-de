//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClient.cpp
//

#include "profiles/ConfiguratorClient.h"

#include "rapidjson/document.h"
#include "rapidjson/error/en.h"

#if !defined(_WIN64)
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <utility>

namespace
{
    constexpr std::size_t sMaxCapturedOutput {4U * 1024U * 1024U};

    std::string trimEnd(const std::string& text)
    {
        std::size_t end {text.size()};
        while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r' ||
                           text[end - 1] == ' ' || text[end - 1] == '\t'))
            --end;
        return text.substr(0, end);
    }

    bool failParse(Configurator::Error& error, const std::string& message)
    {
        error = Configurator::Error {Configurator::ErrorKind::InvalidOutput, "invalid-output",
                                     message, 0};
        return false;
    }

    bool parseJsonObject(const std::string& text,
                         rapidjson::Document& document,
                         Configurator::Error& error,
                         const std::string& label)
    {
        const rapidjson::ParseResult parsed {
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.c_str(), text.size())};
        if (parsed.IsError()) {
            return failParse(error, label + " returned invalid JSON at offset " +
                                        std::to_string(parsed.Offset()) + ": " +
                                        rapidjson::GetParseError_En(parsed.Code()));
        }
        if (!document.IsObject())
            return failParse(error, label + " returned a non-object JSON document");
        return true;
    }

    bool onlyAllowedKeys(const rapidjson::Value& object,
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
                          const std::string& context,
                          const bool nonEmpty = true)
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

    bool readIntMember(const rapidjson::Value& object,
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
            input.GetUint64() <= static_cast<std::uint64_t>(
                                     std::numeric_limits<long long>::max())) {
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

    bool parseClassification(const std::string& text,
                             Configurator::Classification& classification)
    {
        if (text == "compatible")
            classification = Configurator::Classification::Compatible;
        else if (text == "upgradable")
            classification = Configurator::Classification::Upgradable;
        else if (text == "incompatible")
            classification = Configurator::Classification::Incompatible;
        else
            return false;
        return true;
    }

    bool parseDescriptor(const std::string& text,
                         Configurator::OptionDescriptor& descriptor,
                         Configurator::Error& error)
    {
        rapidjson::Document document;
        if (!parseJsonObject(text, document, error, "options"))
            return false;

        std::string parseError;
        if (!onlyAllowedKeys(document, {"schema", "version", "system", "components", "options"},
                             parseError, "options descriptor"))
            return failParse(error, parseError);

        Configurator::OptionDescriptor parsed;
        if (!readStringMember(document, "schema", parsed.schema, parseError,
                              "options descriptor") ||
            parsed.schema != "nitropie.configurator.options" ||
            !readIntMember(document, "version", parsed.version, parseError, "options descriptor",
                           1) ||
            parsed.version != 1 ||
            !readStringMember(document, "system", parsed.system, parseError,
                              "options descriptor")) {
            return failParse(error, parseError.empty() ? "options descriptor has an unsupported "
                                                        "schema or version"
                                                       : parseError);
        }

        const rapidjson::Value* components {nullptr};
        if (!requireMember(document, "components", components, parseError, "options descriptor") ||
            !components->IsArray() || components->Empty()) {
            return failParse(error, parseError.empty() ? "options descriptor has no components"
                                                        : parseError);
        }
        for (const rapidjson::Value& component : components->GetArray()) {
            if (!onlyAllowedKeys(component, {"id", "version"}, parseError,
                                 "descriptor component"))
                return failParse(error, parseError);
            Configurator::DescriptorComponent entry;
            if (!readStringMember(component, "id", entry.id, parseError, "descriptor component") ||
                !readIntMember(component, "version", entry.version, parseError,
                               "descriptor component", 1))
                return failParse(error, parseError);
            if (parsed.findComponent(entry.id) != nullptr)
                return failParse(error, "options descriptor has duplicate component \"" +
                                            entry.id + "\"");
            parsed.components.push_back(std::move(entry));
        }

        const rapidjson::Value* options {nullptr};
        if (!requireMember(document, "options", options, parseError, "options descriptor") ||
            !options->IsArray()) {
            return failParse(error, parseError.empty() ? "options descriptor has no options array"
                                                        : parseError);
        }
        for (const rapidjson::Value& option : options->GetArray()) {
            if (!onlyAllowedKeys(option,
                                 {"id", "component", "type", "label", "default", "values",
                                  "visibleWhen", "availability"},
                                 parseError, "descriptor option"))
                return failParse(error, parseError);
            Configurator::DescriptorOption entry;
            if (!readStringMember(option, "id", entry.id, parseError, "descriptor option") ||
                !readStringMember(option, "component", entry.component, parseError,
                                  "descriptor option") ||
                !readStringMember(option, "label", entry.label, parseError, "descriptor option"))
                return failParse(error, parseError);
            if (parsed.findComponent(entry.component) == nullptr)
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" names an unknown component");
            if (parsed.findOption(entry.id) != nullptr)
                return failParse(error, "options descriptor has duplicate option \"" + entry.id +
                                            "\"");

            std::string typeText;
            if (!readStringMember(option, "type", typeText, parseError, "descriptor option"))
                return failParse(error, parseError);
            if (typeText == "bool")
                entry.type = Configurator::OptionType::Bool;
            else if (typeText == "enum")
                entry.type = Configurator::OptionType::Enum;
            else
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" has an unknown type");

            const rapidjson::Value* defaultValue {nullptr};
            if (!requireMember(option, "default", defaultValue, parseError, "descriptor option") ||
                !parseValue(*defaultValue, entry.defaultValue)) {
                return failParse(error, parseError.empty() ? "descriptor option \"" + entry.id +
                                                                 "\" has an invalid default"
                                                           : parseError);
            }

            const auto valuesMember {option.FindMember("values")};
            if (valuesMember != option.MemberEnd()) {
                const rapidjson::Value& values {valuesMember->value};
                if (!values.IsArray())
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" has a non-array values field");
                for (const rapidjson::Value& value : values.GetArray()) {
                    if (!value.IsString() || value.GetStringLength() == 0)
                        return failParse(error, "descriptor option \"" + entry.id +
                                                    "\" has an invalid enum value");
                    entry.values.emplace_back(value.GetString(), value.GetStringLength());
                }
            }
            if (entry.type == Configurator::OptionType::Enum && entry.values.empty())
                return failParse(error, "enum descriptor option \"" + entry.id +
                                            "\" has no values");

            const rapidjson::Value* visibleWhen {nullptr};
            if (!requireMember(option, "visibleWhen", visibleWhen, parseError, "descriptor option"))
                return failParse(error, parseError);
            if (!visibleWhen->IsNull()) {
                if (!onlyAllowedKeys(*visibleWhen, {"option", "value"}, parseError,
                                     "visibleWhen"))
                    return failParse(error, parseError);
                Configurator::VisibleWhen condition;
                if (!readStringMember(*visibleWhen, "option", condition.option, parseError,
                                      "visibleWhen")) {
                    return failParse(error, parseError);
                }
                const rapidjson::Value* conditionValue {nullptr};
                if (!requireMember(*visibleWhen, "value", conditionValue, parseError,
                                   "visibleWhen") ||
                    !parseValue(*conditionValue, condition.value))
                    return failParse(error, parseError.empty() ? "visibleWhen has an invalid "
                                                                 "value"
                                                               : parseError);
                entry.visibleWhen = std::move(condition);
            }

            const rapidjson::Value* availability {nullptr};
            if (!requireMember(option, "availability", availability, parseError,
                               "descriptor option"))
                return failParse(error, parseError);
            if (!onlyAllowedKeys(*availability, {"available", "reason"}, parseError,
                                 "availability"))
                return failParse(error, parseError);
            if (!readBoolMember(*availability, "available", entry.availability.available,
                                parseError, "availability"))
                return failParse(error, parseError);
            const rapidjson::Value* reason {nullptr};
            if (!requireMember(*availability, "reason", reason, parseError, "availability"))
                return failParse(error, parseError);
            if (!reason->IsNull()) {
                if (!reason->IsString())
                    return failParse(error, "availability has a non-string reason");
                entry.availability.reason = std::string {reason->GetString(),
                                                         reason->GetStringLength()};
            }

            parsed.options.push_back(std::move(entry));
        }

        descriptor = std::move(parsed);
        return true;
    }

    bool parseValidationResult(const std::string& text,
                               const std::string& expectedSystem,
                               Configurator::ValidationResult& result,
                               Configurator::Error& error)
    {
        rapidjson::Document document;
        if (!parseJsonObject(text, document, error, "validate"))
            return false;

        std::string parseError;
        if (!onlyAllowedKeys(document, {"schema", "version", "system", "status", "components"},
                             parseError, "validate result"))
            return failParse(error, parseError);

        Configurator::ValidationResult parsed;
        if (!readStringMember(document, "schema", parsed.schema, parseError, "validate result") ||
            parsed.schema != "nitropie.configurator.validate-result" ||
            !readIntMember(document, "version", parsed.version, parseError, "validate result",
                           1) ||
            parsed.version != 1 ||
            !readStringMember(document, "system", parsed.system, parseError, "validate result")) {
            return failParse(error, parseError.empty() ? "validate result has an unsupported "
                                                        "schema or version"
                                                       : parseError);
        }
        if (parsed.system != expectedSystem)
            return failParse(error, "validate result names system \"" + parsed.system +
                                        "\", expected \"" + expectedSystem + "\"");

        std::string statusText;
        if (!readStringMember(document, "status", statusText, parseError, "validate result") ||
            !parseClassification(statusText, parsed.status)) {
            return failParse(error, parseError.empty() ? "validate result has an invalid status"
                                                        : parseError);
        }

        const rapidjson::Value* components {nullptr};
        if (!requireMember(document, "components", components, parseError, "validate result") ||
            !components->IsArray() || components->Empty()) {
            return failParse(error, parseError.empty() ? "validate result has no components"
                                                        : parseError);
        }
        for (const rapidjson::Value& component : components->GetArray()) {
            if (!onlyAllowedKeys(component,
                                 {"id", "version", "status", "targetVersion", "reason"},
                                 parseError, "validate component"))
                return failParse(error, parseError);
            Configurator::ComponentClassification entry;
            if (!readStringMember(component, "id", entry.id, parseError,
                                  "validate component") ||
                !readIntMember(component, "version", entry.version, parseError,
                               "validate component", 1)) {
                return failParse(error, parseError);
            }
            std::string componentStatus;
            if (!readStringMember(component, "status", componentStatus, parseError,
                                  "validate component") ||
                !parseClassification(componentStatus, entry.status)) {
                return failParse(error, parseError.empty() ? "validate component has an invalid "
                                                             "status"
                                                           : parseError);
            }
            const rapidjson::Value* targetVersion {nullptr};
            if (!requireMember(component, "targetVersion", targetVersion, parseError,
                               "validate component"))
                return failParse(error, parseError);
            if (!targetVersion->IsNull()) {
                if (!targetVersion->IsInt() || targetVersion->GetInt() < 1)
                    return failParse(error, "validate component has an invalid targetVersion");
                entry.targetVersion = targetVersion->GetInt();
            }
            const rapidjson::Value* reason {nullptr};
            if (!requireMember(component, "reason", reason, parseError, "validate component"))
                return failParse(error, parseError);
            if (!reason->IsNull()) {
                if (!reason->IsString())
                    return failParse(error, "validate component has a non-string reason");
                entry.reason = std::string {reason->GetString(), reason->GetStringLength()};
            }
            parsed.components.push_back(std::move(entry));
        }

        result = std::move(parsed);
        return true;
    }

    bool parseConfiguratorError(const std::string& text, Configurator::Error& error)
    {
        rapidjson::Document document;
        const rapidjson::ParseResult parsed {
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.c_str(), text.size())};
        if (parsed.IsError() || !document.IsObject())
            return false;

        std::string parseError;
        if (!onlyAllowedKeys(document, {"schema", "version", "code", "message"}, parseError,
                             "configurator error"))
            return false;
        std::string schema;
        std::string code;
        std::string message;
        int version {0};
        if (!readStringMember(document, "schema", schema, parseError, "configurator error") ||
            schema != "nitropie.configurator.error" ||
            !readIntMember(document, "version", version, parseError, "configurator error", 1) ||
            version != 1 ||
            !readStringMember(document, "code", code, parseError, "configurator error") ||
            !readStringMember(document, "message", message, parseError, "configurator error")) {
            return false;
        }
        error = Configurator::Error {Configurator::ErrorKind::ConfigError, code, message, 78};
        return true;
    }

    bool validateOptionSetDocument(const std::string& text,
                                   const std::string& expectedSystem,
                                   Configurator::Error& error)
    {
        rapidjson::Document document;
        if (!parseJsonObject(text, document, error, "migrate"))
            return false;

        std::string parseError;
        const rapidjson::Value* schema {nullptr};
        const rapidjson::Value* version {nullptr};
        const rapidjson::Value* system {nullptr};
        const rapidjson::Value* components {nullptr};
        if (!requireMember(document, "schema", schema, parseError, "migrate output") ||
            !schema->IsString() || std::string {schema->GetString(), schema->GetStringLength()} !=
                                      "nitropie.option-set" ||
            !requireMember(document, "version", version, parseError, "migrate output") ||
            !version->IsInt() || version->GetInt() != 1 ||
            !requireMember(document, "system", system, parseError, "migrate output") ||
            !system->IsString() ||
            std::string {system->GetString(), system->GetStringLength()} != expectedSystem ||
            !requireMember(document, "components", components, parseError, "migrate output") ||
            !components->IsObject() || components->MemberCount() == 0) {
            return failParse(error, "migrate output is not a valid option set");
        }
        return true;
    }

    bool writeAll(const int fd, const std::string& bytes)
    {
#if !defined(_WIN64)
        std::size_t written {0};
        while (written < bytes.size()) {
            const ssize_t result {
                ::write(fd, bytes.data() + written, bytes.size() - written)};
            if (result > 0) {
                written += static_cast<std::size_t>(result);
                continue;
            }
            if (result < 0 && errno == EINTR)
                continue;
            return false;
        }
        return true;
#else
        (void)fd;
        (void)bytes;
        return false;
#endif
    }

#if !defined(_WIN64)
    class TemporaryFile
    {
    public:
        ~TemporaryFile()
        {
            if (!path.empty())
                ::unlink(path.c_str());
        }

        std::string path;
    };

    bool writeTemporaryFile(const std::string& contents,
                            TemporaryFile& file,
                            Configurator::Error& error)
    {
        std::error_code ec;
        std::filesystem::path directory {std::filesystem::temp_directory_path(ec)};
        if (ec)
            directory = "/tmp";
        std::string pattern {(directory / "es-de-configurator-XXXXXX").string()};
        std::vector<char> buffer {pattern.begin(), pattern.end()};
        buffer.push_back('\0');
        const int fd {::mkstemp(buffer.data())};
        if (fd < 0) {
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot create a temporary option-set file: " + std::string {std::strerror(errno)},
                -1};
            return false;
        }
        ::fchmod(fd, 0600);
        file.path = buffer.data();
        const bool written {writeAll(fd, contents)};
        const int savedErrno {errno};
        if (::close(fd) != 0 || !written) {
            const int failure {written ? errno : savedErrno};
            ::unlink(file.path.c_str());
            file.path.clear();
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot write the temporary option-set file: " +
                    std::string {std::strerror(failure)},
                -1};
            return false;
        }
        return true;
    }

    void readAvailable(const int fd,
                       std::string& output,
                       bool& closed,
                       bool& failed)
    {
        char buffer[8192];
        for (;;) {
            const ssize_t result {::read(fd, buffer, sizeof(buffer))};
            if (result > 0) {
                if (output.size() < sMaxCapturedOutput) {
                    const std::size_t remaining {sMaxCapturedOutput - output.size()};
                    output.append(buffer, std::min(static_cast<std::size_t>(result), remaining));
                }
                continue;
            }
            if (result == 0) {
                closed = true;
                return;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;
            failed = true;
            closed = true;
            return;
        }
    }

    void reapAfterFailure(const pid_t pid)
    {
        int status {0};
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
#endif

    bool runProcess(const std::string& launcherPrefix,
                    const std::vector<std::string>& arguments,
                    const std::chrono::milliseconds timeout,
                    int& exitCode,
                    std::string& stdoutText,
                    std::string& stderrText,
                    Configurator::Error& error)
    {
        exitCode = -1;
        stdoutText.clear();
        stderrText.clear();
        if (launcherPrefix.empty()) {
            error = Configurator::Error {Configurator::ErrorKind::InvalidRequest,
                                         "invalid-request",
                                         "the launcher prefix is empty", -1};
            return false;
        }
#if defined(_WIN64)
        (void)arguments;
        (void)timeout;
        error = Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                     "the configurator client is not available on Windows", -1};
        return false;
#else
        const std::string script {launcherPrefix + " \"$@\""};
        std::vector<std::string> shellArguments;
        shellArguments.reserve(arguments.size() + 4);
        shellArguments.emplace_back("sh");
        shellArguments.emplace_back("-c");
        shellArguments.push_back(script);
        shellArguments.emplace_back("sh");
        for (const std::string& argument : arguments)
            shellArguments.push_back(argument);
        std::vector<char*> argv;
        argv.reserve(shellArguments.size() + 1);
        for (std::string& argument : shellArguments)
            argv.push_back(argument.data());
        argv.push_back(nullptr);

        int outPipe[2] {-1, -1};
        int errPipe[2] {-1, -1};
        if (::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
            if (outPipe[0] >= 0) {
                ::close(outPipe[0]);
                ::close(outPipe[1]);
            }
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot create configurator output pipes: " + std::string {std::strerror(errno)},
                -1};
            return false;
        }

        const pid_t pid {::fork()};
        if (pid < 0) {
            const int savedErrno {errno};
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            ::close(errPipe[0]);
            ::close(errPipe[1]);
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot start the configurator: " + std::string {std::strerror(savedErrno)}, -1};
            return false;
        }
        if (pid == 0) {
            ::setpgid(0, 0);
            const int nullFd {::open("/dev/null", O_RDONLY)};
            if (nullFd >= 0) {
                ::dup2(nullFd, STDIN_FILENO);
                if (nullFd > STDERR_FILENO)
                    ::close(nullFd);
            }
            ::dup2(outPipe[1], STDOUT_FILENO);
            ::dup2(errPipe[1], STDERR_FILENO);
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            ::close(errPipe[0]);
            ::close(errPipe[1]);
            ::execv("/bin/sh", argv.data());
            ::_exit(127);
        }

        ::setpgid(pid, pid);
        ::close(outPipe[1]);
        ::close(errPipe[1]);
        for (const int fd : {outPipe[0], errPipe[0]}) {
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            const int flags {::fcntl(fd, F_GETFL, 0)};
            if (flags >= 0)
                ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }

        const auto deadline {std::chrono::steady_clock::now() + timeout};
        bool outClosed {false};
        bool errClosed {false};
        bool readFailed {false};
        bool exited {false};
        bool timedOut {false};
        int status {0};

        while (!(outClosed && errClosed && exited)) {
            if (std::chrono::steady_clock::now() >= deadline) {
                timedOut = true;
                break;
            }
            if (!exited) {
                const pid_t waited {::waitpid(pid, &status, WNOHANG)};
                if (waited == pid) {
                    exited = true;
                }
                else if (waited < 0 && errno != EINTR) {
                    timedOut = false;
                    break;
                }
            }

            const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now())};
            const int waitMs {std::max(0, std::min(50, static_cast<int>(remaining.count())))};
            pollfd descriptors[2];
            nfds_t count {0};
            if (!outClosed)
                descriptors[count++] = {outPipe[0], POLLIN, 0};
            if (!errClosed)
                descriptors[count++] = {errPipe[0], POLLIN, 0};

            if (count > 0) {
                const int ready {::poll(descriptors, count, waitMs)};
                if (ready < 0) {
                    if (errno == EINTR)
                        continue;
                    readFailed = true;
                    break;
                }
                if (ready > 0) {
                    for (nfds_t index {0}; index < count; ++index) {
                        if (descriptors[index].revents == 0)
                            continue;
                        if (descriptors[index].fd == outPipe[0])
                            readAvailable(outPipe[0], stdoutText, outClosed, readFailed);
                        else
                            readAvailable(errPipe[0], stderrText, errClosed, readFailed);
                    }
                }
            }
            else {
                ::poll(nullptr, 0, waitMs);
            }
        }

        if (timedOut) {
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            reapAfterFailure(pid);
            ::close(outPipe[0]);
            ::close(errPipe[0]);
            error = Configurator::Error {
                Configurator::ErrorKind::Timeout, "timeout",
                "the configurator did not answer within " + std::to_string(timeout.count()) + "ms",
                -1};
            return false;
        }

        ::close(outPipe[0]);
        ::close(errPipe[0]);
        if (!exited) {
            int waitedStatus {0};
            while (::waitpid(pid, &waitedStatus, 0) < 0) {
                if (errno != EINTR)
                    break;
            }
            status = waitedStatus;
        }
        if (readFailed) {
            error = Configurator::Error {Configurator::ErrorKind::InvalidOutput, "invalid-output",
                                         "cannot read the configurator output", -1};
            return false;
        }
        if (WIFEXITED(status))
            exitCode = WEXITSTATUS(status);
        else if (WIFSIGNALED(status))
            exitCode = 128 + WTERMSIG(status);
        else
            exitCode = 1;
        return true;
#endif
    }

#if !defined(_WIN64)
    std::mutex& cacheMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    std::map<std::pair<std::string, std::string>, Configurator::OptionDescriptor>& descriptorCache()
    {
        static std::map<std::pair<std::string, std::string>, Configurator::OptionDescriptor> cache;
        return cache;
    }
#endif
} // namespace

namespace Configurator
{
    const char* errorKindName(const ErrorKind kind)
    {
        switch (kind) {
            case ErrorKind::InvalidRequest:
                return "invalid-request";
            case ErrorKind::LaunchFailed:
                return "launch-failed";
            case ErrorKind::Timeout:
                return "timeout";
            case ErrorKind::ProcessFailed:
                return "process-failed";
            case ErrorKind::ConfigError:
                return "config-error";
            case ErrorKind::InvalidOutput:
                return "invalid-output";
        }
        return "unknown";
    }

    std::string Error::describe() const
    {
        std::string text {name()};
        if (!code.empty() && code != text)
            text += " (" + code + ")";
        if (!message.empty())
            text += ": " + message;
        if (kind == ErrorKind::ProcessFailed && exitCode >= 0)
            text += " [exit " + std::to_string(exitCode) + "]";
        return text;
    }

    bool Value::operator==(const Value& other) const
    {
        if (kind != other.kind)
            return false;
        switch (kind) {
            case ValueKind::Bool:
                return boolean == other.boolean;
            case ValueKind::String:
                return text == other.text;
            case ValueKind::Integer:
                return integer == other.integer;
            case ValueKind::Number:
                return number == other.number;
        }
        return false;
    }

    const DescriptorComponent* OptionDescriptor::findComponent(const std::string& id) const
    {
        const auto found {std::find_if(components.begin(), components.end(),
                                       [&id](const DescriptorComponent& component) {
                                           return component.id == id;
                                       })};
        return found == components.end() ? nullptr : &*found;
    }

    const DescriptorOption* OptionDescriptor::findOption(const std::string& id) const
    {
        const auto found {std::find_if(options.begin(), options.end(),
                                       [&id](const DescriptorOption& option) {
                                           return option.id == id;
                                       })};
        return found == options.end() ? nullptr : &*found;
    }

    const char* classificationName(const Classification classification)
    {
        switch (classification) {
            case Classification::Compatible:
                return "compatible";
            case Classification::Upgradable:
                return "upgradable";
            case Classification::Incompatible:
                return "incompatible";
        }
        return "unknown";
    }

    Client::Client(const std::chrono::milliseconds timeout)
        : mTimeout {timeout}
    {
    }

    void Client::clearDescriptorCache()
    {
#if !defined(_WIN64)
        std::lock_guard<std::mutex> lock {cacheMutex()};
        descriptorCache().clear();
#endif
    }

    bool parseErrorText(const std::string& text, Error& error)
    {
        error = Error {};
        return parseConfiguratorError(text, error);
    }

    bool Client::invoke(const std::string& launcherPrefix,
                        const std::vector<std::string>& arguments,
                        int& exitCode,
                        std::string& stdoutText,
                        std::string& stderrText,
                        Error& error) const
    {
        error = Error {};
        return runProcess(launcherPrefix, arguments, mTimeout, exitCode, stdoutText, stderrText,
                          error);
    }

    bool Client::options(const std::string& launcherPrefix,
                         const std::string& system,
                         OptionDescriptor& descriptor,
                         Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "options needs a launcher prefix and a system", -1};
            return false;
        }
#if !defined(_WIN64)
        {
            std::lock_guard<std::mutex> lock {cacheMutex()};
            const auto cached {descriptorCache().find({launcherPrefix, system})};
            if (cached != descriptorCache().end()) {
                descriptor = cached->second;
                return true;
            }
        }
#endif

        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix, {"options", "--system", system}, exitCode, stdoutText,
                    stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {trimEnd(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ?
                               "the configurator failed" :
                               "the configurator failed: " + diagnostics,
                           exitCode};
            return false;
        }
        OptionDescriptor parsed;
        if (!parseDescriptor(stdoutText, parsed, error))
            return false;
        if (parsed.system != system) {
            error = Error {ErrorKind::InvalidOutput, "invalid-output",
                           "options descriptor names system \"" + parsed.system +
                               "\", expected \"" + system + "\"",
                           0};
            return false;
        }
#if !defined(_WIN64)
        {
            std::lock_guard<std::mutex> lock {cacheMutex()};
            descriptorCache().emplace(std::make_pair(launcherPrefix, system), parsed);
        }
#endif
        descriptor = std::move(parsed);
        return true;
    }

    bool Client::validateFile(const std::string& launcherPrefix,
                              const std::string& system,
                              const std::string& configPath,
                              ValidationResult& result,
                              Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty() || configPath.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "validate needs a launcher prefix, a system and a config file", -1};
            return false;
        }
        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix,
                    {"validate", "--system", system, "--config", configPath}, exitCode,
                    stdoutText, stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {trimEnd(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ?
                               "the configurator validate failed" :
                               "the configurator validate failed: " + diagnostics,
                           exitCode};
            return false;
        }
        return parseValidationResult(stdoutText, system, result, error);
    }

    bool Client::validate(const std::string& launcherPrefix,
                          const std::string& system,
                          const std::string& optionSetJson,
                          ValidationResult& result,
                          Error& error) const
    {
#if !defined(_WIN64)
        TemporaryFile file;
        if (!writeTemporaryFile(optionSetJson, file, error))
            return false;
        return validateFile(launcherPrefix, system, file.path, result, error);
#else
        (void)launcherPrefix;
        (void)system;
        (void)optionSetJson;
        (void)result;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on Windows", -1};
        return false;
#endif
    }

    bool Client::migrateFile(const std::string& launcherPrefix,
                             const std::string& system,
                             const std::string& configPath,
                             std::string& migratedOptionSetJson,
                             Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty() || configPath.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "migrate needs a launcher prefix, a system and a config file", -1};
            return false;
        }
        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix,
                    {"migrate", "--system", system, "--config", configPath}, exitCode,
                    stdoutText, stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {trimEnd(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ?
                               "the configurator migrate failed" :
                               "the configurator migrate failed: " + diagnostics,
                           exitCode};
            return false;
        }
        if (!validateOptionSetDocument(stdoutText, system, error))
            return false;
        migratedOptionSetJson = stdoutText;
        return true;
    }

    bool Client::migrate(const std::string& launcherPrefix,
                         const std::string& system,
                         const std::string& optionSetJson,
                         std::string& migratedOptionSetJson,
                         Error& error) const
    {
#if !defined(_WIN64)
        TemporaryFile file;
        if (!writeTemporaryFile(optionSetJson, file, error))
            return false;
        return migrateFile(launcherPrefix, system, file.path, migratedOptionSetJson, error);
#else
        (void)launcherPrefix;
        (void)system;
        (void)optionSetJson;
        (void)migratedOptionSetJson;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on Windows", -1};
        return false;
#endif
    }
} // namespace Configurator
