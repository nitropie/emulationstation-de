//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClient.cpp
//
//  Subprocess client and nitropod protocol v2 document parsing: options, presets, validate,
//  repair and the nitropod.error document.
//

#include "profiles/ConfiguratorClient.h"

#include "profiles/ProfileJson.h"
#include "profiles/TemporaryFile.h"
#include "utils/StringUtil.h"

#include "rapidjson/document.h"
#include "rapidjson/error/en.h"
#include "rapidjson/memorystream.h"
#include "rapidjson/reader.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <filesystem>
#include <limits>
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

    bool parseProblemKind(const std::string& text, Configurator::ProblemKind& kind)
    {
        if (text == "removed-option")
            kind = Configurator::ProblemKind::RemovedOption;
        else if (text == "value-not-allowed")
            kind = Configurator::ProblemKind::ValueNotAllowed;
        else if (text == "missing-ref")
            kind = Configurator::ProblemKind::MissingRef;
        else if (text == "rule-violated")
            kind = Configurator::ProblemKind::RuleViolated;
        else if (text == "schema-too-new")
            kind = Configurator::ProblemKind::SchemaTooNew;
        else if (text == "unknown-schema")
            kind = Configurator::ProblemKind::UnknownSchema;
        else if (text == "unknown-template")
            kind = Configurator::ProblemKind::UnknownTemplate;
        else
            return false;
        return true;
    }

    bool parseFix(const rapidjson::Value& value,
                  Configurator::ProblemFix& fix,
                  Configurator::Error& error,
                  const std::string& context)
    {
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(value, {"kind", "to"}, parseError, context))
            return failParse(error, parseError);
        std::string kindText;
        if (!ProfileJson::readStringMember(value, "kind", kindText, parseError, context))
            return failParse(error, parseError);
        if (kindText == "drop")
            fix.kind = Configurator::ProblemFix::Kind::Drop;
        else if (kindText == "reset")
            fix.kind = Configurator::ProblemFix::Kind::Reset;
        else if (kindText == "repoint")
            fix.kind = Configurator::ProblemFix::Kind::Repoint;
        else
            return failParse(error, context + " has an invalid \"kind\"");

        const auto to {value.FindMember("to")};
        if (to != value.MemberEnd()) {
            fix.toSet = true;
            if (!to->value.IsNull()) {
                if (!to->value.IsString())
                    return failParse(error, context + " has a non-string \"to\"");
                fix.to = std::string {to->value.GetString(), to->value.GetStringLength()};
                if (fix.to->empty())
                    return failParse(error, context + " has an empty \"to\"");
            }
        }
        return true;
    }

    bool readNonEmptyStringArray(const rapidjson::Value& object,
                                 const char* key,
                                 const bool required,
                                 std::vector<std::string>& values,
                                 Configurator::Error& error,
                                 const std::string& context)
    {
        const auto member {object.FindMember(key)};
        if (member == object.MemberEnd()) {
            if (required)
                return failParse(error, context + " is missing \"" + key + "\"");
            return true;
        }
        const rapidjson::Value& array {member->value};
        if (!array.IsArray())
            return failParse(error, context + " has a non-array \"" + key + "\"");
        if (required && array.Empty())
            return failParse(error, context + " has an empty \"" + key + "\"");
        for (const rapidjson::Value& item : array.GetArray()) {
            if (!item.IsString() || item.GetStringLength() == 0)
                return failParse(error, context + " has an invalid \"" + key + "\" entry");
            values.emplace_back(item.GetString(), item.GetStringLength());
        }
        return true;
    }

    bool readNullableString(const rapidjson::Value& object,
                            const char* key,
                            const bool required,
                            bool& present,
                            std::optional<std::string>& value,
                            Configurator::Error& error,
                            const std::string& context,
                            const bool nonEmptyIfString)
    {
        const auto member {object.FindMember(key)};
        if (member == object.MemberEnd()) {
            present = false;
            if (required)
                return failParse(error, context + " is missing \"" + key + "\"");
            return true;
        }
        present = true;
        if (member->value.IsNull()) {
            value.reset();
            return true;
        }
        if (!member->value.IsString())
            return failParse(error, context + " has an invalid \"" + key + "\"");
        std::string text {member->value.GetString(), member->value.GetStringLength()};
        if (nonEmptyIfString && text.empty())
            return failParse(error, context + " has an empty \"" + key + "\"");
        value = std::move(text);
        return true;
    }

    bool parseValidationProblem(const rapidjson::Value& value,
                                Configurator::Problem& problem,
                                Configurator::Error& error)
    {
        const std::string context {"validate problem"};
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(value, {"path", "kind", "rule", "paths", "value", "fix"},
                                          parseError, context))
            return failParse(error, parseError);
        if (!ProfileJson::readStringMember(value, "path", problem.path, parseError, context))
            return failParse(error, parseError);
        std::string kindText;
        if (!ProfileJson::readStringMember(value, "kind", kindText, parseError, context))
            return failParse(error, parseError);
        if (!parseProblemKind(kindText, problem.kind))
            return failParse(error, "validate problem has an invalid \"kind\"");
        const auto rule {value.FindMember("rule")};
        if (rule != value.MemberEnd()) {
            if (!rule->value.IsString() || rule->value.GetStringLength() == 0)
                return failParse(error, "validate problem has an invalid \"rule\"");
            problem.rule = std::string {rule->value.GetString(), rule->value.GetStringLength()};
        }
        if (!readNonEmptyStringArray(value, "paths", false, problem.paths, error, context))
            return false;
        if (!readNullableString(value, "value", false, problem.valueSet, problem.value, error,
                                context, false))
            return false;
        const auto fix {value.FindMember("fix")};
        if (fix != value.MemberEnd()) {
            problem.hasFix = true;
            if (!parseFix(fix->value, problem.fix, error, "validate problem fix"))
                return false;
        }
        return true;
    }

    bool parseRowProblem(const rapidjson::Value& value,
                         Configurator::RowProblem& problem,
                         Configurator::Error& error)
    {
        const std::string context {"row problem"};
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(value, {"kind", "message", "rule", "paths", "fix"},
                                          parseError, context))
            return failParse(error, parseError);
        std::string kindText;
        if (!ProfileJson::readStringMember(value, "kind", kindText, parseError, context))
            return failParse(error, parseError);
        if (!parseProblemKind(kindText, problem.kind))
            return failParse(error, "row problem has an invalid \"kind\"");
        if (!ProfileJson::readStringMember(value, "message", problem.message, parseError, context))
            return failParse(error, parseError);
        const auto rule {value.FindMember("rule")};
        if (rule != value.MemberEnd()) {
            if (!rule->value.IsString() || rule->value.GetStringLength() == 0)
                return failParse(error, "row problem has an invalid \"rule\"");
            problem.rule = std::string {rule->value.GetString(), rule->value.GetStringLength()};
        }
        if (!readNonEmptyStringArray(value, "paths", false, problem.paths, error, context))
            return false;
        const auto fix {value.FindMember("fix")};
        if (fix != value.MemberEnd()) {
            problem.hasFix = true;
            if (!parseFix(fix->value, problem.fix, error, "row problem fix"))
                return false;
        }
        return true;
    }

    bool parseAvailability(const rapidjson::Value& value,
                           Configurator::Availability& availability,
                           Configurator::Error& error)
    {
        const std::string context {"row availability"};
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(value, {"available", "reason"}, parseError, context))
            return failParse(error, parseError);
        if (!ProfileJson::readBoolMember(value, "available", availability.available, parseError,
                                         context))
            return failParse(error, parseError);
        const auto reason {value.FindMember("reason")};
        if (reason != value.MemberEnd()) {
            if (!reason->value.IsString() || reason->value.GetStringLength() == 0)
                return failParse(error, context + " has an invalid \"reason\"");
            availability.reason =
                std::string {reason->value.GetString(), reason->value.GetStringLength()};
        }
        return true;
    }

    bool parseRowChoice(const rapidjson::Value& value,
                        Configurator::RowChoice& choice,
                        Configurator::Error& error)
    {
        const std::string context {"row choice"};
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(value, {"value", "label"}, parseError, context))
            return failParse(error, parseError);
        bool valuePresent {false};
        if (!readNullableString(value, "value", true, valuePresent, choice.value, error, context,
                                false))
            return false;
        if (!ProfileJson::readStringMember(value, "label", choice.label, parseError, context))
            return failParse(error, parseError);
        return true;
    }

    bool parseOptionsRow(const rapidjson::Value& value,
                         Configurator::OptionsRow& row,
                         Configurator::Error& error)
    {
        if (!value.IsObject())
            return failParse(error, "options row is not an object");
        const auto widgetMember {value.FindMember("widget")};
        if (widgetMember == value.MemberEnd() || !widgetMember->value.IsString())
            return failParse(error, "options row has no string \"widget\"");
        const std::string widgetText {widgetMember->value.GetString(),
                                      widgetMember->value.GetStringLength()};
        const bool isSwitch {widgetText == "switch"};
        const bool isChoice {widgetText == "choice"};
        if (!isSwitch && !isChoice)
            return failParse(error, "options row has an invalid \"widget\"");
        row.widget = isSwitch ? Configurator::RowWidget::Switch : Configurator::RowWidget::Choice;

        const std::string context {"options row"};
        std::string parseError;
        if (isSwitch) {
            if (!ProfileJson::onlyAllowedKeys(value,
                                              {"path", "widget", "label", "group", "on", "off",
                                               "value", "explicit", "default", "availability",
                                               "problems"},
                                              parseError, context))
                return failParse(error, parseError);
        }
        else if (!ProfileJson::onlyAllowedKeys(value,
                                               {"path", "widget", "label", "group", "choices",
                                                "value", "explicit", "default", "availability",
                                                "problems"},
                                               parseError, context)) {
            return failParse(error, parseError);
        }
        if (!ProfileJson::readStringMember(value, "path", row.path, parseError, context) ||
            !ProfileJson::readStringMember(value, "label", row.label, parseError, context))
            return failParse(error, parseError);
        const auto group {value.FindMember("group")};
        if (group != value.MemberEnd()) {
            if (!group->value.IsString() || group->value.GetStringLength() == 0)
                return failParse(error, context + " has an invalid \"group\"");
            row.group = std::string {group->value.GetString(), group->value.GetStringLength()};
        }

        if (isSwitch) {
            const rapidjson::Value* on {nullptr};
            const rapidjson::Value* off {nullptr};
            if (!ProfileJson::requireMember(value, "on", on, parseError, context) ||
                !ProfileJson::requireMember(value, "off", off, parseError, context))
                return failParse(error, parseError);
            if (!on->IsString() || !off->IsString())
                return failParse(error, context + " has a non-string switch label");
            row.on = std::string {on->GetString(), on->GetStringLength()};
            row.off = std::string {off->GetString(), off->GetStringLength()};
        }
        else {
            const rapidjson::Value* choices {nullptr};
            if (!ProfileJson::requireMember(value, "choices", choices, parseError, context))
                return failParse(error, parseError);
            if (!choices->IsArray() || choices->Empty())
                return failParse(error, context + " has no choices");
            for (const rapidjson::Value& choice : choices->GetArray()) {
                Configurator::RowChoice parsed;
                if (!parseRowChoice(choice, parsed, error))
                    return false;
                row.choices.push_back(std::move(parsed));
            }
        }

        bool valuePresent {false};
        bool defaultPresent {false};
        if (!readNullableString(value, "value", true, valuePresent, row.value, error, context,
                                false) ||
            !readNullableString(value, "default", true, defaultPresent, row.defaultValue, error,
                                context, false))
            return false;
        (void)valuePresent;
        (void)defaultPresent;
        if (!ProfileJson::readBoolMember(value, "explicit", row.explicitValue, parseError, context))
            return failParse(error, parseError);
        const rapidjson::Value* availability {nullptr};
        if (!ProfileJson::requireMember(value, "availability", availability, parseError, context))
            return failParse(error, parseError);
        if (!parseAvailability(*availability, row.availability, error))
            return false;
        const rapidjson::Value* problems {nullptr};
        if (!ProfileJson::requireMember(value, "problems", problems, parseError, context))
            return failParse(error, parseError);
        if (!problems->IsArray())
            return failParse(error, context + " has a non-array \"problems\"");
        for (const rapidjson::Value& problemValue : problems->GetArray()) {
            Configurator::RowProblem problem;
            if (!parseRowProblem(problemValue, problem, error))
                return false;
            row.problems.push_back(std::move(problem));
        }
        return true;
    }

    bool parseOptionsDocument(const std::string& text,
                              Configurator::OptionsDocument& document,
                              Configurator::Error& error)
    {
        rapidjson::Document parsed;
        if (!parseJsonObject(text, parsed, error, "options"))
            return false;
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(
                parsed, {"schema", "version", "system", "template", "templates", "rows"},
                parseError, "options document"))
            return failParse(error, parseError);
        std::string schema;
        if (!ProfileJson::readStringMember(parsed, "schema", schema, parseError,
                                           "options document"))
            return failParse(error, parseError);
        if (schema != "nitropod.options")
            return failParse(error, "options document has an unsupported schema");
        int version {0};
        if (!ProfileJson::readIntMember(parsed, "version", version, parseError, "options document",
                                        1))
            return failParse(error, parseError);
        if (version != 1)
            return failParse(error, "options document has an unsupported version");
        if (!ProfileJson::readStringMember(parsed, "system", document.system, parseError,
                                           "options document") ||
            !ProfileJson::readStringMember(parsed, "template", document.templateId, parseError,
                                           "options document"))
            return failParse(error, parseError);

        const auto templates {parsed.FindMember("templates")};
        if (templates != parsed.MemberEnd()) {
            if (!templates->value.IsArray() || templates->value.Size() < 2)
                return failParse(error, "options document has an invalid \"templates\"");
            for (const rapidjson::Value& templateValue : templates->value.GetArray()) {
                if (!ProfileJson::onlyAllowedKeys(templateValue, {"id", "label"}, parseError,
                                                  "options template"))
                    return failParse(error, parseError);
                Configurator::TemplateInfo entry;
                if (!ProfileJson::readStringMember(templateValue, "id", entry.id, parseError,
                                                   "options template") ||
                    !ProfileJson::readStringMember(templateValue, "label", entry.label, parseError,
                                                   "options template"))
                    return failParse(error, parseError);
                document.templates.push_back(std::move(entry));
            }
        }

        const rapidjson::Value* rows {nullptr};
        if (!ProfileJson::requireMember(parsed, "rows", rows, parseError, "options document"))
            return failParse(error, parseError);
        if (!rows->IsArray())
            return failParse(error, "options document has a non-array \"rows\"");
        for (const rapidjson::Value& rowValue : rows->GetArray()) {
            Configurator::OptionsRow row;
            if (!parseOptionsRow(rowValue, row, error))
                return false;
            document.rows.push_back(std::move(row));
        }
        return true;
    }

    bool parseValidationResult(const std::string& text,
                               const std::string& expectedSystem,
                               Configurator::ValidationResult& result,
                               Configurator::Error& error)
    {
        rapidjson::Document parsed;
        if (!parseJsonObject(text, parsed, error, "validate"))
            return false;
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(
                parsed, {"schema", "version", "system", "template", "status", "problems"},
                parseError, "validate result"))
            return failParse(error, parseError);
        std::string schema;
        if (!ProfileJson::readStringMember(parsed, "schema", schema, parseError, "validate result"))
            return failParse(error, parseError);
        if (schema != "nitropod.validate-result")
            return failParse(error, "validate result has an unsupported schema");
        int version {0};
        if (!ProfileJson::readIntMember(parsed, "version", version, parseError, "validate result",
                                        1))
            return failParse(error, parseError);
        if (version != 1)
            return failParse(error, "validate result has an unsupported version");
        if (!ProfileJson::readStringMember(parsed, "system", result.system, parseError,
                                           "validate result"))
            return failParse(error, parseError);
        if (result.system != expectedSystem)
            return failParse(error, "validate result names system \"" + result.system +
                                        "\", expected \"" + expectedSystem + "\"");

        bool templatePresent {false};
        if (!readNullableString(parsed, "template", true, templatePresent, result.templateId, error,
                                "validate result", true))
            return false;
        (void)templatePresent;

        std::string statusText;
        if (!ProfileJson::readStringMember(parsed, "status", statusText, parseError,
                                           "validate result"))
            return failParse(error, parseError);
        if (statusText == "compatible")
            result.status = Configurator::Classification::Compatible;
        else if (statusText == "incompatible")
            result.status = Configurator::Classification::Incompatible;
        else
            return failParse(error, "validate result has an invalid \"status\"");

        const rapidjson::Value* problems {nullptr};
        if (!ProfileJson::requireMember(parsed, "problems", problems, parseError,
                                        "validate result"))
            return failParse(error, parseError);
        if (!problems->IsArray())
            return failParse(error, "validate result has a non-array \"problems\"");
        for (const rapidjson::Value& problemValue : problems->GetArray()) {
            Configurator::Problem problem;
            if (!parseValidationProblem(problemValue, problem, error))
                return false;
            result.problems.push_back(std::move(problem));
        }
        return true;
    }

    bool parsePreset(const rapidjson::Value& value,
                     Configurator::Preset& preset,
                     Configurator::Error& error,
                     const bool allowFutureVersion = false)
    {
        const std::string context {"preset"};
        std::string parseError;
        if (!value.IsObject())
            return failParse(error, "preset is not an object");
        std::string schema;
        if (!ProfileJson::readStringMember(value, "schema", schema, parseError, context))
            return failParse(error, parseError);
        if (schema != "nitropod.preset")
            return failParse(error, "preset has an unsupported schema");
        int version {0};
        if (!ProfileJson::readIntMember(value, "version", version, parseError, context, 1))
            return failParse(error, parseError);
        if (version != 1) {
            if (!allowFutureVersion)
                return failParse(error, "preset has an unsupported version");
            std::string existingName;
            if (!ProfileJson::readStringMember(value, "name", existingName, parseError, context))
                return failParse(error, parseError);
            return true;
        }
        if (!ProfileJson::onlyAllowedKeys(
                value,
                {"schema", "version", "uuid", "name", "origin", "aliases", "template", "selection"},
                parseError, context))
            return failParse(error, parseError);
        std::string origin;
        if (!ProfileJson::readStringMember(value, "uuid", preset.uuid, parseError, context) ||
            !ProfileJson::readStringMember(value, "name", preset.name, parseError, context) ||
            !ProfileJson::readStringMember(value, "origin", origin, parseError, context) ||
            !ProfileJson::readStringMember(value, "template", preset.templateId, parseError,
                                           context))
            return failParse(error, parseError);
        if (origin == "device")
            preset.origin = Configurator::PresetOrigin::Device;
        else if (origin == "user")
            preset.origin = Configurator::PresetOrigin::User;
        else
            return failParse(error, "preset has an invalid \"origin\"");
        if (!readNonEmptyStringArray(value, "aliases", false, preset.aliases, error, context))
            return false;

        const rapidjson::Value* selection {nullptr};
        if (!ProfileJson::requireMember(value, "selection", selection, parseError, context))
            return failParse(error, parseError);
        if (!selection->IsObject())
            return failParse(error, "preset has a non-object \"selection\"");
        for (rapidjson::Value::ConstMemberIterator item {selection->MemberBegin()};
             item != selection->MemberEnd(); ++item) {
            const std::string path {item->name.GetString(), item->name.GetStringLength()};
            if (item->value.IsNull()) {
                preset.selection.emplace(path, std::nullopt);
            }
            else if (item->value.IsString()) {
                preset.selection.emplace(
                    path, std::string {item->value.GetString(), item->value.GetStringLength()});
            }
            else {
                return failParse(error, "preset selection value for \"" + path +
                                            "\" is not a string or null");
            }
        }
        return true;
    }

    bool parsePresetsDocument(const std::string& text,
                              const std::string& expectedSystem,
                              Configurator::PresetsDocument& document,
                              Configurator::Error& error)
    {
        rapidjson::Document parsed;
        if (!parseJsonObject(text, parsed, error, "presets"))
            return false;
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(
                parsed, {"schema", "version", "system", "presets", "systemDefault"}, parseError,
                "presets document"))
            return failParse(error, parseError);
        std::string schema;
        if (!ProfileJson::readStringMember(parsed, "schema", schema, parseError,
                                           "presets document"))
            return failParse(error, parseError);
        if (schema != "nitropod.presets")
            return failParse(error, "presets document has an unsupported schema");
        int version {0};
        if (!ProfileJson::readIntMember(parsed, "version", version, parseError, "presets document",
                                        1))
            return failParse(error, parseError);
        if (version != 1)
            return failParse(error, "presets document has an unsupported version");
        if (!ProfileJson::readStringMember(parsed, "system", document.system, parseError,
                                           "presets document") ||
            !ProfileJson::readStringMember(parsed, "systemDefault", document.systemDefault,
                                           parseError, "presets document"))
            return failParse(error, parseError);
        if (document.system != expectedSystem)
            return failParse(error, "presets document names system \"" + document.system +
                                        "\", expected \"" + expectedSystem + "\"");
        const rapidjson::Value* presets {nullptr};
        if (!ProfileJson::requireMember(parsed, "presets", presets, parseError, "presets document"))
            return failParse(error, parseError);
        if (!presets->IsArray() || presets->Empty())
            return failParse(error, "presets document has no presets");
        for (const rapidjson::Value& presetValue : presets->GetArray()) {
            Configurator::Preset preset;
            if (!parsePreset(presetValue, preset, error))
                return false;
            document.presets.push_back(std::move(preset));
        }
        return true;
    }

    bool parseConfiguratorError(const std::string& text, Configurator::Error& error)
    {
        rapidjson::Document parsed;
        const rapidjson::ParseResult result {
            parsed.Parse<rapidjson::kParseValidateEncodingFlag>(text.c_str(), text.size())};
        if (result.IsError() || !parsed.IsObject())
            return false;
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(parsed, duplicate))
            return false;
        std::string parseError;
        if (!ProfileJson::onlyAllowedKeys(parsed, {"schema", "version", "code", "message", "path"},
                                          parseError, "configurator error"))
            return false;
        std::string schema;
        std::string code;
        std::string message;
        int version {0};
        if (!ProfileJson::readStringMember(parsed, "schema", schema, parseError,
                                           "configurator error") ||
            schema != "nitropod.error" ||
            !ProfileJson::readIntMember(parsed, "version", version, parseError,
                                        "configurator error", 1) ||
            version != 1 ||
            !ProfileJson::readStringMember(parsed, "code", code, parseError,
                                           "configurator error") ||
            !ProfileJson::readStringMember(parsed, "message", message, parseError,
                                           "configurator error")) {
            return false;
        }
        const auto path {parsed.FindMember("path")};
        if (path != parsed.MemberEnd() &&
            (!path->value.IsString() || path->value.GetStringLength() == 0))
            return false;
        error = Configurator::Error {Configurator::ErrorKind::ConfigError, code, message, 78};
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
                        "a temporary preset file", message)) {
            error = Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                         message, -1};
            return false;
        }
        return true;
    }

    void readAvailable(const int fd, std::string& output, bool& closed, bool& failed)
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
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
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
            error = Configurator::Error {Configurator::ErrorKind::InvalidRequest, "invalid-request",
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
            error = Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                         "cannot create configurator output pipes: " +
                                             std::string {std::strerror(pipeErrno)},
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
            // A reaped child with both output pipes closed has no further work to wait for.
            if (exited && outClosed && errClosed)
                break;

            const auto elapsed {std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start)};
            const auto remaining {timeout - elapsed};
            const long long remainingCount {remaining.count()};
            const int waitMs {remainingCount <= 0 ?
                                  0 :
                                  (remainingCount > 50 ? 50 : static_cast<int>(remainingCount))};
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
            error = Configurator::Error {Configurator::ErrorKind::Timeout, "timeout",
                                         "the configurator did not answer within " +
                                             std::to_string(timeout.count()) + "ms",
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
            error = Configurator::Error {Configurator::ErrorKind::InvalidOutput, "invalid-output",
                                         "cannot poll the configurator output: " +
                                             std::string {std::strerror(pollErrno)},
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
        error =
            Configurator::Error {Configurator::ErrorKind::LaunchFailed, "launch-failed",
                                 "the configurator client is not available on this platform", -1};
        return false;
#endif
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

    const char* classificationName(const Classification classification)
    {
        switch (classification) {
            case Classification::Compatible:
                return "compatible";
            case Classification::Incompatible:
                return "incompatible";
        }
        return "unknown";
    }

    bool validationCanRepair(const ValidationResult& validation)
    {
        for (const Problem& problem : validation.problems) {
            if (problem.kind == ProblemKind::SchemaTooNew ||
                problem.kind == ProblemKind::UnknownSchema ||
                problem.kind == ProblemKind::UnknownTemplate)
                return false;
        }
        return true;
    }

    const char* problemKindName(const ProblemKind kind)
    {
        switch (kind) {
            case ProblemKind::RemovedOption:
                return "removed-option";
            case ProblemKind::ValueNotAllowed:
                return "value-not-allowed";
            case ProblemKind::MissingRef:
                return "missing-ref";
            case ProblemKind::RuleViolated:
                return "rule-violated";
            case ProblemKind::SchemaTooNew:
                return "schema-too-new";
            case ProblemKind::UnknownSchema:
                return "unknown-schema";
            case ProblemKind::UnknownTemplate:
                return "unknown-template";
        }
        return "unknown";
    }

    const OptionsRow* OptionsDocument::findRow(const std::string& path) const
    {
        const auto found {std::find_if(rows.cbegin(), rows.cend(), [&path](const OptionsRow& row) {
            return row.path == path;
        })};
        return found == rows.cend() ? nullptr : &*found;
    }

    const Preset* PresetsDocument::findPreset(const std::string& uuid) const
    {
        const auto found {
            std::find_if(presets.cbegin(), presets.cend(),
                         [&uuid](const Preset& preset) { return preset.uuid == uuid; })};
        return found == presets.cend() ? nullptr : &*found;
    }

    using PresetWriter = rapidjson::Writer<rapidjson::StringBuffer,
                                           rapidjson::UTF8<>,
                                           rapidjson::UTF8<>,
                                           rapidjson::CrtAllocator,
                                           rapidjson::kWriteValidateEncodingFlag>;

    struct PresetRenameHandler : PresetWriter {
        const std::string& name;
        int objectDepth {0};
        bool replaceValue {false};

        PresetRenameHandler(rapidjson::StringBuffer& output, const std::string& replacement)
            : PresetWriter {output}
            , name {replacement}
        {
        }

        bool StartObject()
        {
            const bool result {PresetWriter::StartObject()};
            if (result)
                ++objectDepth;
            return result;
        }

        bool EndObject(const rapidjson::SizeType memberCount = 0)
        {
            const bool result {PresetWriter::EndObject(memberCount)};
            if (objectDepth > 0)
                --objectDepth;
            return result;
        }

        bool Key(const char* str, const rapidjson::SizeType length, const bool copy = false)
        {
            if (objectDepth == 1 && std::string {str, length} == "name") {
                replaceValue = true;
                return PresetWriter::Key("name");
            }
            return PresetWriter::Key(str, length, copy);
        }

        bool String(const char* str, const rapidjson::SizeType length, const bool copy = false)
        {
            if (replaceValue) {
                replaceValue = false;
                return PresetWriter::String(name.data(),
                                            static_cast<rapidjson::SizeType>(name.size()));
            }
            return PresetWriter::String(str, length, copy);
        }

        bool RawNumber(const char* str, const rapidjson::SizeType length, const bool copy = false)
        {
            (void)copy;
            return PresetWriter::RawValue(str, length, rapidjson::kNumberType);
        }
    };

    bool parsePresetText(const std::string& text, Preset& preset, Error& error)
    {
        error = Error {};
        if (text.empty())
            return failParse(error, "the preset is empty");
        rapidjson::Document document;
        if (!parseJsonObject(text, document, error, "preset"))
            return false;
        Preset parsed;
        if (!parsePreset(document, parsed, error))
            return false;
        preset = std::move(parsed);
        return true;
    }

    bool renamePresetText(const std::string& text,
                          const std::string& name,
                          std::string& renamedText,
                          Error& error)
    {
        error = Error {};
        if (name.empty())
            return failParse(error, "the preset name is empty");
        if (name.size() > std::numeric_limits<rapidjson::SizeType>::max())
            return failParse(error, "the preset name is too long");
        if (text.empty())
            return failParse(error, "the preset is empty");
        rapidjson::Document document;
        if (!parseJsonObject(text, document, error, "preset"))
            return false;
        Preset parsed;
        if (!parsePreset(document, parsed, error, true))
            return false;
        auto nameMember {document.FindMember("name")};
        if (nameMember == document.MemberEnd() || !nameMember->value.IsString())
            return failParse(error, "preset has an invalid \"name\"");
        rapidjson::StringBuffer buffer;
        PresetRenameHandler handler {buffer, name};
        rapidjson::MemoryStream stream {text.data(), text.size()};
        rapidjson::Reader reader;
        const rapidjson::ParseResult parseResult {
            reader.Parse<rapidjson::kParseNumbersAsStringsFlag |
                         rapidjson::kParseValidateEncodingFlag>(stream, handler)};
        if (parseResult.IsError() || !handler.IsComplete())
            return failParse(error, "preset could not be rewritten");
        renamedText.assign(buffer.GetString(), buffer.GetSize());
        return true;
    }

    std::string serializePreset(const Preset& preset)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>,
                          rapidjson::CrtAllocator, rapidjson::kWriteValidateEncodingFlag>
            writer {buffer};
        writer.StartObject();
        writer.Key("schema");
        writer.String("nitropod.preset");
        writer.Key("version");
        writer.Int(1);
        writer.Key("uuid");
        writer.String(preset.uuid.c_str(), static_cast<rapidjson::SizeType>(preset.uuid.size()));
        writer.Key("name");
        writer.String(preset.name.c_str(), static_cast<rapidjson::SizeType>(preset.name.size()));
        writer.Key("origin");
        writer.String(preset.origin == PresetOrigin::Device ? "device" : "user");
        if (!preset.aliases.empty()) {
            writer.Key("aliases");
            writer.StartArray();
            for (const std::string& alias : preset.aliases) {
                writer.String(alias.c_str(), static_cast<rapidjson::SizeType>(alias.size()));
            }
            writer.EndArray();
        }
        writer.Key("template");
        writer.String(preset.templateId.c_str(),
                      static_cast<rapidjson::SizeType>(preset.templateId.size()));
        writer.Key("selection");
        writer.StartObject();
        for (const auto& [path, value] : preset.selection) {
            writer.Key(path.c_str(), static_cast<rapidjson::SizeType>(path.size()));
            if (value.has_value())
                writer.String(value->c_str(), static_cast<rapidjson::SizeType>(value->size()));
            else
                writer.Null();
        }
        writer.EndObject();
        writer.EndObject();
        return std::string {buffer.GetString(), buffer.GetSize()};
    }

    Client::Client(const std::chrono::milliseconds timeout)
        : mTimeout {timeout}
    {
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
                         OptionsDocument& document,
                         Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "options needs a launcher prefix and a system", -1};
            return false;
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
                           diagnostics.empty() ? "the configurator options failed" :
                                                 "the configurator options failed: " + diagnostics,
                           exitCode};
            return false;
        }
        OptionsDocument parsed;
        if (!parseOptionsDocument(stdoutText, parsed, error))
            return false;
        if (parsed.system != system) {
            error = Error {ErrorKind::InvalidOutput, "invalid-output",
                           "options document names system \"" + parsed.system + "\", expected \"" +
                               system + "\"",
                           0};
            return false;
        }
        document = std::move(parsed);
        return true;
    }

    bool Client::optionsFile(const std::string& launcherPrefix,
                             const std::string& system,
                             const std::string& configPath,
                             OptionsDocument& document,
                             Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty() || configPath.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "options needs a launcher prefix, a system and a config file", -1};
            return false;
        }
        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix, {"options", "--system", system, "--config", configPath},
                    exitCode, stdoutText, stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {Utils::String::trim(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ? "the configurator options failed" :
                                                 "the configurator options failed: " + diagnostics,
                           exitCode};
            return false;
        }
        OptionsDocument parsed;
        if (!parseOptionsDocument(stdoutText, parsed, error))
            return false;
        if (parsed.system != system) {
            error = Error {ErrorKind::InvalidOutput, "invalid-output",
                           "options document names system \"" + parsed.system + "\", expected \"" +
                               system + "\"",
                           0};
            return false;
        }
        document = std::move(parsed);
        return true;
    }

    bool Client::optionsWithConfig(const std::string& launcherPrefix,
                                   const std::string& system,
                                   const std::string& presetJson,
                                   OptionsDocument& document,
                                   Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "options needs a launcher prefix and a system", -1};
            return false;
        }
