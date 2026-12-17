//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClient.cpp
//

#include "profiles/ConfiguratorClient.h"

#include "profiles/ProfileJson.h"
#include "profiles/TemporaryFile.h"
#include "utils/StringUtil.h"

#include "rapidjson/document.h"
#include "rapidjson/error/en.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
#define ES_CONFIGURATOR_POSIX_PROCESS 1
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
    constexpr std::size_t sMaxCapturedOutput {4U * 1024U * 1024U};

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
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate))
            return failParse(error, label + " returned a duplicate JSON key \"" + duplicate + "\"");
        return true;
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
        if (!ProfileJson::onlyAllowedKeys(document,
                                          {"schema", "version", "system", "components", "options"},
                                          parseError, "options descriptor"))
            return failParse(error, parseError);

        Configurator::OptionDescriptor parsed;
        if (!ProfileJson::readStringMember(document, "schema", parsed.schema, parseError,
                                           "options descriptor"))
            return failParse(error, parseError);
        if (parsed.schema != "nitropie.configurator.options") {
            return failParse(error, "options descriptor has an unsupported schema");
        }
        if (!ProfileJson::readIntMember(document, "version", parsed.version, parseError,
                                        "options descriptor", 1))
            return failParse(error, parseError);
        if (parsed.version != 1)
            return failParse(error, "options descriptor has an unsupported version");
        if (!ProfileJson::readStringMember(document, "system", parsed.system, parseError,
                                           "options descriptor"))
            return failParse(error, parseError);

        const rapidjson::Value* components {nullptr};
        if (!ProfileJson::requireMember(document, "components", components, parseError,
                                        "options descriptor"))
            return failParse(error, parseError);
        if (!components->IsArray() || components->Empty())
            return failParse(error, "options descriptor has no components");
        for (const rapidjson::Value& component : components->GetArray()) {
            if (!component.IsObject())
                return failParse(error, "descriptor component is not an object");
            if (!ProfileJson::onlyAllowedKeys(component, {"id", "version"}, parseError,
                                              "descriptor component"))
                return failParse(error, parseError);
            Configurator::DescriptorComponent entry;
            if (!ProfileJson::readStringMember(component, "id", entry.id, parseError,
                                               "descriptor component") ||
                !ProfileJson::readIntMember(component, "version", entry.version, parseError,
                                            "descriptor component", 1))
                return failParse(error, parseError);
            if (parsed.findComponent(entry.id) != nullptr)
                return failParse(error, "options descriptor has duplicate component \"" +
                                            entry.id + "\"");
            parsed.components.push_back(std::move(entry));
        }

        const rapidjson::Value* options {nullptr};
        if (!ProfileJson::requireMember(document, "options", options, parseError,
                                        "options descriptor"))
            return failParse(error, parseError);
        if (!options->IsArray())
            return failParse(error, "options descriptor has no options array");
        for (const rapidjson::Value& option : options->GetArray()) {
            if (!option.IsObject())
                return failParse(error, "descriptor option is not an object");
            if (!ProfileJson::onlyAllowedKeys(option,
                                              {"id", "component", "type", "label", "default",
                                               "values", "visibleWhen", "availability"},
                                              parseError, "descriptor option"))
                return failParse(error, parseError);
            Configurator::DescriptorOption entry;
            if (!ProfileJson::readStringMember(option, "id", entry.id, parseError,
                                               "descriptor option") ||
                !ProfileJson::readStringMember(option, "component", entry.component, parseError,
                                               "descriptor option") ||
                !ProfileJson::readStringMember(option, "label", entry.label, parseError,
                                               "descriptor option"))
                return failParse(error, parseError);
            if (parsed.findComponent(entry.component) == nullptr)
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" names an unknown component");
            if (parsed.findOption(entry.id) != nullptr)
                return failParse(error, "options descriptor has duplicate option \"" + entry.id +
                                            "\"");

            std::string typeText;
            if (!ProfileJson::readStringMember(option, "type", typeText, parseError,
                                               "descriptor option"))
                return failParse(error, parseError);
            if (typeText == "bool")
                entry.type = Configurator::OptionType::Bool;
            else if (typeText == "enum")
                entry.type = Configurator::OptionType::Enum;
            else
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" has an unknown type");

            const rapidjson::Value* defaultValue {nullptr};
            if (!ProfileJson::requireMember(option, "default", defaultValue, parseError,
                                            "descriptor option"))
                return failParse(error, parseError);
            if (!ProfileJson::parseValue(*defaultValue, entry.defaultValue))
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" has an invalid default");

            const auto valuesMember {option.FindMember("values")};
            if (valuesMember != option.MemberEnd()) {
                const rapidjson::Value& values {valuesMember->value};
                if (!values.IsArray())
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" has a non-array values field");
                std::set<std::string> seenValues;
                for (const rapidjson::Value& value : values.GetArray()) {
                    if (!value.IsString() || value.GetStringLength() == 0)
                        return failParse(error, "descriptor option \"" + entry.id +
                                                    "\" has an invalid enum value");
                    std::string valueText {value.GetString(), value.GetStringLength()};
                    if (!seenValues.insert(valueText).second)
                        return failParse(error, "descriptor option \"" + entry.id +
                                                    "\" has a duplicate enum value");
                    entry.values.push_back(std::move(valueText));
                }
            }
            if (entry.type == Configurator::OptionType::Bool) {
                if (!entry.values.empty())
                    return failParse(error, "bool descriptor option \"" + entry.id +
                                                "\" has enum values");
                if (entry.defaultValue.kind != Configurator::ValueKind::Bool)
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" has a non-boolean default");
            }
            else {
                if (entry.values.empty())
                    return failParse(error, "enum descriptor option \"" + entry.id +
                                                "\" has no values");
                if (entry.defaultValue.kind != Configurator::ValueKind::String ||
                    std::find(entry.values.begin(), entry.values.end(),
                              entry.defaultValue.text) == entry.values.end())
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" has a default outside its values");
            }

            const rapidjson::Value* visibleWhen {nullptr};
            if (!ProfileJson::requireMember(option, "visibleWhen", visibleWhen, parseError,
                                            "descriptor option"))
                return failParse(error, parseError);
            if (!visibleWhen->IsNull()) {
                if (!ProfileJson::onlyAllowedKeys(*visibleWhen, {"option", "value"}, parseError,
                                                  "visibleWhen"))
                    return failParse(error, parseError);
                Configurator::VisibleWhen condition;
                if (!ProfileJson::readStringMember(*visibleWhen, "option", condition.option,
                                                   parseError, "visibleWhen")) {
                    return failParse(error, parseError);
                }
                const rapidjson::Value* conditionValue {nullptr};
                if (!ProfileJson::requireMember(*visibleWhen, "value", conditionValue, parseError,
                                                "visibleWhen"))
                    return failParse(error, parseError);
                if (!ProfileJson::parseValue(*conditionValue, condition.value))
                    return failParse(error, "visibleWhen has an invalid value");
                entry.visibleWhen = std::move(condition);
            }

            const rapidjson::Value* availability {nullptr};
            if (!ProfileJson::requireMember(option, "availability", availability, parseError,
                                            "descriptor option"))
                return failParse(error, parseError);
            if (!ProfileJson::onlyAllowedKeys(*availability, {"available", "reason"}, parseError,
                                              "availability"))
                return failParse(error, parseError);
            if (!ProfileJson::readBoolMember(*availability, "available",
                                             entry.availability.available, parseError,
                                             "availability"))
                return failParse(error, parseError);
            const rapidjson::Value* reason {nullptr};
            if (!ProfileJson::requireMember(*availability, "reason", reason, parseError,
                                            "availability"))
                return failParse(error, parseError);
            if (!reason->IsNull()) {
                if (!reason->IsString())
                    return failParse(error, "availability has a non-string reason");
                entry.availability.reason = std::string {reason->GetString(),
                                                         reason->GetStringLength()};
            }

            parsed.options.push_back(std::move(entry));
        }

        for (const Configurator::DescriptorOption& entry : parsed.options) {
            if (!entry.visibleWhen.has_value())
                continue;
            const Configurator::DescriptorOption* controlling {
                parsed.findOption(entry.visibleWhen->option)};
            if (controlling == nullptr)
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" visibleWhen references an unknown option");
            if (controlling->id == entry.id)
                return failParse(error, "descriptor option \"" + entry.id +
                                            "\" visibleWhen references itself");
            if (controlling->type == Configurator::OptionType::Bool) {
                if (entry.visibleWhen->value.kind != Configurator::ValueKind::Bool)
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" visibleWhen has the wrong value type");
            }
            else {
                if (entry.visibleWhen->value.kind != Configurator::ValueKind::String ||
                    std::find(controlling->values.begin(), controlling->values.end(),
                              entry.visibleWhen->value.text) == controlling->values.end())
                    return failParse(error, "descriptor option \"" + entry.id +
                                                "\" visibleWhen has the wrong value type");
            }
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
        if (!ProfileJson::onlyAllowedKeys(document,
                                          {"schema", "version", "system", "status", "components"},
                                          parseError, "validate result"))
            return failParse(error, parseError);

        Configurator::ValidationResult parsed;
        if (!ProfileJson::readStringMember(document, "schema", parsed.schema, parseError,
                                           "validate result"))
            return failParse(error, parseError);
        if (parsed.schema != "nitropie.configurator.validate-result")
            return failParse(error, "validate result has an unsupported schema");
        if (!ProfileJson::readIntMember(document, "version", parsed.version, parseError,
                                        "validate result", 1))
            return failParse(error, parseError);
        if (parsed.version != 1)
            return failParse(error, "validate result has an unsupported version");
        if (!ProfileJson::readStringMember(document, "system", parsed.system, parseError,
                                           "validate result"))
            return failParse(error, parseError);
        if (parsed.system != expectedSystem)
            return failParse(error, "validate result names system \"" + parsed.system +
                                        "\", expected \"" + expectedSystem + "\"");

        std::string statusText;
        if (!ProfileJson::readStringMember(document, "status", statusText, parseError,
                                           "validate result"))
            return failParse(error, parseError);
        if (!parseClassification(statusText, parsed.status))
            return failParse(error, "validate result has an invalid status");

        const rapidjson::Value* components {nullptr};
        if (!ProfileJson::requireMember(document, "components", components, parseError,
                                        "validate result"))
            return failParse(error, parseError);
        if (!components->IsArray() || components->Empty())
            return failParse(error, "validate result has no components");
        std::set<std::string> componentIds;
        for (const rapidjson::Value& component : components->GetArray()) {
            if (!component.IsObject())
                return failParse(error, "validate component is not an object");
            if (!ProfileJson::onlyAllowedKeys(component,
                                              {"id", "version", "status", "targetVersion",
                                               "reason"},
                                              parseError, "validate component"))
                return failParse(error, parseError);
            Configurator::ComponentClassification entry;
            if (!ProfileJson::readStringMember(component, "id", entry.id, parseError,
                                               "validate component") ||
                !ProfileJson::readIntMember(component, "version", entry.version, parseError,
                                            "validate component", 1))
                return failParse(error, parseError);
            if (!componentIds.insert(entry.id).second)
                return failParse(error, "validate result has duplicate component \"" + entry.id +
                                            "\"");
            std::string componentStatus;
            if (!ProfileJson::readStringMember(component, "status", componentStatus, parseError,
                                               "validate component"))
                return failParse(error, parseError);
            if (!parseClassification(componentStatus, entry.status))
                return failParse(error, "validate component has an invalid status");
            const rapidjson::Value* targetVersion {nullptr};
            if (!ProfileJson::requireMember(component, "targetVersion", targetVersion, parseError,
                                            "validate component"))
                return failParse(error, parseError);
            if (!targetVersion->IsNull()) {
                if (!targetVersion->IsInt() || targetVersion->GetInt() < 1)
                    return failParse(error, "validate component has an invalid targetVersion");
                entry.targetVersion = targetVersion->GetInt();
            }
            const rapidjson::Value* reason {nullptr};
            if (!ProfileJson::requireMember(component, "reason", reason, parseError,
                                            "validate component"))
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
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate))
            return false;

        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(document, {"schema", "version", "code", "message"},
                                          parseError, "configurator error"))
            return false;
        std::string schema;
        std::string code;
        std::string message;
        int version {0};
        if (!ProfileJson::readStringMember(document, "schema", schema, parseError,
                                           "configurator error") ||
            schema != "nitropie.configurator.error" ||
            !ProfileJson::readIntMember(document, "version", version, parseError,
                                        "configurator error", 1) ||
            version != 1 ||
            !ProfileJson::readStringMember(document, "code", code, parseError,
                                           "configurator error") ||
            !ProfileJson::readStringMember(document, "message", message, parseError,
                                           "configurator error")) {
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
        if (!ProfileJson::validateOptionSet(document, expectedSystem, parseError,
                                            "migrate output"))
            return failParse(error, parseError);
        return true;
    }

