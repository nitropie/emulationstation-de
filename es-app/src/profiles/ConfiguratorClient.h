//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClient.h
//
//  Client for the launch-preset configurator CLI protocol (options, validate and migrate).
//  Every invocation is bounded by a timeout, protocol documents are parsed into the restricted
//  descriptor and validation types, and every failure is reported as a named error. Option
//  descriptors are cached for the process lifetime per (launcher, system).
//

#ifndef ES_APP_PROFILES_CONFIGURATOR_CLIENT_H
#define ES_APP_PROFILES_CONFIGURATOR_CLIENT_H

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace Configurator
{
    enum class ErrorKind {
        InvalidRequest,
        LaunchFailed,
        Timeout,
        ProcessFailed,
        ConfigError,
        InvalidOutput
    };

    const char* errorKindName(ErrorKind kind);

    struct Error {
        ErrorKind kind {ErrorKind::InvalidRequest};
        // The configurator's documented error code for ConfigError; otherwise the named kind.
        std::string code;
        std::string message;
        int exitCode {-1};

        std::string name() const { return errorKindName(kind); }
        std::string describe() const;
    };

    // Parses a configurator error document written to stderr on exit 78.
    bool parseErrorText(const std::string& text, Error& error);

    enum class ValueKind {
        Bool,
        String,
        Integer,
        Number
    };

    struct Value {
        ValueKind kind {ValueKind::Bool};
        bool boolean {false};
        std::string text;
        long long integer {0};
        double number {0.0};

        bool operator==(const Value& other) const;
        bool operator!=(const Value& other) const { return !(*this == other); }
    };

    struct VisibleWhen {
        std::string option;
        Value value;
    };

    struct Availability {
        bool available {true};
        std::string reason;
    };

    enum class OptionType {
        Bool,
        Enum
    };

    struct DescriptorComponent {
        std::string id;
        int version {0};
    };

    struct DescriptorOption {
        std::string id;
        std::string component;
        OptionType type {OptionType::Bool};
        std::string label;
        Value defaultValue;
        std::vector<std::string> values;
        std::optional<VisibleWhen> visibleWhen;
        Availability availability;
    };

    struct OptionDescriptor {
        std::string schema;
        int version {0};
        std::string system;
        std::vector<DescriptorComponent> components;
        std::vector<DescriptorOption> options;

        const DescriptorComponent* findComponent(const std::string& id) const;
        const DescriptorOption* findOption(const std::string& id) const;
    };

    enum class Classification {
        Compatible,
        Upgradable,
        Incompatible
    };

    const char* classificationName(Classification classification);

    struct ComponentClassification {
        std::string id;
        int version {0};
        Classification status {Classification::Compatible};
        std::optional<int> targetVersion;
        std::optional<std::string> reason;
    };

    struct ValidationResult {
        std::string schema;
        int version {0};
        std::string system;
        Classification status {Classification::Compatible};
        std::vector<ComponentClassification> components;
    };

    class Client
    {
    public:
        explicit Client(std::chrono::milliseconds timeout = std::chrono::milliseconds {5000});

        // Runs `options --system <system>` and returns the parsed descriptor. The descriptor is
        // cached for the process lifetime under the exact launcher prefix and system pair.
        bool options(const std::string& launcherPrefix,
                     const std::string& system,
                     OptionDescriptor& descriptor,
                     Error& error) const;

        // Runs `validate --system <system> --config <file>`. The option set is written to a
        // private temporary file for the duration of the call.
        bool validate(const std::string& launcherPrefix,
                      const std::string& system,
                      const std::string& optionSetJson,
                      ValidationResult& result,
                      Error& error) const;
        bool validateFile(const std::string& launcherPrefix,
                          const std::string& system,
                          const std::string& configPath,
                          ValidationResult& result,
                          Error& error) const;

        // Runs `migrate --system <system> --config <file>` and returns the validated option-set
        // document printed on stdout. The input file is never modified.
        bool migrate(const std::string& launcherPrefix,
                     const std::string& system,
                     const std::string& optionSetJson,
                     std::string& migratedOptionSetJson,
                     Error& error) const;
        bool migrateFile(const std::string& launcherPrefix,
                         const std::string& system,
                         const std::string& configPath,
                         std::string& migratedOptionSetJson,
                         Error& error) const;

        // Clears the process-wide descriptor cache. Picker/editor opens call this so runtime
        // launcher availability is not stale for the lifetime of the process.
        static void clearDescriptorCache();

    private:
        bool invoke(const std::string& launcherPrefix,
                    const std::vector<std::string>& arguments,
                    int& exitCode,
                    std::string& stdoutText,
                    std::string& stderrText,
                    Error& error) const;

        std::chrono::milliseconds mTimeout;
    };
} // namespace Configurator

#endif // ES_APP_PROFILES_CONFIGURATOR_CLIENT_H
