#include "Platform/luduvo/context/LuduvoContextProvider.hpp"

#include "LuauFileUtils.hpp"
#include "LSP/AtomicFile.hpp"
#include "Platform/luduvo/context/LuduvoContextLogs.hpp"
#include "Platform/luduvo/context/LuduvoAutoDump.hpp"
#include "Platform/luduvo/context/LuduvoProcessIdentity.hpp"
#include "Platform/luduvo/schema/LuduvoSchemaIndex.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace luduvo
{

using json = nlohmann::json;

static std::string executablePath;

bool ContextUpdates::empty() const
{
    return updatedWorlds.empty() && updatedProjects.empty() && inferredScripts.empty() && staleProjects.empty() && exports.empty() && !schemasChanged;
}

ContextUpdates findContextUpdates(const ContextCatalog& previous, const ContextCatalog& current)
{
    ContextUpdates updates;
    updates.schemasChanged = previous.projects.size() != current.projects.size();
    for (const auto& [projectId, project] : current.projects)
    {
        const auto old = previous.projects.find(projectId);
        if (old == previous.projects.end() || project.scripts != old->second.scripts)
            updates.schemasChanged = true;
        if (!project.fresh && old != previous.projects.end() && old->second.fresh)
            updates.staleProjects.push_back({projectId, project.name, project.directory});
        const uint64_t previousWorldGeneration = old == previous.projects.end() ? 0 : old->second.worldGeneration;
        if (project.worldGeneration > 0 && project.worldGeneration != previousWorldGeneration)
        {
            updates.updatedWorlds.push_back(project.name);
            updates.updatedProjects.push_back({projectId, project.name, project.directory});
        }

        const std::vector<std::string> emptyScripts;
        const std::vector<std::string>& previousScripts = old == previous.projects.end() ? emptyScripts : old->second.attachedScripts;
        std::vector<std::string> addedScripts;
        std::set_difference(project.attachedScripts.begin(), project.attachedScripts.end(), previousScripts.begin(), previousScripts.end(),
            std::back_inserter(addedScripts));
        if (!addedScripts.empty())
            updates.inferredScripts.push_back({project.name, std::move(addedScripts)});
    }
    std::sort(updates.updatedWorlds.begin(), updates.updatedWorlds.end());
    std::sort(updates.inferredScripts.begin(), updates.inferredScripts.end(),
        [](const auto& left, const auto& right)
        {
            return left.projectName < right.projectName;
        });
    return updates;
}

#ifdef _WIN32
static std::string quoteArgument(const std::string& argument)
{
    std::string result = "\"";
    size_t backslashes = 0;
    for (char character : argument)
    {
        if (character == '\\')
            ++backslashes;
        else if (character == '"')
        {
            result.append(backslashes * 2 + 1, '\\');
            result.push_back('"');
            backslashes = 0;
        }
        else
        {
            result.append(backslashes, '\\');
            backslashes = 0;
            result.push_back(character);
        }
    }
    result.append(backslashes * 2, '\\');
    result.push_back('"');
    return result;
}
#endif

static bool spawnHelper(const std::vector<std::string>& arguments)
{
    if (executablePath.empty())
        return false;
#ifdef _WIN32
    std::string commandLine = quoteArgument(executablePath);
    for (const std::string& argument : arguments)
        commandLine += " " + quoteArgument(argument);
    std::wstring wideCommand = Luau::FileUtils::fromUtf8(commandLine);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(
        nullptr, wideCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &startup, &process);
    if (!created)
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
#else
    const pid_t process = fork();
    if (process < 0)
        return false;
    if (process == 0)
    {
        if (setsid() < 0)
            _exit(127);
        const pid_t helper = fork();
        if (helper < 0)
            _exit(127);
        if (helper > 0)
            _exit(0);
        const int nullDescriptor = open("/dev/null", O_RDWR);
        if (nullDescriptor >= 0)
        {
            dup2(nullDescriptor, STDIN_FILENO);
            dup2(nullDescriptor, STDOUT_FILENO);
            dup2(nullDescriptor, STDERR_FILENO);
            if (nullDescriptor > STDERR_FILENO)
                close(nullDescriptor);
        }
        std::vector<char*> values;
        values.push_back(const_cast<char*>(executablePath.c_str()));
        for (const std::string& argument : arguments)
            values.push_back(const_cast<char*>(argument.c_str()));
        values.push_back(nullptr);
        execv(executablePath.c_str(), values.data());
        _exit(127);
    }
    int status = 0;
    return waitpid(process, &status, 0) == process && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

class ContextHelperSession
{
    ContextStore store;
    std::string leasePath;
    bool helperStarted = false;
    std::atomic<bool> stopping = false;
    std::thread monitor;
    std::vector<std::thread> dumpWorkers;
    std::mutex subscriberMutex;
    std::mutex dumpMutex;
    std::unordered_set<std::string> activeDumps;
    std::map<std::string, uint64_t> promptedDumps;
    std::string editorPath;
    ProcessIdentity processIdentity;
    ContextCatalog lastCatalog;
    struct Subscriber
    {
        size_t references = 0;
        std::function<void(const ContextUpdates&)> callback;
    };
    std::map<const void*, Subscriber> subscribers;

    std::filesystem::path dumpLockPath(const std::string& projectId) const
    {
        return std::filesystem::u8path(store.controlDirectory()) / ("autodump-" + projectId + ".lock");
    }

    AutomaticWorldDumpRequestStatus acquireDumpLock(const std::string& projectId)
    {
        const std::filesystem::path lock = dumpLockPath(projectId);
        for (size_t attempt = 0; attempt < 2; ++attempt)
        {
            std::error_code error;
            if (std::filesystem::create_directories(lock, error))
            {
                if (writeProcessIdentity((lock / "owner.json").generic_u8string(), processIdentity))
                    return AutomaticWorldDumpRequestStatus::Started;
                std::filesystem::remove_all(lock, error);
                return AutomaticWorldDumpRequestStatus::Failed;
            }
            auto owner = readProcessIdentity((lock / "owner.json").generic_u8string());
            if (!owner)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                owner = readProcessIdentity((lock / "owner.json").generic_u8string());
            }
            if (owner && isProcessAlive(*owner))
                return AutomaticWorldDumpRequestStatus::AlreadyRunning;
            std::filesystem::remove_all(lock, error);
        }
        return AutomaticWorldDumpRequestStatus::Failed;
    }

    void monitorCatalog()
    {
        ContextLogReader helperLogs(store.directory());
        bool catalogUnavailable = false;
        bool helperUnavailable = false;
        const auto helperGrace = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        std::set<std::string> previousTracked;
        const auto startedAt = schemaTimeNow();
        std::map<std::string, ProjectSchemas> previousExports;
        while (!stopping)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            if (stopping)
                break;
            helperLogs.poll();
            const bool available = store.helperRunning();
            if (!available && !helperUnavailable && std::chrono::steady_clock::now() > helperGrace)
            {
                logging::write(logging::Level::Warning, "context.tracking", "Shared helper is no longer running: " + store.directory());
                helperUnavailable = true;
            }
            else if (available && helperUnavailable)
            {
                logging::write(logging::Level::Info, "context.tracking", "Shared helper is running again: " + store.directory());
                helperUnavailable = false;
            }
            std::string readError;
            const auto current = store.load(&readError);
            if (!current)
            {
                if (!catalogUnavailable)
                    logging::write(logging::Level::Error, "context.snapshots", "Cannot read catalog: " + readError);
                catalogUnavailable = true;
                continue;
            }
            if (catalogUnavailable)
                logging::write(logging::Level::Info, "context.snapshots", "Catalog readable again");
            catalogUnavailable = false;
            ContextUpdates updates = findContextUpdates(lastCatalog, *current);
            std::set<std::string> tracked;
            if (const auto source = readSharedFile(leasePath))
            {
                try
                {
                    const auto registration = json::parse(*source).get<ContextClientRegistration>();
                    for (const auto& workspace : registration.workspaces)
                        for (const auto& project : workspace.second)
                            tracked.insert(project.id);
                }
                catch (const json::exception&)
                {
                    continue;
                }
            }
            for (const auto& id : tracked)
            {
                if (const auto schema = loadProjectSchemas(store.directory(), id))
                {
                    const auto old = previousExports.find(id);
                    if (old == previousExports.end() || nlohmann::json(old->second) != nlohmann::json(*schema))
                        updates.schemasChanged = true;
                    std::string notification;
                    if (!schema->exportError.empty() && (old == previousExports.end() || old->second.exportError != schema->exportError))
                        notification = schema->exportError.find("conflict:") == 0 ? "types.export.conflict" : "types.export.failed";
                    else if (schema->exportedAt &&
                             (old == previousExports.end() ? schema->exportedAt >= startedAt : schema->exportedAt != old->second.exportedAt))
                        notification = old == previousExports.end() || !old->second.exportedAt ? "types.export.created" : "types.export.updated";
                    else if (schema->exportState == "not configured" && old != previousExports.end() && old->second.exportState == "up to date")
                        notification = "types.export.stopped";
                    if (!notification.empty())
                        updates.exports.push_back({schema->projectName, schema->exportPath, notification, schema->exportError});
                    previousExports[id] = *schema;
                }
                const auto project = current->projects.find(id);
                if (previousTracked.count(id) || project == current->projects.end() || project->second.fresh)
                    continue;
                const auto existing = std::find_if(updates.staleProjects.begin(), updates.staleProjects.end(),
                    [&](const auto& candidate)
                    {
                        return candidate.id == id;
                    });
                if (existing == updates.staleProjects.end())
                    updates.staleProjects.push_back({id, project->second.name, project->second.directory});
            }
            updates.staleProjects.erase(std::remove_if(updates.staleProjects.begin(), updates.staleProjects.end(),
                                            [&](const auto& project)
                                            {
                                                return !tracked.count(project.id);
                                            }),
                updates.staleProjects.end());
            previousTracked = std::move(tracked);
            for (const auto& project : updates.staleProjects)
                logging::write(logging::Level::Info, "context.snapshots",
                    "Project " + project.id + " became stale: " + current->projects.at(project.id).staleReason);
            for (const auto& project : updates.updatedWorlds)
                logging::write(logging::Level::Info, "context.snapshots", "Accepted new snapshot for " + project);
            lastCatalog = *current;
            if (updates.empty())
                continue;

            std::vector<std::function<void(const ContextUpdates&)>> callbacks;
            {
                std::lock_guard guard(subscriberMutex);
                for (const auto& [_, subscriber] : subscribers)
                    callbacks.push_back(subscriber.callback);
            }
            for (const auto& callback : callbacks)
                callback(updates);
        }
    }

public:
    ContextHelperSession(std::string stateDirectory, std::string commandsLog, std::string editorPath, const ClientLuduvoConfiguration& configuration)
        : store(std::move(stateDirectory))
        , editorPath(std::move(editorPath))
    {
        lastCatalog = store.load().value_or(ContextCatalog{});
        const auto identity = currentProcessIdentity();
        if (!identity)
            return;
        processIdentity = *identity;
        for (const auto& [projectId, project] : lastCatalog.projects)
        {
            const std::filesystem::path lock = dumpLockPath(projectId);
            auto owner = readProcessIdentity((lock / "owner.json").generic_u8string());
            if (!owner && std::filesystem::exists(lock))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                owner = readProcessIdentity((lock / "owner.json").generic_u8string());
            }
            if (owner && isProcessAlive(*owner))
                continue;
            std::error_code error;
            std::filesystem::remove_all(lock, error);
            if (!project.directory.empty())
                recoverAutomaticWorldDumpAutosave(project.directory);
        }
        leasePath = Luau::FileUtils::joinPaths(store.leasesDirectory(), std::to_string(identity->processId) + ".lease");
        const ContextClientUpdate registration = store.updateClientProjects(identity->processId, identity->startToken, {}, {});
        if (!registration.result.success)
            return;
        const auto helperOwner = readProcessIdentity(store.ownerPath());
        if (helperOwner && isProcessAlive(*helperOwner))
            logging::write(logging::Level::Info, "context.tracking", "Reusing shared helper PID " + std::to_string(helperOwner->processId));
        const auto settingsPath =
            (std::filesystem::u8path(store.controlDirectory()) / ("schema-settings-" + std::to_string(identity->processId) + ".json"))
                .generic_u8string();
        std::string settingsError;
        std::error_code directoryError;
        std::filesystem::create_directories(std::filesystem::u8path(store.controlDirectory()), directoryError);
        if (directoryError)
        {
            logging::write(logging::Level::Error, "context.schemas", "Could not create helper settings directory: " + directoryError.message());
            return;
        }
        if (!writeFileAtomically(settingsPath, nlohmann::json{{"luau-lsp.platform.luduvo", configuration}}.dump(), &settingsError))
        {
            logging::write(logging::Level::Error, "context.schemas", "Could not provide helper settings: " + settingsError);
            return;
        }
        helperStarted = spawnHelper({"context", "run", "--state-directory", store.directory(), "--commands-log", std::move(commandsLog),
            "--idle-timeout", "30", "--relay-logs", "--settings", settingsPath});
        logging::write(helperStarted ? logging::Level::Info : logging::Level::Error, "context.tracking",
            std::string(helperStarted ? "Registered LSP; requested shared helper: " : "Could not start shared helper: ") + store.directory());
        if (helperStarted)
            monitor = std::thread(
                [this]
                {
                    monitorCatalog();
                });
    }

    ~ContextHelperSession()
    {
        logging::write(logging::Level::Info, "context.tracking", "LSP context session shutting down: " + store.directory());
        stopping = true;
        if (monitor.joinable())
            monitor.join();
        for (std::thread& worker : dumpWorkers)
            if (worker.joinable())
                worker.join();
        std::error_code error;
        std::filesystem::remove(std::filesystem::u8path(leasePath), error);
        logging::write(error ? logging::Level::Warning : logging::Level::Debug, "context.tracking",
            error ? "Could not remove client registration: " + error.message() : "Client registration removed: " + leasePath);
    }

    bool started() const
    {
        return helperStarted;
    }

    void subscribe(const void* key, std::function<void(const ContextUpdates&)> callback)
    {
        std::lock_guard guard(subscriberMutex);
        Subscriber& subscriber = subscribers[key];
        if (subscriber.references++ == 0)
            subscriber.callback = std::move(callback);
    }

    void unsubscribe(const void* key)
    {
        std::lock_guard guard(subscriberMutex);
        const auto subscriber = subscribers.find(key);
        if (subscriber != subscribers.end() && --subscriber->second.references == 0)
            subscribers.erase(subscriber);
    }

    ContextClientUpdate updateProjects(const std::string& workspaceDirectory, const std::vector<ContextClientProject>& projects)
    {
        const auto result = store.updateClientProjects(processIdentity.processId, processIdentity.startToken, workspaceDirectory, projects);
        for (const auto& project : result.startedTracking)
            logging::write(logging::Level::Info, "context.tracking", "Started tracking " + project.id + " at " + project.directory);
        for (const auto& project : result.stoppedTracking)
            logging::write(logging::Level::Info, "context.tracking", "Stopped tracking " + project.id);
        if (!result.result.success)
            logging::write(
                logging::Level::Error, "context.tracking", "Could not update registration: " + result.result.error.value_or("unknown error"));
        return result;
    }

    bool claimDumpChoice(const WorldDumpRequest& request)
    {
        std::lock_guard guard(dumpMutex);
        if (activeDumps.count(request.projectId))
            return false;
        auto [entry, inserted] = promptedDumps.emplace(request.projectId, request.worldGeneration);
        if (!inserted && entry->second == request.worldGeneration)
            return false;
        entry->second = request.worldGeneration;
        return true;
    }

    AutomaticWorldDumpRequestStatus requestDump(const WorldDumpRequest& request, std::function<void(const AutomaticWorldDumpResult&)> callback)
    {
        std::lock_guard guard(dumpMutex);
        if (!activeDumps.insert(request.projectId).second)
        {
            logging::write(logging::Level::Debug, "context.refresh", "Coalesced refresh for " + request.projectId);
            return AutomaticWorldDumpRequestStatus::AlreadyRunning;
        }
        logging::write(logging::Level::Info, "context.refresh", "Refresh requested for " + request.projectId);
        const AutomaticWorldDumpRequestStatus lock = acquireDumpLock(request.projectId);
        if (lock != AutomaticWorldDumpRequestStatus::Started)
        {
            activeDumps.erase(request.projectId);
            return lock;
        }
        dumpWorkers.emplace_back(
            [this, request, callback = std::move(callback)]
            {
                // Coalesce edits arriving in a short burst before launching Studio.
                for (int step = 0; step < 5 && !stopping; ++step)
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                const AutoDumpResult result = runAutomaticWorldDump(
                    {request.projectId, request.projectDirectory, request.outputPath, editorPath, std::chrono::seconds(45), request.method,
                        request.features},
                    &stopping);
                AutoDumpResult published = result;
                if (published.success && published.snapshot)
                {
                    const ContextStoreResult update = store.updateWorldForProject(std::move(*published.snapshot), request.projectId);
                    if (!update.success)
                    {
                        published.success = false;
                        published.error = update.error.value_or("the world dump could not be published");
                    }
                }
                {
                    std::lock_guard guard(dumpMutex);
                    activeDumps.erase(request.projectId);
                }
                std::error_code error;
                std::filesystem::remove_all(dumpLockPath(request.projectId), error);
                if (callback && !stopping)
                    callback({request.projectId, published.success, published.error});
            });
        return AutomaticWorldDumpRequestStatus::Started;
    }
};