#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
    std::string temporaryDirectory()
    {
        std::error_code ec;
        const std::filesystem::path directory {std::filesystem::temp_directory_path(ec)};
        if (!ec && !directory.empty())
            return directory.string();
        const char* runtime {std::getenv("XDG_RUNTIME_DIR")};
        if (runtime != nullptr && *runtime != '\0')
            return runtime;
        return ".";
    }

    bool writeTemporaryFile(const std::string& contents,
                            ProfileTempFile::TemporaryFile& file,
                            Configurator::Error& error)
    {
        std::string message;
        if (!file.write(temporaryDirectory(), "es-de-configurator-", contents,
                        "a temporary option-set file", message)) {
            error = Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                         message, -1};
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
#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
        if (timeout.count() <= 0) {
            error = Configurator::Error {Configurator::ErrorKind::Timeout, "timeout",
                                         "the configurator timeout must be positive", -1};
            return false;
        }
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
        const auto closePipe = [](int pipe[2]) {
            if (pipe[0] >= 0)
                ::close(pipe[0]);
            if (pipe[1] >= 0)
                ::close(pipe[1]);
            pipe[0] = -1;
            pipe[1] = -1;
        };
        const auto setCloseOnExec = [](const int fd) {
            const int flags {::fcntl(fd, F_GETFD, 0)};
            return flags >= 0 && ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
        };
        int pipeErrno {0};
        bool pipeFailed {false};
        if (::pipe(outPipe) != 0) {
            pipeErrno = errno;
            pipeFailed = true;
        }
        else if (!setCloseOnExec(outPipe[0]) || !setCloseOnExec(outPipe[1])) {
            pipeErrno = errno;
            pipeFailed = true;
        }
        else if (::pipe(errPipe) != 0) {
            pipeErrno = errno;
            pipeFailed = true;
        }
        else if (!setCloseOnExec(errPipe[0]) || !setCloseOnExec(errPipe[1])) {
            pipeErrno = errno;
            pipeFailed = true;
        }
        if (pipeFailed) {
            closePipe(outPipe);
            closePipe(errPipe);
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot create configurator output pipes: " + std::string {std::strerror(pipeErrno)},
                -1};
            return false;
        }

        const pid_t pid {::fork()};
        if (pid < 0) {
            const int savedErrno {errno};
            closePipe(outPipe);
            closePipe(errPipe);
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot start the configurator: " + std::string {std::strerror(savedErrno)}, -1};
            return false;
        }
        if (pid == 0) {
            ::setpgid(0, 0);
            const int nullFd {::open("/dev/null", O_RDONLY)};
            if (nullFd >= 0) {
                if (nullFd != STDIN_FILENO && ::dup2(nullFd, STDIN_FILENO) < 0)
                    ::_exit(127);
                if (nullFd > STDERR_FILENO)
                    ::close(nullFd);
            }
            if (::dup2(outPipe[1], STDOUT_FILENO) < 0)
                ::_exit(127);
            if (::dup2(errPipe[1], STDERR_FILENO) < 0)
                ::_exit(127);
            ::fcntl(STDIN_FILENO, F_SETFD, 0);
            ::fcntl(STDOUT_FILENO, F_SETFD, 0);
            ::fcntl(STDERR_FILENO, F_SETFD, 0);
            const int pipeFds[] {outPipe[0], outPipe[1], errPipe[0], errPipe[1]};
            for (const int fd : pipeFds) {
                if (fd > STDERR_FILENO)
                    ::close(fd);
            }
            ::execv("/bin/sh", argv.data());
            ::_exit(127);
        }

        ::setpgid(pid, pid);
        ::close(outPipe[1]);
        outPipe[1] = -1;
        ::close(errPipe[1]);
        errPipe[1] = -1;
        for (const int fd : {outPipe[0], errPipe[0]}) {
            const int flags {::fcntl(fd, F_GETFL, 0)};
            if (flags >= 0)
                ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }

        const auto start {std::chrono::steady_clock::now()};
        bool outClosed {false};
        bool errClosed {false};
        bool readFailed {false};
        bool exited {false};
        bool timedOut {false};
        bool waitFailed {false};
        bool pollFailed {false};
        int status {0};
        int waitErrno {0};
        int pollErrno {0};

        while (!(outClosed && errClosed && exited)) {
            if (std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start) >= timeout) {
                timedOut = true;
                break;
            }
            if (!exited) {
                const pid_t waited {::waitpid(pid, &status, WNOHANG)};
                if (waited == pid) {
                    exited = true;
                }
                else if (waited < 0 && errno != EINTR) {
                    waitFailed = true;
                    waitErrno = errno;
                    break;
                }
            }

            const auto elapsed {std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start)};
            const auto remaining {timeout - elapsed};
            const long long remainingCount {remaining.count()};
            const int waitMs {remainingCount <= 0 ?
                                  0 :
                                  (remainingCount > 50 ? 50 :
                                                         static_cast<int>(remainingCount))};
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
                    pollFailed = true;
                    pollErrno = errno;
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
            if (readFailed)
                break;
        }

        if (timedOut || pollFailed || readFailed) {
            if (!exited) {
                ::kill(-pid, SIGKILL);
                ::kill(pid, SIGKILL);
                reapAfterFailure(pid);
                exited = true;
            }
            else if (!outClosed || !errClosed) {
                // The child was already reaped; stop surviving descendants that still hold the
                // pipes without signalling or waiting for the reaped PID.
                ::kill(-pid, SIGKILL);
            }
        }
        ::close(outPipe[0]);
        ::close(errPipe[0]);
        if (timedOut) {
            error = Configurator::Error {
                Configurator::ErrorKind::Timeout, "timeout",
                "the configurator did not answer within " + std::to_string(timeout.count()) + "ms",
                -1};
            return false;
        }
        if (waitFailed) {
            error = Configurator::Error {
                Configurator::ErrorKind::LaunchFailed, "launch-failed",
                "cannot wait for the configurator: " + std::string {std::strerror(waitErrno)}, -1};
            return false;
        }
        if (pollFailed) {
            error = Configurator::Error {
                Configurator::ErrorKind::InvalidOutput, "invalid-output",
                "cannot poll the configurator output: " + std::string {std::strerror(pollErrno)},
                -1};
            return false;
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
#else
        (void)arguments;
        (void)timeout;
        error = Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                     "the configurator client is not available on this platform",
                                     -1};
        return false;
