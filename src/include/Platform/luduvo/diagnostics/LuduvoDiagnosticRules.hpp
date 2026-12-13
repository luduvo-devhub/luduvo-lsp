#pragma once

#include "LuduvoDiagnostics.hpp"
#include "Platform/luduvo/LuduvoApiProfile.hpp"

#include <string_view>
#include <variant>
#include <vector>

namespace luduvo::diagnostics
{
struct RuleMetadata
{
    std::string_view id;
    LuduvoDiagnosticSeverity defaultSeverity;
    std::string_view description;
    bool enabledByDefault = true;
    LuduvoApiFeature api = LuduvoApiFeature::Any;
};

struct MinimumArguments
{
    size_t count;
};

using CallConstraint = std::variant<MinimumArguments>;

struct CallRule
{
    std::vector<std::string_view> symbols;
    CallConstraint constraint;
    std::string_view message;
};

struct RawFinding
{
    Luau::Location location;
    std::string message;
    std::optional<lsp::DiagnosticRelatedInformation> related = std::nullopt;
};

class DiagnosticReporter
{
    std::vector<RawFinding>& findings;

public:
    explicit DiagnosticReporter(std::vector<RawFinding>& findings);
    void report(const Luau::Location& location, std::string message,
        std::optional<lsp::DiagnosticRelatedInformation> related = std::nullopt);
};

using AnalyzeCustomRule = void (*)(const LuduvoDiagnosticContext&, DiagnosticReporter&);

struct CustomRule
{
    AnalyzeCustomRule analyze;
};

struct InvalidNolintDirectiveRule
{
};

enum class EventSchemaConstraint
{
    FieldCount,
    EntryShape,
    FieldType,
    EmptyName,
    NameLength,
    ReservedName,
    DuplicateName,
};
struct EventSchemaRule
{
    EventSchemaConstraint constraint;
};

using RuleImplementation = std::variant<CallRule, CustomRule, EventSchemaRule, InvalidNolintDirectiveRule>;

struct Rule
{
    RuleMetadata metadata;
    RuleImplementation implementation;
};

extern const std::vector<Rule> rules;
} // namespace luduvo::diagnostics
