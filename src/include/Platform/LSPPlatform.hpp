#pragma once

#include "LSP/ClientConfiguration.hpp"
#include "LSP/TextDocument.hpp"
#include "Platform/StringRequireTypes.hpp"
#include "Luau/Ast.h"
#include "Luau/AstQuery.h"
#include "Luau/Autocomplete.h"
#include "Luau/Error.h"
#include "Luau/FileResolver.h"
#include "Luau/Frontend.h"
#include "Luau/GlobalTypes.h"
#include "Luau/LinterConfig.h"
#include "Luau/Module.h"
#include "Luau/NotNull.h"
#include "Luau/TypeFwd.h"
#include "Protocol/CodeAction.hpp"
#include "Protocol/Completion.hpp"
#include "Protocol/Diagnostics.hpp"
#include "Protocol/LanguageFeatures.hpp"
#include "Protocol/SignatureHelp.hpp"
#include "Protocol/Workspace.hpp"
#include "nlohmann/json.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class WorkspaceFolder;
struct HoverSubject;
struct Client;
struct WorkspaceFileResolver;

struct PlatformDefinitionCandidate
{
    std::string label;
    std::optional<Uri> sourceUri;
    std::optional<std::string> source;
    std::optional<std::string> error;
    bool notifyOnFailure = false;
};

struct PlatformDefinitionEnvironment
{
    std::string environmentName;
    std::string packageName;
    std::vector<PlatformDefinitionCandidate> candidates;
    bool exposePrivateTypes = false;
    std::vector<PlatformDefinitionEnvironment> overlays;
};

enum struct ScriptSide
{
    Client,
    Server,
};

std::optional<ScriptSide> scriptSideFromPath(std::string_view path);

enum struct PlatformGlobalDefinitionsPolicy
{
    PlatformOnly,
    DefinitionFilesOnly,
    PreferPlatform,
    PreferDefinitionFiles,
    Combine,
};

enum struct PlatformDefinitionConflictWinner
{
    Platform,
    DefinitionFiles,
};

struct PlatformDefinitionConfiguration
{
    PlatformGlobalDefinitionsPolicy globalPolicy = PlatformGlobalDefinitionsPolicy::Combine;
    PlatformDefinitionConflictWinner conflictWinner = PlatformDefinitionConflictWinner::Platform;
};

struct PlatformSettingsAction
{
    std::string title;
    std::string settingsKey;
    std::optional<std::string> value;
};

struct PlatformRequirement
{
    std::string name;
    bool satisfied = true;
    std::string message;
    std::vector<PlatformSettingsAction> actions;
};

/// Context for generating unknown symbol quick fixes
struct UnknownSymbolFixContext
{
    lsp::DocumentUri uri;
    Luau::NotNull<const TextDocument> textDocument;
    Luau::NotNull<const Luau::SourceModule> sourceModule;
    Luau::NotNull<const WorkspaceFolder> workspaceFolder;
};

struct PlatformColorPresentationContext
{
    const lsp::ColorPresentationParams& params;
    const TextDocument& textDocument;
    const Luau::SourceModule& sourceModule;
    const Luau::ModulePtr& module;
};

struct PlatformDocumentColorContext
{
    const TextDocument& textDocument;
    const Luau::SourceModule& sourceModule;
    const Luau::ModulePtr& module;
};

struct PlatformHoverContext
{
    const Luau::ModuleName& moduleName;
    const HoverSubject& subject;
    bool showTableKinds;
};

struct PlatformCompletionDocumentationContext
{
    const Luau::ModuleName& moduleName;
    const std::string& name;
    const Luau::AutocompleteEntry& entry;
    const std::optional<std::string>& fallbackDocumentation;
};

struct PlatformLintRuleCompletion
{
    std::string name;
    std::string detail;
    std::string documentation;
};

struct PlatformSignatureHelpDocumentationContext
{
    const Luau::ModuleName& moduleName;
    Luau::TypeId type;
    const std::optional<std::string>& documentationSymbol;
    const std::string& fallbackDocumentation;
};

struct PlatformSignatureHelpContext
{
    const Luau::ModuleName& moduleName;
    const TextDocument& textDocument;
    const Luau::SourceModule& sourceModule;
    Luau::Position position;
    Luau::TypeId type;
    const std::optional<std::string>& documentationSymbol;
    lsp::SignatureHelp& signatureHelp;
};

struct PlatformDiagnosticContext
{
    const Luau::ModuleName& moduleName;
    const lsp::DocumentUri& uri;
    const Luau::SourceModule& sourceModule;
    const Luau::ModulePtr& module;
};

