#pragma once

#include "Luau/Ast.h"
#include "LSP/HierarchicalSettings.hpp"
#include "Protocol/Diagnostics.hpp"
#include "Luau/Module.h"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

enum struct LuduvoDiagnosticSeverity
{
    Error,
    Warning,
    Information,
    Hint,
};

enum struct LuduvoDiagnosticRuleLevel
{
    Default,
    Off,
    Error,
    Warning,
    Information,
    Hint,
};

using LuduvoDiagnosticSettings = settings::CategoryConfiguration<LuduvoDiagnosticRuleLevel>;

namespace luduvo { struct ProjectSchemas; }

struct LuduvoDiagnosticInput
{
    std::filesystem::path path;
    const Luau::SourceModule& sourceModule;
    const Luau::ModulePtr& module;
    const LuduvoDiagnosticSettings& settings;
    const luduvo::ProjectSchemas* project = nullptr;
};

struct LuduvoDiagnostic
{
    std::string ruleId;
    Luau::Location location;
    std::string message;
    LuduvoDiagnosticSeverity severity = LuduvoDiagnosticSeverity::Warning;
    std::optional<lsp::DiagnosticRelatedInformation> related = std::nullopt;
};

class LuduvoDiagnosticContext
{
    const LuduvoDiagnosticInput& input;

public:
    explicit LuduvoDiagnosticContext(const LuduvoDiagnosticInput& input);

    bool isAutorunScript() const;
    std::vector<std::string> resolvedCallSymbols(const Luau::AstExprCall& call) const;
    size_t explicitArgumentCount(const Luau::AstExprCall& call) const;
    std::optional<Luau::TypeId> expressionType(const Luau::AstExpr* expression) const;
    bool hasTypeErrorAt(const Luau::Location& location) const;
    const Luau::SourceModule& sourceModule() const;
    const LuduvoDiagnosticInput& diagnosticInput() const { return input; }
};

std::vector<LuduvoDiagnostic> collectLuduvoDiagnostics(const LuduvoDiagnosticInput& input);
std::vector<std::string> validateLuduvoDiagnosticRegistry();