class ContextNotificationSubscription
{
    std::shared_ptr<ContextHelperSession> session;
    const void* subscriber;

public:
    ContextNotificationSubscription(std::shared_ptr<ContextHelperSession> session, const void* subscriber)
        : session(std::move(session))
        , subscriber(subscriber)
    {
    }

    ~ContextNotificationSubscription()
    {
        session->unsubscribe(subscriber);
    }
};

ContextProvider::ContextProvider(std::string stateDirectory, std::string workspaceDirectory, CaptureFeatures features)
    : store(std::move(stateDirectory))
    , workspaceDirectory(normalizeContextPath(workspaceDirectory))
    , features(features)
{
}

CaptureFeatures ContextProvider::captureFeatures() const
{
    return features;
}

ContextStoreResult ContextProvider::updateProjectFiles() const
{
    return store.updateProjectFiles(workspaceDirectory);
}

ContextStoreResult ContextProvider::addProject(const std::string& projectDirectory) const
{
    return store.updateProjectFiles(projectDirectory);
}

std::vector<ContextClientProject> ContextProvider::projectsForScripts(const std::vector<std::string>& scriptPaths, std::string* error) const
{
    const auto catalog = store.load(error);
    if (!catalog)
        return {};

    std::map<std::string, ContextClientProject> projects;
    for (const std::string& path : scriptPaths)
    {
        const auto indexed = catalog->scriptProjects.find(normalizeContextPath(path));
        if (indexed == catalog->scriptProjects.end())
            continue;
        for (const std::string& projectId : indexed->second)
        {
            const auto project = catalog->projects.find(projectId);
            if (project != catalog->projects.end())
                projects.emplace(projectId, ContextClientProject{
                    projectId, project->second.name, project->second.directory, features.liveStudio, features.studioHandles, features.studioHierarchy});
        }
    }

    std::vector<ContextClientProject> result;
    result.reserve(projects.size());
    for (auto& [_, project] : projects)
        result.push_back(std::move(project));
    return result;
}

