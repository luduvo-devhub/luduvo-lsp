#pragma once

#include "Platform/luduvo/LuduvoApiProfile.hpp"

#include "Platform/luduvo/LuduvoNotifications.hpp"
#include "Platform/LSPPlatform.hpp"
#include "LuduvoBindings.hpp"
#include "diagnostics/LuduvoDiagnostics.hpp"
#include "LuduvoResourceCatalog.hpp"
#include "context/LuduvoContextProvider.hpp"
#include "schema/LuduvoSchemaService.hpp"

namespace lsp
{
enum struct MessageType;
}

namespace luduvo
{
class ContextWarmupProgress;
}

class LuduvoPlatform : public LSPPlatform
{
    ClientLuduvoConfiguration configuration;
    LuduvoDiagnosticSettings diagnosticSettings;
    LuduvoResourceCatalog resourceCatalog;
    LuduvoBindingRegistry bindings;
    std::unique_ptr<luduvo::SchemaService> schemas;
    std::unordered_set<std::string> reportedConfigurationWarnings;
    std::shared_ptr<luduvo::ContextProvider> contextProvider;
    std::shared_ptr<luduvo::ContextHelperSession> contextHelperSession;
    std::shared_ptr<luduvo::ContextNotificationSubscription> contextNotificationSubscription;
    std::shared_ptr<int> contextCallbackLifetime;
    std::shared_ptr<std::atomic<uint64_t>> publishedSchemaRevision;
    std::shared_ptr<luduvo::ContextWarmupProgress> contextWarmup;
    mutable uint32_t selectedDefinitionLevel = 0;
    mutable LuduvoApiProfile apiProfile;
    std::unordered_set<std::string> reportedContextStates;
    std::unordered_set<std::string> openContextScripts;
    std::map<std::string, ClientLuduvoDefinitionEnvironment> definitionEnvironments;
    const std::string* matchDefinitionEnvironment(std::string_view filename) const;

    std::vector<LuduvoResolvedResourceBinding> resolveResourceBindings(
        const std::optional<std::string>& documentationSymbol, Luau::TypeId callableType);
    void reportConfigurationWarnings(std::string_view area, const std::vector<std::string>& warnings);
    void configureContext(luduvo::CaptureFeatures features);
    void subscribeContextNotifications();
    void updateContextRegistration();
    void notifyContextState(const lsp::DocumentUri& uri, bool force);
    settings::CategoryConfiguration<bool> notificationFeatures;
    luduvo::NotificationSender notificationSender(Client* client) const;
    bool notificationEnabled(std::string_view id) const;
    void sendPassiveNotification(std::string_view id, lsp::MessageType type, const std::string& message) const;
    void showManualDumpRequest(const luduvo::WorldDumpRequest& request, std::string message, std::string_view notificationId) const;
    bool startAutomaticDump(const luduvo::WorldDumpRequest& request) const;

public:
    LuduvoPlatform(const ClientLuduvoConfiguration& configuration, WorkspaceFileResolver* fileResolver, WorkspaceFolder* workspaceFolder);

    const char* getBuiltinDocumentation() const override;
    void addRequireAliases(Luau::Config& config) const override;
    std::vector<PlatformDefinitionEnvironment> getDefinitionEnvironments() const override;
    void mutateRegisteredDefinitions(Luau::GlobalTypes& globals, std::optional<nlohmann::json> metadata, const Luau::ScopePtr& scope) override;
    PlatformDefinitionConfiguration getDefinitionConfiguration() const override;
    std::vector<PlatformRequirement> getRequirements(bool platformDefinitionsActive) const override;
    void reportDefinitionLoadWarnings(Client* client, const std::vector<std::string>& warnings) const override;
    std::optional<std::string> getEnvironmentForModule(const Luau::ModuleName& moduleName) const override;
    void setupWithConfiguration(const ClientConfiguration& config) override;
    bool isLintIgnored(const Luau::LintWarning& lint) const override;
    bool diagnosticsRequireFullTypeGraphs() const override;
    std::vector<PlatformDiagnostic> collectDiagnostics(const PlatformDiagnosticContext& context) override;
    std::vector<PlatformLintRuleCompletion> getLintRuleCompletions() const override;
    void handleCompletion(const TextDocument& textDocument, const Luau::SourceModule& sourceModule, const Luau::ModulePtr& typedModule,
        const std::vector<Luau::AstNode*>& ancestry, Luau::Position position, std::vector<lsp::CompletionItem>& items) override;
    std::optional<lsp::Hover> handleTypeHover(const PlatformHoverContext& context) override;
    std::optional<lsp::MarkupContent> handleCompletionDocumentation(const PlatformCompletionDocumentationContext& context) override;
    bool isCompletionDeprecated(const Luau::ModuleName& moduleName, const Luau::AutocompleteEntry& entry) const override;
    std::optional<lsp::MarkupContent> handleSignatureHelpDocumentation(const PlatformSignatureHelpDocumentationContext& context) override;
    void handleSignatureHelp(const PlatformSignatureHelpContext& context) override;
    lsp::DocumentColorResult documentColor(const PlatformDocumentColorContext& context) override;
    lsp::ColorPresentationResult colorPresentation(const PlatformColorPresentationContext& context) override;
    void onDidChangeWatchedFiles(const lsp::FileEvent& change) override;
    void onDidOpenTextDocument(const lsp::DocumentUri& uri) override;
    void onDidCloseTextDocument(const lsp::DocumentUri& uri) override;
    void onDidChangeTextDocument(const lsp::DocumentUri& uri) override;
    std::unique_ptr<PlatformAnalysisOverlay> prepareAnalysis(const Luau::ModuleName& moduleName) override;
    bool supportsFragmentAutocomplete() const override
    {
        return !configuration.context.enabled;
    }
    void handleCodeAction(const lsp::CodeActionParams& params, std::vector<lsp::CodeAction>& items) override;
    void handleUnknownSymbolFix(const UnknownSymbolFixContext& ctx, const Luau::UnknownSymbol& unknownSymbol,
        const std::optional<lsp::Diagnostic>& diagnostic, std::vector<lsp::CodeAction>& result) override;
    std::optional<json> handleWorkspaceCommand(std::string_view command, const std::vector<json>& arguments) override;
};