#endif
    }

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
        std::lock_guard<std::mutex> lock {cacheMutex()};
        descriptorCache().clear();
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
        {
            std::lock_guard<std::mutex> lock {cacheMutex()};
            const auto cached {descriptorCache().find({launcherPrefix, system})};
            if (cached != descriptorCache().end()) {
                descriptor = cached->second;
                return true;
            }
        }

        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix, {"options", "--system", system}, exitCode, stdoutText,
                    stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {Utils::String::trim(stderrText)};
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
        {
            std::lock_guard<std::mutex> lock {cacheMutex()};
            descriptorCache().emplace(std::make_pair(launcherPrefix, system), parsed);
        }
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
            const std::string diagnostics {Utils::String::trim(stderrText)};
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
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "validate needs a launcher prefix and a system", -1};
            return false;
        }
#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
        ProfileTempFile::TemporaryFile file;
        if (!writeTemporaryFile(optionSetJson, file, error))
            return false;
        return validateFile(launcherPrefix, system, file.path(), result, error);
#else
        (void)optionSetJson;
        (void)result;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on this platform", -1};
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
            const std::string diagnostics {Utils::String::trim(stderrText)};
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
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "migrate needs a launcher prefix and a system", -1};
            return false;
        }
#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
        ProfileTempFile::TemporaryFile file;
        if (!writeTemporaryFile(optionSetJson, file, error))
            return false;
        return migrateFile(launcherPrefix, system, file.path(), migratedOptionSetJson, error);
#else
        (void)optionSetJson;
        (void)migratedOptionSetJson;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on this platform", -1};
        return false;
#endif
    }
} // namespace Configurator