std::vector<ProjectContextCandidate> ContextProvider::findAllForScript(const std::string& scriptPath, std::string* error) const
{
    std::vector<ProjectContextCandidate> result;
    const auto catalog = store.load(error);
    if (!catalog)
        return result;
    const std::string normalized = normalizeContextPath(scriptPath);
    const auto indexed = catalog->scriptProjects.find(normalized);
    if (indexed == catalog->scriptProjects.end())
        return result;

    for (const std::string& projectId : indexed->second)
    {
        const auto project = catalog->projects.find(projectId);
        if (project == catalog->projects.end())
            continue;
        nlohmann::json captureDetails;
        auto snapshot = store.resolveWorld(project->second, &captureDetails, features);
        auto resolvedProject = project->second;
        if (resolvedProject.fresh && captureDetails.at("fields").at("hierarchy").is_null())
        {
            resolvedProject.fresh = false;
            resolvedProject.staleReason = "No enabled provider has a current world snapshot.";
        }
        if (snapshot && !resolvedProject.fresh)
        {
            if (snapshot->scriptHandles.empty() && snapshot->liveChildren.empty())
                snapshot.reset();
            else
                snapshot->instances.clear();
        }
        result.push_back({std::move(resolvedProject), std::move(snapshot), std::move(captureDetails)});
    }
    return result;
}

