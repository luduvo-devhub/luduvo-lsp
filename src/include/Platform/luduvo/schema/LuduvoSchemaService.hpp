#pragma once
#include "Platform/LSPPlatform.hpp"
#include <atomic>
#include "Platform/luduvo/schema/LuduvoSchemaTypes.hpp"
#include "Platform/luduvo/context/LuduvoContextProvider.hpp"
#include "Platform/luduvo/LuduvoBindings.hpp"
#include "Platform/luduvo/LuduvoResourceCatalog.hpp"

namespace luduvo
{
class SchemaService
{
    WorkspaceFolder& workspace;
    // Workspace members may already be destroyed when export references are released.
    const std::string workspacePath;
    ClientLuduvoConfiguration configuration;
    bool legacyEventTables = true;
    bool modernApi = true;
    std::map<std::string, std::shared_ptr<ProjectSchemas>> projects;
    std::map<std::string, std::string> scriptProjects;
    std::shared_ptr<std::atomic<uint64_t>> publishedRevision;
    struct PublishedView
    {
        uint64_t revision;
        std::map<std::string, size_t> documentVersions;
    };
    std::map<std::string, PublishedView> publishedViews;
    std::map<std::string, WorldDumpSnapshot> snapshots;
    std::map<std::string, bool> exportReferences;
    void updateExportReference(const std::string& projectId, bool active);
    std::map<std::string, std::shared_ptr<SchemaTypes>> currentTypes;
    std::vector<std::weak_ptr<SchemaTypes>> retainedTypes;
    std::map<Luau::ModuleName, std::vector<std::shared_ptr<SchemaTypes>>> pendingTypes;
    void retainCheckedModules();
    bool synchronizing = false;
    const LuduvoBindingRegistry& bindings;
    const LuduvoResourceCatalog& resources;

public:
    SchemaService(WorkspaceFolder& workspace, ClientLuduvoConfiguration configuration, const LuduvoBindingRegistry& bindings,
        const LuduvoResourceCatalog& resources);
    ~SchemaService();
    void configure(const ClientLuduvoConfiguration& value, const LuduvoApiProfile& profile);
    void usePublishedSchemas(std::shared_ptr<std::atomic<uint64_t>> revision);
    const ProjectSchemas* indexedProject(const std::string& script) const;
    std::shared_ptr<const ProjectSchemas> synchronize(const Luau::ModuleName& moduleName);
    std::unique_ptr<PlatformAnalysisOverlay> prepare(const Luau::ModuleName& moduleName);
    void bind(const Luau::ModuleName& moduleName, const Luau::ScopePtr& scope);
    void complete(const TextDocument& document, const Luau::SourceModule& source, Luau::Position position,
        const std::vector<Luau::AstNode*>& ancestry, std::vector<lsp::CompletionItem>& items);
    std::string staleHint(const Luau::ModuleName& moduleName, const Luau::AstExpr* expression, Luau::TypeId type) const;
    std::string debug(const Luau::ModuleName& moduleName, const Luau::AstExpr* expression, Luau::TypeId type, std::string_view field = {});
    nlohmann::json inspect(const std::string& script);
    void forgetOverlay(const std::string& script);
    lsp::WorkspaceEdit removalEdits(
        const std::string& script, bool wholeProject, const std::set<std::string>& families, std::vector<std::string>& warnings);
};
} // namespace luduvo
