#pragma once

#include "LSP/ClientConfiguration.hpp"
#include "Platform/luduvo/context/LuduvoAutoDump.hpp"
#include "Platform/luduvo/context/LuduvoContextStore.hpp"

#include <memory>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace luduvo
{

inline CaptureFeatures resolveCaptureFeatures(const ClientPlatformConfiguration& configuration)
{
    return {configuration.featureEnabled("context.providers.ldv-dump"), configuration.featureEnabled("context.providers.world-dump"),
        configuration.featureEnabled("context.providers.studio-lsp"), configuration.featureEnabled("context.providers.studio-lsp.handles"),
        configuration.featureEnabled("context.providers.studio-lsp.hierarchy")};
}

struct ProjectContextCandidate
{
    ContextProject project;
    std::optional<WorldDumpSnapshot> snapshot;
    nlohmann::json captureDetails;
};

struct WorldDumpRequest
{
    std::string command;
    std::string outputPath;
    std::string projectId;
    std::string projectName;
    std::string projectDirectory;
    uint64_t worldGeneration = 0;
    DumpMethod method = DumpMethod::Auto;
    CaptureFeatures features{};
};

struct AutomaticWorldDumpResult
{
    std::string projectId;
    bool success = false;
    std::string error;
};

enum class AutomaticWorldDumpRequestStatus
{
    Started,
    AlreadyRunning,
    Failed,
};

struct ContextInferredScripts
{
    std::string projectName;
    std::vector<std::string> scripts;
};

struct ContextUpdates
{
    struct ExportUpdate
    {
        std::string projectName;
        std::string path;
        std::string notification;
        std::string error;
    };
    std::vector<ExportUpdate> exports;
    bool schemasChanged = false;
    std::vector<std::string> updatedWorlds;
    std::vector<ContextClientProject> updatedProjects;
    std::vector<ContextInferredScripts> inferredScripts;
    std::vector<ContextClientProject> staleProjects;

    bool empty() const;
};

ContextUpdates findContextUpdates(const ContextCatalog& previous, const ContextCatalog& current);

class ContextProvider
{
    ContextStore store;
    std::string workspaceDirectory;
    CaptureFeatures features;

    std::vector<ProjectContextCandidate> findAllForScript(const std::string& scriptPath, std::string* error = nullptr) const;

public:
    ContextProvider(std::string stateDirectory, std::string workspaceDirectory, CaptureFeatures features = {});
    CaptureFeatures captureFeatures() const;

    ContextStoreResult updateProjectFiles() const;
    ContextStoreResult addProject(const std::string& projectDirectory) const;
    std::vector<ContextClientProject> projectsForScripts(const std::vector<std::string>& scriptPaths, std::string* error = nullptr) const;
    std::vector<ProjectContextCandidate> findForScript(const std::string& scriptPath, std::string* error = nullptr) const;
    nlohmann::json inspect(const std::string& scriptPath) const;
    ContextStoreResult select(const std::string& scriptPath, const std::string& projectId) const;
    ContextStoreResult reset(const std::string& scriptPath) const;
    std::optional<WorldDumpRequest> createDumpRequest(const std::string& scriptPath, std::string* error = nullptr, bool allowFresh = false) const;
    std::optional<WorldDumpRequest> createProjectDumpRequest(
        const std::string& projectId, std::string* error = nullptr, bool allowFresh = false) const;
    const ContextStore& contextStore() const;
};

class ContextHelperSession;
class ContextNotificationSubscription;

void setContextHelperExecutablePath(std::string path);
std::shared_ptr<ContextHelperSession> acquireContextHelper(const ClientLuduvoConfiguration& configuration, std::string* error = nullptr);
std::shared_ptr<ContextNotificationSubscription> subscribeContextUpdates(
    const std::shared_ptr<ContextHelperSession>& session, const void* subscriber, std::function<void(const ContextUpdates&)> callback);
ContextClientUpdate updateContextClientProjects(
    const std::shared_ptr<ContextHelperSession>& session, const std::string& workspaceDirectory, const std::vector<ContextClientProject>& projects);
bool claimAutomaticDumpChoice(const std::shared_ptr<ContextHelperSession>& session, const WorldDumpRequest& request);
AutomaticWorldDumpRequestStatus requestAutomaticWorldDump(const std::shared_ptr<ContextHelperSession>& session, const WorldDumpRequest& request,
    std::function<void(const AutomaticWorldDumpResult&)> callback);

} // namespace luduvo