std::vector<ProjectContextCandidate> ContextProvider::findForScript(const std::string& scriptPath, std::string* error) const
{
    std::vector<ProjectContextCandidate> candidates = findAllForScript(scriptPath, error);
    if (candidates.size() <= 1)
        return candidates;

    const auto catalog = store.load(error);
    if (!catalog)
        return {};
    const std::string normalized = normalizeContextPath(scriptPath);
    const auto workspaceSelections = catalog->workspaceScriptSelections.find(workspaceDirectory);
    if (workspaceSelections != catalog->workspaceScriptSelections.end())
    {
        const auto selected = workspaceSelections->second.find(normalized);
        if (selected != workspaceSelections->second.end())
        {
            const auto candidate = std::find_if(candidates.begin(), candidates.end(),
                [&](const ProjectContextCandidate& item)
                {
                    return item.project.id == selected->second;
                });
            if (candidate != candidates.end())
                return {*candidate};
        }
    }

    return candidates;
}

json ContextProvider::inspect(const std::string& scriptPath) const
{
    std::string error;
    const std::vector<ProjectContextCandidate> candidates = findAllForScript(scriptPath, &error);
    json result = {{"script", normalizeContextPath(scriptPath)}, {"candidates", json::array()}};
    const auto catalog = store.load();
    if (!error.empty())
        result["error"] = error;
    for (const ProjectContextCandidate& candidate : candidates)
    {
        json item = candidate.project;
        item["captures"] = candidate.captureDetails;
        item["selected"] = false;
        if (catalog)
        {
            const auto workspaceSelections = catalog->workspaceScriptSelections.find(workspaceDirectory);
            if (workspaceSelections != catalog->workspaceScriptSelections.end())
            {
                const auto selected = workspaceSelections->second.find(normalizeContextPath(scriptPath));
                item["selected"] = selected != workspaceSelections->second.end() && selected->second == candidate.project.id;
            }
        }
        if (const auto schemas = loadProjectSchemas(store.directory(), candidate.project.id))
            item["schemas"] = *schemas;
        if (candidate.snapshot)
            if (const auto handles = candidate.snapshot->scriptHandles.find(normalizeContextPath(scriptPath));
                handles != candidate.snapshot->scriptHandles.end())
                item["handles"] = handles->second;
        item["hasSnapshot"] = candidate.snapshot.has_value();
        if (candidate.snapshot)
        {
            item["snapshot"] = worldDumpMetadata(*candidate.snapshot);
            item["tick"] = item.at("snapshot").at("tick");
            item["instanceCount"] = candidate.snapshot->instances.size();
        }
        result["candidates"].push_back(std::move(item));
    }
    return result;
}

