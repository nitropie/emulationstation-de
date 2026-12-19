//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClient.h
//
//  Client for the nitropod protocol v2 CLI documents: options (with optional config), presets,
//  validate, repair and the error document. Every protocol response is parsed here against its
//  published nitropod.* schema id; no other module parses nitropod documents. Calls are bounded
//  by a timeout and every failure is reported as a named error.
//

#ifndef ES_APP_PROFILES_CONFIGURATOR_CLIENT_H
#define ES_APP_PROFILES_CONFIGURATOR_CLIENT_H

#include <chrono>
#include <map>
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

    // Parses a nitropod.error document written to stderr on exit 78.
    bool parseErrorText(const std::string& text, Error& error);

    enum class Classification {
        Compatible,
        Incompatible
    };

    const char* classificationName(Classification classification);

    enum class ProblemKind {
        RemovedOption,
        ValueNotAllowed,
        MissingRef,
        RuleViolated,
        SchemaTooNew,
        UnknownSchema,
        UnknownTemplate
    };

    const char* problemKindName(ProblemKind kind);

    struct ProblemFix {
        enum class Kind {
            Drop,
            Reset,
            Repoint
        };

        Kind kind {Kind::Drop};
        bool toSet {false};
        std::optional<std::string> to;
    };

    struct Problem {
        std::string path;
        ProblemKind kind {ProblemKind::RuleViolated};
        std::optional<std::string> rule;
        std::vector<std::string> paths;
        bool valueSet {false};
        std::optional<std::string> value;
        bool hasFix {false};
        ProblemFix fix;
    };

    struct ValidationResult {
        std::string system;
        std::optional<std::string> templateId;
        Classification status {Classification::Compatible};
        std::vector<Problem> problems;
    };

    // Protocol v2 fixability: schema/template versions newer than the installed configurator or
    // unknown schemas/templates are not fixable by editing and only offer deletion.
    bool validationCanRepair(const ValidationResult& validation);

    enum class RowWidget {
        Switch,
        Choice
    };

    struct RowChoice {
        std::optional<std::string> value;
        std::string label;
    };

    struct Availability {
        bool available {true};
        std::string reason;
    };

    struct RowProblem {
        ProblemKind kind {ProblemKind::RuleViolated};
        std::string message;
        std::optional<std::string> rule;
        std::vector<std::string> paths;
        bool hasFix {false};
        ProblemFix fix;
    };

    struct OptionsRow {
        std::string path;
        RowWidget widget {RowWidget::Choice};
        std::string label;
        std::optional<std::string> group;
        std::string on;
        std::string off;
        std::vector<RowChoice> choices;
        std::optional<std::string> value;
        bool explicitValue {false};
        std::optional<std::string> defaultValue;
        Availability availability;
        std::vector<RowProblem> problems;
    };

    struct TemplateInfo {
        std::string id;
        std::string label;
    };

    struct OptionsDocument {
        std::string system;
        std::string templateId;
        std::vector<TemplateInfo> templates;
        std::vector<OptionsRow> rows;

        const OptionsRow* findRow(const std::string& path) const;
    };

    enum class PresetOrigin {
        Device,
        User
    };

    struct Preset {
        std::string uuid;
        std::string name;
        PresetOrigin origin {PresetOrigin::Device};
        std::vector<std::string> aliases;
        std::string templateId;
        std::map<std::string, std::optional<std::string>> selection;
    };

    struct PresetsDocument {
        std::string system;
        std::vector<Preset> presets;
        std::string systemDefault;

        const Preset* findPreset(const std::string& uuid) const;
    };

    // Parses one nitropod.preset document. Used for stored preset JSON so only this module
    // understands the document shape.
    bool parsePresetText(const std::string& text, Preset& preset, Error& error);

    bool renamePresetText(const std::string& text,
                          const std::string& name,
                          std::string& renamedText,
                          Error& error);

    // Compact nitropod.preset JSON for a preset (selection ordered by path).
    std::string serializePreset(const Preset& preset);

    class Client
    {
    public:
        explicit Client(std::chrono::milliseconds timeout = std::chrono::milliseconds {5000});

        // Runs `options --system <system>` and returns the parsed document.
        bool options(const std::string& launcherPrefix,
                     const std::string& system,
                     OptionsDocument& document,
                     Error& error) const;

        // Runs `options --system <system> --config <file>` and returns the parsed document.
        bool optionsFile(const std::string& launcherPrefix,
                         const std::string& system,
                         const std::string& configPath,
                         OptionsDocument& document,
                         Error& error) const;
        // Runs `options` with a sparse preset document written to a temporary file.
        bool optionsWithConfig(const std::string& launcherPrefix,
                               const std::string& system,
                               const std::string& presetJson,
                               OptionsDocument& document,
                               Error& error) const;

        // Runs `presets --system <system>` and returns the device presets and systemDefault.
        bool presets(const std::string& launcherPrefix,
                     const std::string& system,
                     PresetsDocument& document,
                     Error& error) const;

        // Runs `validate --system <system> --config <file>` and returns status and problems.
        bool validateFile(const std::string& launcherPrefix,
                          const std::string& system,
                          const std::string& configPath,
                          ValidationResult& result,
                          Error& error) const;
        bool validate(const std::string& launcherPrefix,
                      const std::string& system,
                      const std::string& presetJson,
                      ValidationResult& result,
                      Error& error) const;

        // Runs `repair --system <system> --config <file>` and returns the repaired preset.
        bool repairFile(const std::string& launcherPrefix,
                        const std::string& system,
                        const std::string& configPath,
                        Preset& repaired,
                        Error& error) const;
        bool repair(const std::string& launcherPrefix,
                    const std::string& system,
                    const std::string& presetJson,
                    Preset& repaired,
                    Error& error) const;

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