enum struct PlatformDiagnosticSeverity
{
    Error,
    Warning,
    Information,
    Hint,
};

struct PlatformDiagnostic
{
    std::string code;
    std::string source;
    Luau::Location location;
    std::string message;
    PlatformDiagnosticSeverity severity = PlatformDiagnosticSeverity::Warning;
    std::optional<lsp::DiagnosticRelatedInformation> related = std::nullopt;
};

// Platforms can temporarily enrich an analysis tree. Destruction restores the
// source representation before hover, navigation, or formatting observes it.
struct PlatformAnalysisOverlay
{
    virtual ~PlatformAnalysisOverlay() = default;
};

class LSPPlatform
{
protected:
    WorkspaceFileResolver* fileResolver;
    WorkspaceFolder* workspaceFolder;
    bool definitionEnvironmentsActive = true;

public:
    virtual const char* getBuiltinDefinitions() const
    {
        return nullptr;
    }

    virtual const char* getBuiltinDocumentation() const
    {
        return nullptr;
    }

    virtual std::vector<PlatformDefinitionEnvironment> getDefinitionEnvironments() const
    {
        return {};
    }

    virtual PlatformDefinitionConfiguration getDefinitionConfiguration() const
    {
        return {};
    }

    virtual std::vector<PlatformRequirement> getRequirements(bool platformDefinitionsActive) const
    {
        return {};
    }

    virtual void reportDefinitionLoadWarnings(Client* client, const std::vector<std::string>& warnings) const {}

    void setDefinitionEnvironmentsActive(bool active)
    {
        definitionEnvironmentsActive = active;
    }

    virtual std::optional<std::string> getEnvironmentForModule(const Luau::ModuleName& moduleName) const
    {
        return std::nullopt;
    }

    virtual bool isLintIgnored(const Luau::LintWarning& lint) const
    {
        return false;
    }

    virtual std::vector<PlatformDiagnostic> collectDiagnostics(const PlatformDiagnosticContext& context)
    {
        return {};
    }

    virtual bool diagnosticsRequireFullTypeGraphs() const
    {
        return false;
    }

    virtual void mutateRegisteredDefinitions(Luau::GlobalTypes& globals, std::optional<nlohmann::json> metadata, const Luau::ScopePtr& scope) {}

    virtual void onDidChangeWatchedFiles(const lsp::FileEvent& change) {}

    virtual void onDidOpenTextDocument(const lsp::DocumentUri& uri) {}

    virtual void onDidCloseTextDocument(const lsp::DocumentUri& uri) {}

    virtual void onDidChangeTextDocument(const lsp::DocumentUri& uri) {}

    virtual std::unique_ptr<PlatformAnalysisOverlay> prepareAnalysis(const Luau::ModuleName& moduleName)
    {
        return nullptr;
    }
    virtual bool supportsFragmentAutocomplete() const
    {
        return true;
    }

    virtual void setupWithConfiguration(const ClientConfiguration& config) {}

    virtual std::unique_ptr<Luau::RequireSuggester> getRequireSuggester();

    virtual Luau::LanguageServer::AutoImports::ModuleVisitor getAutoImportsModuleVisitor(const Luau::ModuleName& from);
    virtual std::optional<Luau::LanguageServer::AutoImports::RequirePathComputer> getAutoImportsRequirePathComputer(
        const Luau::ModuleName& from, ImportRequireStyle style)
    {
        return std::nullopt;
    }

    /// The name points to a virtual path (i.e. for Roblox, game/ or ProjectRoot/)
    [[nodiscard]] virtual bool isVirtualPath(const Luau::ModuleName& name) const
    {
        return false;
    }

    [[nodiscard]] virtual std::optional<Luau::ModuleName> resolveToVirtualPath(const Uri& name) const
    {
        return std::nullopt;
    }

    [[nodiscard]] virtual std::optional<Uri> resolveToRealPath(const Luau::ModuleName& name) const;

    [[nodiscard]] virtual Luau::SourceCode::Type sourceCodeTypeFromPath(const Uri& path) const
    {
        return Luau::SourceCode::Type::Module;
    }

    [[nodiscard]] virtual std::optional<std::string> readSourceCode(const Luau::ModuleName& name, const Uri& path) const;

    virtual void addRequireAliases(Luau::Config&) const {}
    virtual std::optional<Luau::ModuleInfo> resolveStringRequire(
        const Luau::ModuleInfo* context, const std::string& requiredString, const Luau::TypeCheckLimits& limits);
    virtual std::optional<Luau::ModuleInfo> resolveModule(const Luau::ModuleInfo* context, Luau::AstExpr* node, const Luau::TypeCheckLimits& limits);