ContextStoreResult ContextProvider::select(const std::string& scriptPath, const std::string& projectId) const
{
    logging::write(logging::Level::Debug, "context.tracking", "Selecting " + projectId + " for " + scriptPath);
    return store.selectProjectForScript(workspaceDirectory, scriptPath, projectId);
}

ContextStoreResult ContextProvider::reset(const std::string& scriptPath) const
{
    logging::write(logging::Level::Debug, "context.tracking", "Resetting context selection for " + scriptPath);
    return store.resetProjectForScript(workspaceDirectory, scriptPath);
}

std::optional<WorldDumpRequest> ContextProvider::createDumpRequest(const std::string& scriptPath, std::string* error, bool allowFresh) const
{
    const std::vector<ProjectContextCandidate> candidates = findForScript(scriptPath, error);
    if (candidates.size() != 1)
    {
        if (error && error->empty())
            *error = candidates.empty() ? "no project context contains this script" : "more than one project context contains this script";
        return std::nullopt;
    }
    return createProjectDumpRequest(candidates[0].project.id, error, allowFresh);
}

std::optional<WorldDumpRequest> ContextProvider::createProjectDumpRequest(const std::string& projectId, std::string* error, bool allowFresh) const
{
    const auto catalog = store.load(error);
    if (!catalog)
        return std::nullopt;
    const auto project = catalog->projects.find(projectId);
    const auto current = project != catalog->projects.end() && project->second.fresh && !allowFresh ? store.loadWorld(projectId) : std::nullopt;
    if (project == catalog->projects.end() || (current && features.allowsWorld(current->sceneFormat != 0)))
    {
        if (error)
            *error = "the project is missing or already has a current world dump";
        return std::nullopt;
    }
    const std::filesystem::path output = std::filesystem::u8path(store.directory()) / "projects" / projectId / "world.dump.txt";
    const std::string outputPath = output.generic_u8string();
    return WorldDumpRequest{"world.dump " + outputPath, outputPath, projectId, project->second.name, project->second.directory,
        project->second.worldGeneration, DumpMethod::Auto, features};
}