#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
        ProfileTempFile::TemporaryFile file;
        if (!writeTemporaryFile(presetJson, file, error))
            return false;
        return optionsFile(launcherPrefix, system, file.path(), document, error);
#else
        (void)presetJson;
        (void)document;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on this platform", -1};
        return false;
#endif
    }

    bool Client::presets(const std::string& launcherPrefix,
                         const std::string& system,
                         PresetsDocument& document,
                         Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "presets needs a launcher prefix and a system", -1};
            return false;
        }
        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix, {"presets", "--system", system}, exitCode, stdoutText,
                    stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {Utils::String::trim(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ? "the configurator presets failed" :
                                                 "the configurator presets failed: " + diagnostics,
                           exitCode};
            return false;
        }
        PresetsDocument parsed;
        if (!parsePresetsDocument(stdoutText, system, parsed, error))
            return false;
        document = std::move(parsed);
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
        if (!invoke(launcherPrefix, {"validate", "--system", system, "--config", configPath},
                    exitCode, stdoutText, stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {Utils::String::trim(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ? "the configurator validate failed" :
                                                 "the configurator validate failed: " + diagnostics,
                           exitCode};
            return false;
        }
        ValidationResult parsed;
        if (!parseValidationResult(stdoutText, system, parsed, error))
            return false;
        result = std::move(parsed);
        return true;
    }

    bool Client::validate(const std::string& launcherPrefix,
                          const std::string& system,
                          const std::string& presetJson,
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
        if (!writeTemporaryFile(presetJson, file, error))
            return false;
        return validateFile(launcherPrefix, system, file.path(), result, error);
#else
        (void)presetJson;
        (void)result;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on this platform", -1};
        return false;
#endif
    }

    bool Client::repairFile(const std::string& launcherPrefix,
                            const std::string& system,
                            const std::string& configPath,
                            Preset& repaired,
                            Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty() || configPath.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "repair needs a launcher prefix, a system and a config file", -1};
            return false;
        }
        int exitCode {-1};
        std::string stdoutText;
        std::string stderrText;
        if (!invoke(launcherPrefix, {"repair", "--system", system, "--config", configPath},
                    exitCode, stdoutText, stderrText, error))
            return false;
        if (exitCode != 0) {
            const std::string diagnostics {Utils::String::trim(stderrText)};
            if (exitCode == 78 && parseConfiguratorError(stderrText, error))
                return false;
            error = Error {ErrorKind::ProcessFailed, "process-failed",
                           diagnostics.empty() ? "the configurator repair failed" :
                                                 "the configurator repair failed: " + diagnostics,
                           exitCode};
            return false;
        }
        Preset parsed;
        if (!parsePresetText(stdoutText, parsed, error))
            return false;
        repaired = std::move(parsed);
        return true;
    }

    bool Client::repair(const std::string& launcherPrefix,
                        const std::string& system,
                        const std::string& presetJson,
                        Preset& repaired,
                        Error& error) const
    {
        error = Error {};
        if (launcherPrefix.empty() || system.empty()) {
            error = Error {ErrorKind::InvalidRequest, "invalid-request",
                           "repair needs a launcher prefix and a system", -1};
            return false;
        }
#if defined(ES_CONFIGURATOR_POSIX_PROCESS)
        ProfileTempFile::TemporaryFile file;
        if (!writeTemporaryFile(presetJson, file, error))
            return false;
        return repairFile(launcherPrefix, system, file.path(), repaired, error);
#else
        (void)presetJson;
        (void)repaired;
        error = Error {ErrorKind::LaunchFailed, "launch-failed",
                       "the configurator client is not available on this platform", -1};
        return false;
#endif
    }
} // namespace Configurator