    virtual void handleCompletion(const TextDocument& textDocument, const Luau::SourceModule& sourceModule, const Luau::ModulePtr& typedModule,
        const std::vector<Luau::AstNode*>& ancestry, Luau::Position position, std::vector<lsp::CompletionItem>& items)
    {
    }

    virtual std::vector<PlatformLintRuleCompletion> getLintRuleCompletions() const
    {
        return {};
    }

    virtual std::optional<Luau::AutocompleteEntryMap> completionCallback(
        const std::string& tag, std::optional<const Luau::ExternType*> ctx, std::optional<std::string> contents, const Luau::ModuleName& moduleName);

    virtual const char* handleSortText(
        const Luau::Frontend& frontend, const std::string& name, const Luau::AutocompleteEntry& entry, const std::unordered_set<std::string>& tags)
    {
        return nullptr;
    }

    virtual std::optional<lsp::CompletionItemKind> handleEntryKind(const Luau::AutocompleteEntry& entry)
    {
        return std::nullopt;
    }

    virtual void handleSuggestImports(const TextDocument& textDocument, const Luau::SourceModule& module, const ClientConfiguration& config,
        size_t hotCommentsLineNumber, bool completingTypeReferencePrefix, std::vector<lsp::CompletionItem>& items);

    virtual void handleSignatureHelp(const PlatformSignatureHelpContext& context) {}

    virtual void handleCodeAction(const lsp::CodeActionParams& params, std::vector<lsp::CodeAction>& items) {}

    /// Generate code actions for an unknown symbol (missing require/service import)
    virtual void handleUnknownSymbolFix(const UnknownSymbolFixContext& ctx, const Luau::UnknownSymbol& unknownSymbol,
        const std::optional<lsp::Diagnostic>& diagnostic, std::vector<lsp::CodeAction>& result);

    /// Compute edits to add all missing imports for all unknown symbols in the given errors
    virtual std::vector<lsp::TextEdit> computeAddAllMissingImportsEdits(
        const UnknownSymbolFixContext& ctx, const std::vector<Luau::TypeError>& errors);

    virtual lsp::DocumentColorResult documentColor(const PlatformDocumentColorContext& context)
    {
        return {};
    }

    virtual lsp::ColorPresentationResult colorPresentation(const PlatformColorPresentationContext& context)
    {
        return {};
    }

    virtual std::optional<lsp::Hover> handleHover(const TextDocument& textDocument, const Luau::SourceModule& module, Luau::Position position)
    {
        return std::nullopt;
    }

    /// Optionally replace the standard presentation after hover type resolution.
    virtual std::optional<lsp::Hover> handleTypeHover(const PlatformHoverContext& context)
    {
        return std::nullopt;
    }

    /// Optionally replace the standard documentation presentation for one completion item.
    virtual std::optional<lsp::MarkupContent> handleCompletionDocumentation(const PlatformCompletionDocumentationContext& context)
    {
        return std::nullopt;
    }

    virtual bool isCompletionDeprecated(const Luau::ModuleName&, const Luau::AutocompleteEntry&) const
    {
        return false;
    }

    /// Optionally replace the standard documentation presentation for one callable signature.
    virtual std::optional<lsp::MarkupContent> handleSignatureHelpDocumentation(const PlatformSignatureHelpDocumentationContext& context)
    {
        return std::nullopt;
    }

    virtual bool handleNotification(const std::string& method, std::optional<json> params)
    {
        return false;
    }

    /// Handles a workspace command owned by this platform. A missing optional
    /// means that the command is not owned by the platform; a JSON null value
    /// is a successfully handled command with no result.
    virtual std::optional<json> handleWorkspaceCommand(std::string_view command, const std::vector<json>& arguments)
    {
        return std::nullopt;
    }

    static std::unique_ptr<LSPPlatform> getPlatform(
        const ClientConfiguration& config, WorkspaceFileResolver* fileResolver, WorkspaceFolder* workspaceFolder = nullptr);

    LSPPlatform(const LSPPlatform& copyFrom) = delete;
    LSPPlatform(LSPPlatform&&) = delete;
    LSPPlatform& operator=(const LSPPlatform& copyFrom) = delete;
    LSPPlatform& operator=(LSPPlatform&&) = delete;

    LSPPlatform(WorkspaceFileResolver* fileResolver = nullptr, WorkspaceFolder* workspaceFolder = nullptr);
    virtual ~LSPPlatform() = default;
};

Uri resolveAliasLocation(const Luau::Config::AliasInfo& aliasInfo);
Uri resolveRequireFileUri(Uri fileUri);
std::optional<Uri> resolveAlias(const std::string& path, const Luau::Config& config, const Uri& from);