const ContextStore& ContextProvider::contextStore() const
{
    return store;
}

void setContextHelperExecutablePath(std::string path)
{
    executablePath = normalizeContextPath(path);
}

std::shared_ptr<ContextHelperSession> acquireContextHelper(const ClientLuduvoConfiguration& configuration, std::string* error)
{
    static std::mutex registryMutex;
    static std::map<std::string, std::weak_ptr<ContextHelperSession>> registry;
    if (executablePath.empty())
    {
        if (error)
            *error = "the language-server executable path is unavailable";
        return {};
    }
    const std::string stateDirectory = defaultContextStateDirectory(configuration.directories.local, configuration.directories.context);
    std::lock_guard guard(registryMutex);
    if (auto existing = registry[stateDirectory].lock())
        return existing;
    const std::string editorPath = defaultLuduvoEditorPath(defaultLuduvoLocalDirectory(configuration.directories.local));
    auto session =
        std::make_shared<ContextHelperSession>(stateDirectory, defaultCommandsLogPath(configuration.directories.roaming), editorPath, configuration);
    if (!session->started())
    {
        if (error)
            *error = "the helper process could not be started";
        return {};
    }
    registry[stateDirectory] = session;
    return session;
}

ContextClientUpdate updateContextClientProjects(
    const std::shared_ptr<ContextHelperSession>& session, const std::string& workspaceDirectory, const std::vector<ContextClientProject>& projects)
{
    if (!session)
        return {{false, std::nullopt, "the context helper is unavailable", 0}, {}, {}};
    return session->updateProjects(workspaceDirectory, projects);
}

std::shared_ptr<ContextNotificationSubscription> subscribeContextUpdates(
    const std::shared_ptr<ContextHelperSession>& session, const void* subscriber, std::function<void(const ContextUpdates&)> callback)
{
    if (!session || !subscriber)
        return {};
    session->subscribe(subscriber, std::move(callback));
    return std::make_shared<ContextNotificationSubscription>(session, subscriber);
}

bool claimAutomaticDumpChoice(const std::shared_ptr<ContextHelperSession>& session, const WorldDumpRequest& request)
{
    return session && session->claimDumpChoice(request);
}

AutomaticWorldDumpRequestStatus requestAutomaticWorldDump(const std::shared_ptr<ContextHelperSession>& session, const WorldDumpRequest& request,
    std::function<void(const AutomaticWorldDumpResult&)> callback)
{
    return session ? session->requestDump(request, std::move(callback)) : AutomaticWorldDumpRequestStatus::Failed;
}

} // namespace luduvo
