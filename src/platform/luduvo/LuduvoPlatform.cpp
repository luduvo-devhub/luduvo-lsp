#include "Platform/luduvo/LuduvoPlatform.hpp"
#include "Platform/luduvo/LuduvoNotifications.hpp"
#include "Platform/luduvo/diagnostics/LuduvoDiagnosticAdapter.hpp"
#include "Platform/luduvo/diagnostics/LuduvoDiagnosticRules.hpp"
#include "Platform/luduvo/LuduvoLifecycle.hpp"
#include "Platform/luduvo/LuduvoSymbols.hpp"
#include "Platform/luduvo/LuduvoDefinitionResolver.hpp"
#include "LuduvoDefinitions.hpp"
#include "LuduvoDocumentation.hpp"
#include "LuauFileUtils.hpp"
#include "LSP/Workspace.hpp"
#include "LSP/WorkspaceFileResolver.hpp"
#include "LSP/Utils.hpp"
#include "LSP/AtomicFile.hpp"
#include "Platform/luduvo/context/LuduvoContextReport.hpp"
#include "Luau/Common.h"
#include "Luau/TypePack.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <mutex>
#include <string_view>

static constexpr const char* kServerEnvironment = "LuduvoServer";
static constexpr const char* kClientEnvironment = "LuduvoClient";
static constexpr const char* kPluginEnvironment = "LuduvoPlugin";

static bool isBuiltinDefinitionEnvironment(std::string_view name)
{
    return name == "server" || name == "client" || name == "plugin";
}
static std::string definitionEnvironmentId(std::string_view name)
{
    if (name == "server")
        return kServerEnvironment;
    if (name == "client")
        return kClientEnvironment;
    if (name == "plugin")
        return kPluginEnvironment;
    return "LuduvoCustom:" + std::string(name);
}

static std::string_view defaultDefinitionEnvironment(const ClientLuduvoDefinitionsConfiguration& definitions)
{
    if (definitions.defaultEnvironment)
        return *definitions.defaultEnvironment;
    return definitions.defaultScriptSide == LuduvoScriptSide::Client ? "client" : "server";
}

static constexpr std::string_view kAutoDumpStartedNotification = "context.autodump.started";
static constexpr std::string_view kAutoDumpFailedNotification = "context.autodump.failed";
static constexpr std::string_view kContextUpdatedNotification = "context.updated";
static constexpr std::string_view kContextFilesAddedNotification = "context.files.added";
static constexpr std::string_view kContextRefreshRequiredNotification = "context.refresh.required";
static constexpr std::string_view kContextStateNotification = "context.state";
static constexpr std::string_view kContextSelectionRequiredNotification = "context.selection.required";
static constexpr std::string_view kContextErrorNotification = "context.error";
static constexpr std::string_view kContextTrackingStartedNotification = "context.tracking.started";
static constexpr std::string_view kContextTrackingStoppedNotification = "context.tracking.stopped";
static constexpr std::string_view kDumpMethodNotification = "context.dump.choose-method";
static constexpr std::string_view kContextStaleNotification = "context.project.stale";

namespace luduvo
{
class ContextWarmupProgress : public std::enable_shared_from_this<ContextWarmupProgress>
{
    Client* client;
    const std::string stateDirectory;
    std::mutex mutex;
    struct Job
    {
        std::string name;
        lsp::ProgressToken token;
        bool started = false;
    };
    std::map<std::string, Job> jobs;

public:
    ContextWarmupProgress(Client* client, std::string stateDirectory)
        : client(client)
        , stateDirectory(std::move(stateDirectory))
    {
    }

    ~ContextWarmupProgress()
    {
        for (const auto& [_, job] : jobs)
            if (job.started)
                client->sendWorkDoneProgressEnd(job.token);
    }

    bool start(const ContextClientProject& project)
    {
        if (loadProjectSchemas(stateDirectory, project.id))
            return false;
        std::lock_guard lock(mutex);
        if (jobs.count(project.id))
            return true;
        static std::atomic<unsigned> nextToken{0};
        Job job{project.name, "luduvo/context/warmup/" + std::to_string(nextToken++)};
        const auto token = job.token;
        jobs.emplace(project.id, std::move(job));

        if (client->requestWorkDoneProgress(token, [weak = weak_from_this(), projectId = project.id, token](const auto& response)
                {
                    if (auto progress = weak.lock())
                    {
                        std::lock_guard lock(progress->mutex);
                        const auto found = progress->jobs.find(projectId);
                        if (response.error)
                        {
                            if (found != progress->jobs.end() && found->second.token == token)
                                progress->jobs.erase(found);
                            return;
                        }
                        if (found == progress->jobs.end() || !(found->second.token == token))
                        {
                            progress->client->sendWorkDoneProgressEnd(token);
                            return;
                        }
                        if (loadProjectSchemas(progress->stateDirectory, projectId))
                        {
                            progress->jobs.erase(found);
                            progress->client->sendWorkDoneProgressEnd(token);
                            return;
                        }
                        found->second.started = true;
                        progress->client->sendWorkDoneProgressBegin(token, "Preparing Luduvo project context", found->second.name);
                    }
                }))
            return true;
        jobs.erase(project.id);
        return false;
    }

    void finishReady()
    {
        std::lock_guard lock(mutex);
        for (auto it = jobs.begin(); it != jobs.end();)
        {
            if (!loadProjectSchemas(stateDirectory, it->first))
            {
                ++it;
                continue;
            }
            if (it->second.started)
                client->sendWorkDoneProgressEnd(it->second.token);
            it = jobs.erase(it);
        }
    }

    void stop(const std::string& projectId)
    {
        std::lock_guard lock(mutex);
        const auto job = jobs.extract(projectId);
        if (!job.empty() && job.mapped().started)
            client->sendWorkDoneProgressEnd(job.mapped().token);
    }
};
} // namespace luduvo

static void sendManualDumpRequest(Client* client, const luduvo::WorldDumpRequest& request, std::string message, std::string_view notificationId,
    const luduvo::NotificationSender& sender, bool force = false, const std::function<void()>& run = {})
{
    if (!request.features.allowsWorld(request.method == luduvo::DumpMethod::SavedScene))
        return;
    message += "\n" + request.command;
    std::vector<lsp::MessageActionItem> actions{{"Copy command"}, {"Copy output path"}};
    if (run)
        actions.insert(actions.begin(), {"Run now"});
    sender.request(notificationId, lsp::MessageType::Warning, message, actions,
        [client, command = request.command, outputPath = request.outputPath, run](const JsonRpcMessage& response)
        {
            if (!response.result || response.result->is_null())
                return;
            const std::string title = response.result->get<lsp::MessageActionItem>().title;
            if (title == "Run now" && run)
            {
                run();
                return;
            }
            if (title != "Copy command" && title != "Copy output path")
                return;
            client->sendNotification("$/command", json{{"command", "luduvo-lsp.copyText"}, {"data", title == "Copy command" ? command : outputPath}});
        }, force);
}

static bool isAutorunScriptPath(const std::string& path)
{
    const std::filesystem::path parent = std::filesystem::u8path(path).parent_path();
    return std::any_of(parent.begin(), parent.end(),
        [](const std::filesystem::path& segment)
        {
            std::string value = segment.generic_u8string();
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char character)
                {
                    return char(std::tolower(character));
                });
            return value == "autorun";
        });
}

LUAU_FASTFLAG(LuauSolverV2)

static bool startAutomaticDump(Client* client, const std::shared_ptr<luduvo::ContextHelperSession>& session, const std::weak_ptr<int>& lifetime,
    const luduvo::WorldDumpRequest& request, const luduvo::NotificationSender& sender);

static luduvo::DumpMethod configuredDumpMethod(std::string_view value)
{
    if (value == "savedScene")
        return luduvo::DumpMethod::SavedScene;
    if (value == "studio")
        return luduvo::DumpMethod::Studio;
    return luduvo::DumpMethod::Auto;
}

static bool chooseDumpMethod(Client* client, const std::shared_ptr<luduvo::ContextHelperSession>& session, const std::weak_ptr<int>& lifetime,
    const luduvo::WorldDumpRequest& request, const luduvo::NotificationSender& sender, std::string_view setting, bool manual,
    const std::function<bool(luduvo::DumpMethod)>& use)
{
    const auto method = luduvo::selectAllowedDumpMethod(configuredDumpMethod(setting), request.features);
    if (!method)
        return false;
    if (setting != "ask" || *method != luduvo::DumpMethod::Auto)
        return use(*method);

    if (!client->nativeDumpMethodPicker && !sender.available(kDumpMethodNotification))
        return use(*method);
    if (!manual &&
        ((!client->nativeDumpMethodPicker && !sender.enabled(kDumpMethodNotification)) || !luduvo::claimAutomaticDumpChoice(session, request)))
        return true;
    const std::string title = "Choose how to refresh project context for '" + request.projectName + "'";
    const std::string saved = "Read saved scene";
    const std::string studio = manual ? "Capture open scene in Studio" : "Open a saved copy in Studio";
    const auto handler = [lifetime, saved, studio, use](const JsonRpcMessage& response)
    {
        if (lifetime.expired() || !response.result || response.result->is_null())
            return;
        const std::string choice = response.result->is_string() ? response.result->get<std::string>() : response.result->value("title", "");
        if (choice == saved)
            use(luduvo::DumpMethod::SavedScene);
        else if (choice == studio)
            use(luduvo::DumpMethod::Studio);
    };
    if (client->nativeDumpMethodPicker)
        client->pickDumpMethod(json{{"title", title}, {"choices", {saved, studio}}}, handler);
    else
        sender.request(kDumpMethodNotification, lsp::MessageType::Info, title, {{saved}, {studio}}, handler, manual);
    return true;
}

static bool requestBackgroundDump(Client* client, const std::shared_ptr<luduvo::ContextHelperSession>& session, const std::weak_ptr<int>& lifetime,
    const luduvo::WorldDumpRequest& request, const luduvo::NotificationSender& sender, std::string_view setting)
{
    const std::weak_ptr<luduvo::ContextHelperSession> helper = session;
    return chooseDumpMethod(client, session, lifetime, request, sender, setting, false,
        [client, helper, lifetime, request, sender](luduvo::DumpMethod method)
        {
            auto session = helper.lock();
            auto selected = request;
            selected.method = method;
            if (session && startAutomaticDump(client, session, lifetime, selected, sender))
                return true;
                    if (request.features.worldDump)
                sendManualDumpRequest(client, request,
                    "Automatic refresh could not start. Run this command in Luduvo Studio:", kAutoDumpFailedNotification, sender);
            else
                sender.show(kAutoDumpFailedNotification, lsp::MessageType::Warning, "Automatic project-context refresh could not start.");
            return true;
        });
}

static std::string quoteDumpCommandArgument(std::string_view value)
{
    std::string quoted = "'";
    for (const char c : value)
    {
        if (c == '\'')
#ifdef _WIN32
            quoted += "''";
#else
            quoted += "'\\''";
#endif
        else
            quoted += c;
    }
    return quoted + "'";
}

static void handleStaleProject(Client* client, const std::weak_ptr<int>& lifetime, const std::weak_ptr<luduvo::ContextHelperSession>& session,
    const std::shared_ptr<luduvo::ContextProvider>& provider, const ClientLuduvoContextConfiguration& context,
    const luduvo::NotificationSender& sender, const luduvo::ContextClientProject& project)
{
    const auto request = provider->createProjectDumpRequest(project.id);
    if (!request)
        return;
    if (!request->features.worldDump && !request->features.savedScene)
        return;
    if (context.autoDump)
    {
        if (context.lazyRefresh)
            return;
        if (auto helper = session.lock(); helper && requestBackgroundDump(client, helper, lifetime, *request, sender, context.dumpMethod))
            return;
    }
    std::vector<lsp::MessageActionItem> actions;
    if (luduvo::selectAllowedDumpMethod(configuredDumpMethod(context.dumpMethod), request->features))
        actions.push_back({"Autodump"});
    if (request->features.worldDump)
        actions.push_back({"Redump manually"});
    sender.request(kContextStaleNotification, lsp::MessageType::Info, "Project context for '" + project.name + "' is stale.", actions,
        [client, lifetime, session, provider, sender, context, projectId = project.id](const JsonRpcMessage& response)
        {
            if (lifetime.expired() || !response.result || response.result->is_null())
                return;
            const bool manual = response.result->get<lsp::MessageActionItem>().title == "Redump manually";
            const auto request = provider->createProjectDumpRequest(projectId, nullptr, manual);
            if (!request)
                return;
            if (response.result->get<lsp::MessageActionItem>().title == "Autodump")
                if (auto helper = session.lock();
                    helper && requestBackgroundDump(client, helper, lifetime, *request, sender, context.dumpMethod))
                    return;
            sendManualDumpRequest(client, *request, "Run this command in Luduvo Studio:", kContextRefreshRequiredNotification, sender, true);
        });
}

LuduvoPlatform::LuduvoPlatform(const ClientLuduvoConfiguration& configuration, WorkspaceFileResolver* fileResolver, WorkspaceFolder* workspaceFolder)
    : LSPPlatform(fileResolver, workspaceFolder)
    , configuration(configuration)
    , definitionEnvironments(configuration.definitions.environments)
{
    for (const auto& [name, defaults] : ClientLuduvoDefinitionsConfiguration{}.environments)
    {
        auto& environment = definitionEnvironments[name];
        if (!environment.suffixes)
            environment.suffixes = defaults.suffixes;
    }
    diagnosticSettings = resolveLuduvoDiagnosticConfiguration(configuration.diagnostics).settings;
    resourceCatalog.configure(configuration);
    bindings.configure(configuration);
    if (workspaceFolder)
        schemas = std::make_unique<luduvo::SchemaService>(*workspaceFolder, configuration, bindings, resourceCatalog);
}

void LuduvoPlatform::configureContext(luduvo::CaptureFeatures features)
{
    contextCallbackLifetime.reset();
    contextNotificationSubscription.reset();
    contextProvider.reset();
    contextHelperSession.reset();
    publishedSchemaRevision.reset();
    contextWarmup.reset();
    if (schemas)
        schemas->usePublishedSchemas(nullptr);
    reportedContextStates.clear();
    if (!configuration.context.enabled || !workspaceFolder || workspaceFolder->rootUri.scheme != "file")
        return;
    contextCallbackLifetime = std::make_shared<int>(0);

    const auto root = findLuduvoProjectRoot(workspaceFolder->rootUri).value_or(workspaceFolder->rootUri);
    contextProvider = std::make_shared<luduvo::ContextProvider>(
        luduvo::defaultContextStateDirectory(configuration.directories.local, configuration.directories.context), root.fsPath(), features);
    contextProvider->updateProjectFiles();
    std::string helperError;
    contextHelperSession = luduvo::acquireContextHelper(configuration, &helperError);
    if (contextHelperSession && schemas && features.savedScene && features.worldDump && features.liveStudio &&
        workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform.featureEnabled("schema.background"))
    {
        publishedSchemaRevision = std::make_shared<std::atomic<uint64_t>>(0);
        schemas->usePublishedSchemas(publishedSchemaRevision);
        if (workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform.featureEnabled("schema.background.progress"))
            contextWarmup = std::make_shared<luduvo::ContextWarmupProgress>(workspaceFolder->client, contextProvider->contextStore().directory());
    }
    if (!contextHelperSession && !helperError.empty())
        sendPassiveNotification(kContextErrorNotification, lsp::MessageType::Warning, "Luduvo context helper is unavailable. " + helperError);
    subscribeContextNotifications();
    updateContextRegistration();
}

void LuduvoPlatform::subscribeContextNotifications()
{
    contextNotificationSubscription.reset();
    if (contextHelperSession)
    {
        Client* client = workspaceFolder->client;
        const std::weak_ptr<int> lifetime = contextCallbackLifetime;
        const auto sender = notificationSender(client);
        const std::weak_ptr<luduvo::ContextHelperSession> helperSession = contextHelperSession;
        const auto provider = contextProvider;
        const auto context = configuration.context;
        const auto schemaRevision = publishedSchemaRevision;
        const std::weak_ptr<luduvo::ContextWarmupProgress> warmup = contextWarmup;
        contextNotificationSubscription = luduvo::subscribeContextUpdates(contextHelperSession, client,
            [client, lifetime, sender, helperSession, provider, context, schemaRevision, warmup](const luduvo::ContextUpdates& updates)
            {
                if (lifetime.expired())
                    return;
                for (const auto& project : updates.staleProjects)
                    handleStaleProject(client, lifetime, helperSession, provider, context, sender, project);
                for (const auto& update : updates.exports)
                {
                    const bool failed = !update.error.empty();
                    std::string action = update.notification == "types.export.created"   ? "Created"
                                         : update.notification == "types.export.stopped" ? "Stopped updating"
                                         : failed                                        ? "Could not update"
                                                                                         : "Updated";
                    sender.show(update.notification, failed ? lsp::MessageType::Warning : lsp::MessageType::Info,
                        action + " project type exports for '" + update.projectName + "'.\n" + update.path + (failed ? "\n" + update.error : ""));
                }
                if (updates.schemasChanged)
                    if (const auto progress = warmup.lock())
                        progress->finishReady();
                if (updates.schemasChanged || !updates.updatedWorlds.empty() || !updates.updatedProjects.empty() ||
                    !updates.staleProjects.empty() || !updates.inferredScripts.empty())
                {
                    if (schemaRevision)
                        schemaRevision->fetch_add(1, std::memory_order_relaxed);
                    client->refreshWorkspaceDiagnostics();
                }
                for (const auto& project : updates.updatedProjects)
                {
                    const auto snapshot = provider->contextStore().loadWorld(project.id);
                    std::string message = "Updated project context for '" + project.name + "' from a new world dump.";
                    if (snapshot)
                        message += "\n" + luduvo::describeWorldDumpSource(*snapshot);
                    if (!provider->captureFeatures().worldDump)
                    {
                        sender.show(kContextUpdatedNotification, lsp::MessageType::Info, message);
                        continue;
                    }
                    sender.request(kContextUpdatedNotification, lsp::MessageType::Info, message, {{"Redump manually"}},
                        [client, lifetime, provider, sender, id = project.id](const JsonRpcMessage& response)
                        {
                            if (lifetime.expired() || !response.result || response.result->is_null())
                                return;
                            const auto request = provider->createProjectDumpRequest(id, nullptr, true);
                            if (request)
                                sendManualDumpRequest(
                                    client, *request, "Run this command in your open Studio session:", kContextRefreshRequiredNotification, sender, true);
                        });
                }

                size_t inferredCount = 0;
                for (const auto& project : updates.inferredScripts)
                    inferredCount += project.scripts.size();
                if (inferredCount == 1)
                {
                    const auto& inferred = updates.inferredScripts.front();
                    const std::string name = std::filesystem::u8path(inferred.scripts.front()).filename().generic_u8string();
                    sender.show(kContextFilesAddedNotification, lsp::MessageType::Info,
                        "Added '" + name + "' to project context for '" + inferred.projectName + "'.");
                }
                else if (inferredCount > 1)
                    sender.show(kContextFilesAddedNotification, lsp::MessageType::Info,
                        "Added " + std::to_string(inferredCount) + " inferred files to project context across " +
                            std::to_string(updates.inferredScripts.size()) + (updates.inferredScripts.size() == 1 ? " project." : " projects."));
            });
    }
}

void LuduvoPlatform::updateContextRegistration()
{
    if (!contextProvider || !contextHelperSession || !workspaceFolder)
        return;

    std::vector<std::string> scripts(openContextScripts.begin(), openContextScripts.end());
    std::string error;
    const std::vector<luduvo::ContextClientProject> projects = contextProvider->projectsForScripts(scripts, &error);
    if (!error.empty())
    {
        sendPassiveNotification(kContextErrorNotification, lsp::MessageType::Warning, "Luduvo project tracking could not be updated: " + error);
        return;
    }

    const luduvo::ContextClientUpdate update = luduvo::updateContextClientProjects(contextHelperSession, workspaceFolder->rootUri.fsPath(), projects);
    if (!update.result.success)
    {
        sendPassiveNotification(kContextErrorNotification, lsp::MessageType::Warning,
            "Luduvo project tracking could not be updated: " + update.result.error.value_or("unknown error"));
        return;
    }

    for (const luduvo::ContextClientProject& project : update.startedTracking)
    {
        const bool showsProgress = contextWarmup && contextWarmup->start(project);
        const bool warming = contextWarmup && !showsProgress && !luduvo::loadProjectSchemas(contextProvider->contextStore().directory(), project.id);
        sendPassiveNotification(kContextTrackingStartedNotification, lsp::MessageType::Info,
            "Started tracking Luduvo project context for '" + project.name +
                "'." + (warming ? "\nPreparing the project index in the background." : "") +
                "\nContext uses the latest save or autosave. Changes still only in Studio memory may be missing.");
    }
    for (const luduvo::ContextClientProject& project : update.stoppedTracking)
    {
        if (contextWarmup)
            contextWarmup->stop(project.id);
        sendPassiveNotification(
            kContextTrackingStoppedNotification, lsp::MessageType::Info, "Stopped tracking Luduvo project context for '" + project.name + "'.");
    }
}

luduvo::NotificationSender LuduvoPlatform::notificationSender(Client* client) const
{
    return {client, configuration.notifications, notificationFeatures};
}

bool LuduvoPlatform::notificationEnabled(std::string_view id) const
{
    return notificationSender(workspaceFolder ? workspaceFolder->client : nullptr).enabled(id);
}

void LuduvoPlatform::sendPassiveNotification(std::string_view id, lsp::MessageType type, const std::string& message) const
{
    if (!workspaceFolder)
        return;
    notificationSender(workspaceFolder->client).show(id, type, message);
}

void LuduvoPlatform::showManualDumpRequest(const luduvo::WorldDumpRequest& request, std::string message, std::string_view notificationId) const
{
    if (!workspaceFolder)
        return;
    sendManualDumpRequest(workspaceFolder->client, request, std::move(message), notificationId, notificationSender(workspaceFolder->client));
}

bool LuduvoPlatform::startAutomaticDump(const luduvo::WorldDumpRequest& request) const
{
    if (!workspaceFolder || !contextHelperSession)
        return false;
    return requestBackgroundDump(workspaceFolder->client, contextHelperSession, contextCallbackLifetime, request, notificationSender(workspaceFolder->client),
        configuration.context.dumpMethod);
}

static bool startAutomaticDump(Client* client, const std::shared_ptr<luduvo::ContextHelperSession>& session, const std::weak_ptr<int>& lifetime,
    const luduvo::WorldDumpRequest& request, const luduvo::NotificationSender& sender)
{
    const luduvo::AutomaticWorldDumpRequestStatus status = luduvo::requestAutomaticWorldDump(session, request,
        [client, lifetime, request, sender](const luduvo::AutomaticWorldDumpResult& result)
        {
            if (result.success || lifetime.expired())
                return;
            const auto message = "Project context for '" + request.projectName + "' is stale. Automatic refresh failed: " + result.error;
            if (request.features.worldDump)
            {
                auto manual = request;
                manual.method = luduvo::DumpMethod::Studio;
                sendManualDumpRequest(client, manual, message + "\nOpen that project in Luduvo Studio and run this command instead:",
                    kAutoDumpFailedNotification, sender);
            }
            else
                sender.show(kAutoDumpFailedNotification, lsp::MessageType::Warning, message);
        });
    if (status == luduvo::AutomaticWorldDumpRequestStatus::AlreadyRunning)
    {
        sender.log(
            kAutoDumpStartedNotification, lsp::MessageType::Info, "A project-context refresh for '" + request.projectName + "' is already running.");
        return true;
    }
    if (status == luduvo::AutomaticWorldDumpRequestStatus::Failed)
        return false;
    const std::string message = "Refreshing project context for '" + request.projectName +
                                "' from the latest save or newer autosave. Changes still only in Studio memory may be missing.";
    sender.show(kAutoDumpStartedNotification, lsp::MessageType::Info, message);
    return true;
}

void LuduvoPlatform::reportConfigurationWarnings(std::string_view area, const std::vector<std::string>& warnings)
{
    if (!workspaceFolder)
        return;

    std::vector<std::string> newWarnings;
    for (const std::string& warning : warnings)
        if (reportedConfigurationWarnings.insert(std::string(area) + ":" + warning).second)
            newWarnings.push_back(warning);
    if (newWarnings.empty())
        return;

    std::string message = "Some Luduvo " + std::string(area) + " configuration entries were ignored:";
    for (const std::string& warning : newWarnings)
        message += "\n- " + warning;

    notificationSender(workspaceFolder->client)
        .request("configuration.invalid", lsp::MessageType::Warning, message, {{"Open Luduvo Settings"}},
            [client = workspaceFolder->client](const JsonRpcMessage& response)
            {
                if (!response.result || response.result->is_null())
                    return;
                const auto action = response.result->get<lsp::MessageActionItem>();
                if (action.title == "Open Luduvo Settings")
                    client->sendNotification("$/command", json{{"command", "workbench.action.openSettings"}, {"data", "luau-lsp.platform.luduvo"}});
            });
}

std::vector<LuduvoResolvedResourceBinding> LuduvoPlatform::resolveResourceBindings(
    const std::optional<std::string>& documentationSymbol, Luau::TypeId callableType)
{
    std::vector<std::string> warnings;
    auto result = bindings.resolveResources(documentationSymbol, callableType, &warnings);
    result.erase(std::remove_if(result.begin(), result.end(),
                     [&](const LuduvoResolvedResourceBinding& binding)
                     {
                         if (binding.kind == "event-table" && !apiProfile.eventTables)
                             return true;
                         const LuduvoResourceGroup* group = resourceCatalog.group(binding.kind);
                         if (!group)
                         {
                             warnings.push_back("Binding for '" + binding.parameter + "' references unknown resource group '" + binding.kind + "'.");
                             return true;
                         }
                         return group->dataType != "string";
                     }),
        result.end());
    reportConfigurationWarnings("binding or resource", warnings);
    return result;
}

const char* LuduvoPlatform::getBuiltinDocumentation() const
{
    const auto& config = workspaceFolder ? workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform
                                         : ClientPlatformConfiguration{};
    if (!config.featureEnabled("documentation.luduvo"))
        return nullptr;
    const auto family = apiProfile.family;
    const LuduvoDocumentationCatalog* forced = nullptr;
    const LuduvoDocumentationCatalog* compatible = nullptr;
    const LuduvoDocumentationCatalog* oldestLegacy = nullptr;
    for (const auto& catalog : LUDUVO_DOCUMENTATION_CATALOGS)
    {
        const auto flag = config.features.categories.find("documentation.luduvo." + std::to_string(catalog.level));
        if (flag != config.features.categories.end())
        {
            if (!flag->second)
                continue;
            if (!forced || catalog.level > forced->level)
                forced = &catalog;
        }

        const auto catalogFamily = luduvoApiProfileFor(catalog.level).family;
        if (family && family != catalogFamily)
            continue;
        if ((!selectedDefinitionLevel || catalog.level <= selectedDefinitionLevel) && (!compatible || catalog.level > compatible->level))
            compatible = &catalog;
        if (catalogFamily == LuduvoDefinitionFamily::Legacy && (!oldestLegacy || catalog.level < oldestLegacy->level))
            oldestLegacy = &catalog;
    }
    if (forced)
        return forced->documentation;
    if (compatible)
        return compatible->documentation;
    if (oldestLegacy && family == LuduvoDefinitionFamily::Legacy)
        return oldestLegacy->documentation;
    return nullptr;
}

void LuduvoPlatform::addRequireAliases(Luau::Config& config) const
{
    if (!workspaceFolder || workspaceFolder->isNullWorkspace() || workspaceFolder->rootUri.scheme != "file")
        return;

    const auto root = workspaceFolder->rootUri;
    const auto add = [&](const char* name, const Uri& directory)
    {
        if (!config.aliases.find(name) && directory.isDirectory())
            config.setAlias(name, directory.fsPath(), root.fsPath());
    };
    add("scripts", findLuduvoProjectRoot(root).value_or(root).resolvePath("scripts"));
    if (config.aliases.find("luduvo") || apiProfile.family == LuduvoDefinitionFamily::Legacy)
        return;
    if (definitionEnvironmentsActive)
    {
        const auto server = workspaceFolder->frontend.getEnvironmentScope(kServerEnvironment);
        if (server->lookupType("Instance") && !server->lookupType("Entity"))
            return;
    }
    if (const auto content = resolveActiveLuduvoContent(configuration))
        add("luduvo", Uri::file(content->versionRoot).resolvePath("stdlib"));
}

static PlatformDefinitionEnvironment definitionEnvironment(std::string environmentName, std::string packageName, LuduvoDefinitionKind kind,
    const ClientLuduvoConfiguration& configuration, std::string_view embeddedDefinitions, uint32_t apiLevel,
    std::string_view projectDirectory, std::string_view workspaceDirectory)
{
    PlatformDefinitionEnvironment environment{std::move(environmentName), std::move(packageName)};
    // Luduvo's official global type files declare table aliases with plain `type`
    // rather than `export type`, but those aliases are still part of the scripting API.
    environment.exposePrivateTypes = configuration.definitions.exposePrivateTypes;
    for (auto& candidate : resolveLuduvoDefinitionCandidates(kind, configuration, embeddedDefinitions, apiLevel, projectDirectory, workspaceDirectory))
    {
        environment.candidates.push_back({std::move(candidate.label), std::move(candidate.sourceUri), std::move(candidate.source),
            std::move(candidate.error), candidate.notifyOnFailure});
    }
    return environment;
}

// Disambiguate API 58 wildcard-pair overloads from component handle overloads.
static void refineWorldQueryOverloads(const Luau::ScopePtr& scope, Luau::TypeId trueType)
{
    const auto world = scope->bindings.find(Luau::AstName("World"));
    if (world == scope->bindings.end() || !getLuduvoSymbolIdentity(world->second.documentationSymbol))
        return;
    const auto intersection = Luau::get<Luau::IntersectionType>(Luau::follow(world->second.typeId));
    if (!intersection)
        return;
    for (const auto part : intersection->parts)
    {
        const auto table = Luau::get<Luau::TableType>(Luau::follow(part));
        if (!table)
            continue;
        const auto query = table->props.find("Query");
        if (query == table->props.end() || !query->second.readTy)
            continue;
        const auto overloads = Luau::get<Luau::IntersectionType>(Luau::follow(*query->second.readTy));
        if (!overloads)
            continue;
        for (const auto overload : overloads->parts)
        {
            const auto signature = Luau::get<Luau::FunctionType>(Luau::follow(overload));
            const auto first = signature ? Luau::first(signature->argTypes) : std::nullopt;
            auto parameter = first ? Luau::getMutable<Luau::TableType>(Luau::follow(*first)) : nullptr;
            if (parameter && !parameter->name && parameter->props.count("_any"))
                parameter->props.emplace("_pair", Luau::Property::readonly(trueType));
        }
    }
}

void LuduvoPlatform::mutateRegisteredDefinitions(Luau::GlobalTypes& globals, std::optional<nlohmann::json>, const Luau::ScopePtr& scope)
{
    // Definition loading calls this for both global arenas. The scoped definitions belong to the main frontend.
    if (workspaceFolder && &globals == &workspaceFolder->frontend.globals)
    {
        if (apiProfile.supports(LuduvoApiFeature::Modern) &&
            workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform.featureEnabled("definitions.luduvo.queryOverloads"))
            refineWorldQueryOverloads(scope, workspaceFolder->frontend.builtinTypes->trueType);

        const auto deprecated = [&](const std::optional<std::string>& symbol)
        {
            if (!getLuduvoSymbolIdentity(symbol))
                return false;
            const auto* metadata = workspaceFolder->documentationMetadataForSymbol(*symbol);
            return metadata && metadata->deprecated;
        };
        Luau::DenseHashSet<Luau::TypeId> visited;
        const auto markMembers = [&](const auto& self, Luau::TypeId type) -> void
        {
            type = Luau::follow(type);
            if (!getLuduvoSymbolIdentity(type->documentationSymbol) || visited.contains(type))
                return;
            visited.insert(type);
            const auto mark = [&](auto& properties)
            {
                for (auto& [_, property] : properties)
                {
                    if (deprecated(property.documentationSymbol))
                        property.deprecated = true;
                    if (property.readTy)
                        self(self, *property.readTy);
                }
            };
            if (auto table = Luau::getMutable<Luau::TableType>(type))
                mark(table->props);
            else if (auto externType = Luau::getMutable<Luau::ExternType>(type))
                mark(externType->props);
        };
        for (auto& [_, binding] : scope->bindings)
        {
            if (deprecated(binding.documentationSymbol))
                binding.deprecated = true;
            markMembers(markMembers, binding.typeId);
        }
        for (auto& [_, binding] : scope->exportedTypeBindings)
            markMembers(markMembers, binding.type);
    }
    const auto binding = scope->lookup(Luau::AstName("handles"));
    if (auto table = binding ? Luau::getMutable<Luau::TableType>(Luau::follow(*binding)) : nullptr)
    {
        if (table->indexer)
            table->indexer->isReadOnly = true;
        for (auto& property : table->props)
            if (property.second.readTy)
                property.second.writeTy.reset();
    }
}

static const LuduvoDeclarationSnapshot* bundledDeclarationsFor(uint32_t level, std::optional<LuduvoDefinitionFamily> family)
{
    const LuduvoDeclarationSnapshot* compatible = nullptr;
    const LuduvoDeclarationSnapshot* oldestLegacy = nullptr;
    for (const auto& snapshot : LUDUVO_DECLARATION_SNAPSHOTS)
    {
        const auto snapshotFamily = luduvoApiProfileFor(snapshot.level).family;
        if (family && family != snapshotFamily)
            continue;
        if ((!level || snapshot.level <= level) && (!compatible || snapshot.level > compatible->level))
            compatible = &snapshot;
        if (snapshotFamily == LuduvoDefinitionFamily::Legacy && (!oldestLegacy || snapshot.level < oldestLegacy->level))
            oldestLegacy = &snapshot;
    }
    return compatible ? compatible : oldestLegacy;
}

std::vector<PlatformDefinitionEnvironment> LuduvoPlatform::getDefinitionEnvironments() const
{
    const auto projectDirectory = workspaceFolder && workspaceFolder->rootUri.scheme == "file" && !workspaceFolder->isNullWorkspace()
                                      ? findLuduvoProjectRoot(workspaceFolder->rootUri).value_or(workspaceFolder->rootUri).fsPath()
                                      : std::string{};
    const auto saved = projectDirectory.empty() ? std::nullopt : findSavedLuduvoApiLevel(configuration, projectDirectory);
    const uint32_t overrideLevel = configuration.definitions.scriptApiLevel;
    const uint32_t effective = overrideLevel ? overrideLevel : saved.value_or(0);
    selectedDefinitionLevel = effective;
    apiProfile = luduvoApiProfileFor(effective);
    if (effective && workspaceFolder)
    {
        const std::string origin = overrideLevel ? "configured override" : "saved project context";
        const std::string level = "Luduvo script API level " + std::to_string(effective) + " (" + origin + ")";
        workspaceFolder->client->log(logging::Level::Info, "workspace.definitions", level);
    }

    const auto workspaceDirectory = workspaceFolder && workspaceFolder->rootUri.scheme == "file" && !workspaceFolder->isNullWorkspace()
                                        ? workspaceFolder->rootUri.fsPath()
                                        : std::string{};
    const auto bundled = bundledDeclarationsFor(effective, apiProfile.family);
    const std::string_view serverDefinitions = bundled ? bundled->server : "";
    const std::string_view clientDefinitions = bundled ? bundled->client : "";
    const std::string_view pluginDefinitions = bundled && bundled->plugin ? bundled->plugin : "";
    std::vector<PlatformDefinitionEnvironment> environments;
    environments.push_back(definitionEnvironment(
        kServerEnvironment, "@luduvo/server", LuduvoDefinitionKind::Server, configuration, serverDefinitions, effective, projectDirectory, workspaceDirectory));
    environments.push_back(definitionEnvironment(
        kClientEnvironment, "@luduvo/client", LuduvoDefinitionKind::Client, configuration, clientDefinitions, effective, projectDirectory, workspaceDirectory));
    auto plugin = environments.front();
    plugin.environmentName = kPluginEnvironment;
    PlatformDefinitionEnvironment overlay{kPluginEnvironment, "@luduvo/plugin"};
    overlay.exposePrivateTypes = plugin.exposePrivateTypes;
    for (auto& candidate : resolveLuduvoPluginDefinitionCandidates(
             configuration, pluginDefinitions, effective, projectDirectory, workspaceDirectory))
        overlay.candidates.push_back({std::move(candidate.label), std::move(candidate.sourceUri), std::move(candidate.source),
            std::move(candidate.error), candidate.notifyOnFailure});
    plugin.overlays.push_back(std::move(overlay));
    environments.push_back(std::move(plugin));

    for (const auto& [name, custom] : definitionEnvironments)
    {
        if (isBuiltinDefinitionEnvironment(name))
            continue;
        const bool client = custom.base == LuduvoScriptSide::Client;
        auto environment = definitionEnvironment(definitionEnvironmentId(name), "@luduvo/custom/" + name,
            client ? LuduvoDefinitionKind::Client : LuduvoDefinitionKind::Server, configuration,
            client ? clientDefinitions : serverDefinitions, effective, projectDirectory, workspaceDirectory);
        if (!custom.file.empty())
        {
            const auto file = std::filesystem::u8path(resolvePath(custom.file));
            const auto path = (std::filesystem::u8path(workspaceDirectory) / file).lexically_normal().generic_u8string();
            auto source = Luau::FileUtils::readFile(path);
            std::optional<std::string> error;
            if (!source)
                error = "could not read " + path;
            environment.candidates.insert(environment.candidates.begin(),
                PlatformDefinitionCandidate{"configured Luduvo environment '" + name + "'", Uri::file(path), std::move(source), std::move(error), true});
        }
        environments.push_back(std::move(environment));
    }
    return environments;
}

PlatformDefinitionConfiguration LuduvoPlatform::getDefinitionConfiguration() const
{
    PlatformDefinitionConfiguration result;
    switch (configuration.definitions.globalPolicy)
    {
    case LuduvoGlobalDefinitionsPolicy::LuduvoOnly:
        result.globalPolicy = PlatformGlobalDefinitionsPolicy::PlatformOnly;
        break;
    case LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly:
        result.globalPolicy = PlatformGlobalDefinitionsPolicy::DefinitionFilesOnly;
        break;
    case LuduvoGlobalDefinitionsPolicy::PreferLuduvo:
        result.globalPolicy = PlatformGlobalDefinitionsPolicy::PreferPlatform;
        break;
    case LuduvoGlobalDefinitionsPolicy::PreferDefinitionFiles:
        result.globalPolicy = PlatformGlobalDefinitionsPolicy::PreferDefinitionFiles;
        break;
    case LuduvoGlobalDefinitionsPolicy::Combine:
        result.globalPolicy = PlatformGlobalDefinitionsPolicy::Combine;
        break;
    }
    result.conflictWinner = configuration.definitions.conflictWinner == LuduvoDefinitionConflictWinner::DefinitionFiles
                                ? PlatformDefinitionConflictWinner::DefinitionFiles
                                : PlatformDefinitionConflictWinner::Platform;
    return result;
}

std::vector<PlatformRequirement> LuduvoPlatform::getRequirements(bool platformDefinitionsActive) const
{
    if (!platformDefinitionsActive || FFlag::LuauSolverV2)
        return {};

    return {{"SolverV2", false,
        "Official Luduvo global definitions require SolverV2. Enable luau-lsp.fflags.enableNewSolver and restart the language server, or use "
        "types.definitionFiles instead.",
        {{"Open Settings", "luau-lsp.fflags.enableNewSolver", std::nullopt},
            {"Use Definition Files Only", "luau-lsp.platform.luduvo.definitions.globalPolicy", "definitionFilesOnly"}}}};
}

void LuduvoPlatform::reportDefinitionLoadWarnings(Client* client, const std::vector<std::string>& warnings) const
{
    if (warnings.empty())
        return;

    std::string message = "Could not load the active Luduvo API definitions and used a fallback. "
                          "Check luau-lsp.platform.luduvo.dataDirectory, then reload the workspace.";
    for (const std::string& warning : warnings)
        message += "\n" + warning;

    const auto& features = client->getConfiguration(workspaceFolder ? workspaceFolder->rootUri : Uri{}).platform.features;
    luduvo::NotificationSender(client, configuration.notifications, features)
        .request("definitions.fallback", lsp::MessageType::Warning, message, {{"Open Luduvo Settings"}},
            [client](const JsonRpcMessage& response)
            {
                if (!response.result || response.result->is_null())
                    return;
                const auto action = response.result->get<lsp::MessageActionItem>();
                if (action.title == "Open Luduvo Settings")
                    client->sendNotification(
                        "$/command", json{{"command", "workbench.action.openSettings"}, {"data", "luau-lsp.platform.luduvo.dataDirectory"}});
            });
}

const std::string* LuduvoPlatform::matchDefinitionEnvironment(std::string_view filename) const
{
    const std::string* match = nullptr;
    size_t longestMatch = 0;
    for (const auto& [name, environment] : definitionEnvironments)
    {
        if (!environment.suffixes)
            continue;
        for (const auto& suffix : *environment.suffixes)
        {
            const bool preferCustom = match && isBuiltinDefinitionEnvironment(*match) && !isBuiltinDefinitionEnvironment(name);
            if ((suffix.size() > longestMatch || (suffix.size() == longestMatch && preferCustom)) && endsWith(filename, toLower(suffix)))
            {
                longestMatch = suffix.size();
                match = &name;
            }
        }
    }
    return match;
}

std::optional<std::string> LuduvoPlatform::getEnvironmentForModule(const Luau::ModuleName& moduleName) const
{
    if (!definitionEnvironmentsActive)
        return std::nullopt;
    if (fileResolver)
    {
        const auto uri = fileResolver->getUri(moduleName);
        const auto filename = toLower(uri.filename());
        if (const auto* name = matchDefinitionEnvironment(filename))
            return definitionEnvironmentId(*name);
        if (uri.scheme == "file" && (filename == "init.lua" || filename == "init.luau"))
        {
            const auto file = std::filesystem::u8path(uri.fsPath());
            if (toLower(file.parent_path().parent_path().filename().u8string()) == "plugins")
                return kPluginEnvironment;
        }
    }
    const auto fallback = defaultDefinitionEnvironment(configuration.definitions);
    return definitionEnvironments.count(std::string(fallback)) ? definitionEnvironmentId(fallback) : kServerEnvironment;
}

void LuduvoPlatform::setupWithConfiguration(const ClientConfiguration& config)
{
    auto selected = config.platform.luduvo;
    selected.context.enabled &= config.platform.featureEnabled("context");
    selected.context.autoDump &= config.platform.featureEnabled("context.refresh.automatic");
    const auto captureFeatures = luduvo::resolveCaptureFeatures(config.platform);
    const bool providersChanged = contextProvider && contextProvider->captureFeatures() != captureFeatures;
    const bool defaultChanged = defaultDefinitionEnvironment(configuration.definitions) != defaultDefinitionEnvironment(selected.definitions);
    const bool contextChanged = !contextProvider || providersChanged || json(configuration.context) != json(selected.context) ||
                                json(configuration.directories) != json(selected.directories);
    const bool previousHandleTyping = notificationFeatures.resolve("schema.handles", true) && notificationFeatures.resolve("schema.handles.typing", true);
    const bool nextHandleTyping = config.platform.featureEnabled("schema.handles") && config.platform.featureEnabled("schema.handles.typing");
    const bool typingChanged =
        defaultChanged || providersChanged || configuration.context.enabled != selected.context.enabled || previousHandleTyping != nextHandleTyping;
    const bool notificationsChanged = configuration.notifications != selected.notifications || notificationFeatures != config.platform.features;
    notificationFeatures = config.platform.features;
    configuration = std::move(selected);
    if (schemas)
    {
        schemas->configure(configuration, apiProfile);
        workspaceFolder->frontend.prepareModuleScope = [this](const Luau::ModuleName& name, const Luau::ScopePtr& scope, bool)
        {
            if (const auto environment = getEnvironmentForModule(name); apiProfile.supports(LuduvoApiFeature::Modern) && environment &&
                environment->compare(0, 13, "LuduvoCustom:") != 0 &&
                scope->lookupType("Entity") && !scope->lookupType("Instance"))
            {
                const auto uri = fileResolver->getUri(name);
                const auto filename = toLower(uri.filename());
                if (*environment == kPluginEnvironment || !matchDefinitionEnvironment(filename) || isAutorunScriptPath(uri.fsPath()))
                {
                    const auto nil = workspaceFolder->frontend.builtinTypes->nilType;
                    if (scope->lookup(Luau::AstName("self")))
                        scope->bindings.insert_or_assign(Luau::Symbol(Luau::AstName("self")), Luau::Binding{nil, {}, false, {}, std::nullopt});
                    if (scope->lookup(Luau::AstName("handles")))
                        scope->bindings.insert_or_assign(Luau::Symbol(Luau::AstName("handles")), Luau::Binding{nil, {}, false, {}, std::nullopt});
                }
            }
            schemas->bind(name, scope);
        };
    }
    if (workspaceFolder)
        for (const auto& [id, enabled] : configuration.notifications.categories)
            if (enabled)
                workspaceFolder->client->setNotificationSuppressed(id, false);
    const LuduvoDiagnosticConfigurationResult diagnosticConfiguration = resolveLuduvoDiagnosticConfiguration(configuration.diagnostics);
    diagnosticSettings = diagnosticConfiguration.settings;
    for (const auto& rule : luduvo::diagnostics::rules)
        if (!apiProfile.supports(rule.metadata.api) ||
            !config.platform.featureEnabled("luduvo.diagnostics." + std::string(rule.metadata.id), rule.metadata.enabledByDefault))
            diagnosticSettings.categories.insert_or_assign(std::string(rule.metadata.id), LuduvoDiagnosticRuleLevel::Off);
    resourceCatalog.configure(configuration);
    bindings.configure(configuration, apiProfile);
    if (contextChanged)
        configureContext(captureFeatures);
    else if (notificationsChanged)
        subscribeContextNotifications();
    reportedConfigurationWarnings.clear();
    reportConfigurationWarnings("diagnostics", diagnosticConfiguration.warnings);
    const auto fallback = defaultDefinitionEnvironment(configuration.definitions);
    if (!definitionEnvironments.count(std::string(fallback)))
        reportConfigurationWarnings("definitions", {"Unknown default declaration environment '" + std::string(fallback) + "'. Using 'server'."});
    reportConfigurationWarnings("binding or resource", resourceCatalog.configurationWarnings());
    reportConfigurationWarnings("binding or resource", bindings.configurationWarnings());

    if (typingChanged && workspaceFolder)
    {
        std::vector<Luau::ModuleName> modules;
        modules.reserve(workspaceFolder->frontend.sourceNodes.size());
        for (const auto& [name, _] : workspaceFolder->frontend.sourceNodes)
            modules.push_back(name);
        for (const auto& name : modules)
            workspaceFolder->frontend.markDirty(name);
    }
}

static std::optional<std::string> commandScriptPath(const std::vector<json>& arguments)
{
    if (arguments.empty() || !arguments.front().is_object())
        return std::nullopt;
    const json& context = arguments.front();
    const auto uri = context.find("uri");
    if (uri == context.end() || !uri->is_string())
        return std::nullopt;
    const lsp::DocumentUri documentUri = lsp::DocumentUri::parse(uri->get<std::string>());
    if (documentUri.scheme != "file")
        return std::nullopt;
    return documentUri.fsPath();
}

static lsp::CodeAction contextCodeAction(std::string title, const lsp::DocumentUri& uri)
{
    lsp::CodeAction action;
    action.title = std::move(title);
    action.kind = lsp::CodeActionKind::QuickFix;
    action.command = lsp::Command{action.title, "luduvo.resolveProjectContext", {json{{"uri", uri.toString()}}}};
    return action;
}

void LuduvoPlatform::handleCodeAction(const lsp::CodeActionParams& params, std::vector<lsp::CodeAction>& items)
{
    const auto config = workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform;
    if (schemas && configuration.context.enabled && config.featureEnabled("codeActions.platform.luduvo.removeGeneratedTypes") &&
        config.featureEnabled("commands.platform.luduvo.removeGeneratedTypes") && params.context.wants(lsp::CodeActionKind::RefactorRewrite))
    {
        for (const auto& family : std::vector<std::pair<std::string, std::vector<std::string>>>{
                 {"all generated", {"handle", "event-table"}}, {"handle", {"handle"}}, {"event-table", {"event-table"}}})
            for (const bool wholeProject : {false, true})
            {
                std::vector<std::string> warnings;
                auto edit =
                    schemas->removalEdits(params.textDocument.uri.fsPath(), wholeProject, {family.second.begin(), family.second.end()}, warnings);
                if (!edit.documentChanges || edit.documentChanges->empty() || !warnings.empty())
                    continue;
                lsp::CodeAction action;
                action.title = "Remove " + family.first + " type dependencies from this " + (wholeProject ? "project" : "script");
                action.kind = lsp::CodeActionKind::RefactorRewrite;
                action.edit = std::move(edit);
                items.push_back(std::move(action));
            }
    }
    if (!configuration.context.enabled || !params.context.wants(lsp::CodeActionKind::QuickFix) || !contextProvider ||
        params.context.diagnostics.empty() || !config.featureEnabled("codeActions.platform.luduvo.resolveProjectContext") ||
        !config.featureEnabled("commands.platform.luduvo.resolveProjectContext"))
        return;
    const auto document = fileResolver->getTextDocument(params.textDocument.uri);
    if (!document)
        return;
    const std::string selectedText = document->getText(params.range);
    const bool alreadyAdded = std::any_of(items.begin(), items.end(),
        [](const lsp::CodeAction& action)
        {
            return action.command && action.command->command == "luduvo.resolveProjectContext";
        });
    if (!alreadyAdded && (selectedText == "World" || (selectedText == "self" && !isAutorunScriptPath(params.textDocument.uri.fsPath()))))
        items.push_back(contextCodeAction("Resolve Luduvo project context", params.textDocument.uri));
}

void LuduvoPlatform::handleUnknownSymbolFix(const UnknownSymbolFixContext& ctx, const Luau::UnknownSymbol& unknownSymbol,
    const std::optional<lsp::Diagnostic>& diagnostic, std::vector<lsp::CodeAction>& result)
{
    LSPPlatform::handleUnknownSymbolFix(ctx, unknownSymbol, diagnostic, result);
    if (!configuration.context.enabled || !contextProvider || unknownSymbol.context != Luau::UnknownSymbol::Binding ||
        (unknownSymbol.name != "World" && unknownSymbol.name != "self") || (unknownSymbol.name == "self" && isAutorunScriptPath(ctx.uri.fsPath())))
        return;
    lsp::CodeAction action = contextCodeAction("Resolve Luduvo project context for '" + unknownSymbol.name + "'", ctx.uri);
    if (diagnostic)
        action.diagnostics.push_back(*diagnostic);
    result.push_back(std::move(action));
}

void LuduvoPlatform::notifyContextState(const lsp::DocumentUri& uri, bool force)
{
    if (!contextProvider || uri.scheme != "file" || !workspaceFolder)
        return;

    std::string error;
    const std::vector<luduvo::ProjectContextCandidate> candidates = contextProvider->findForScript(uri.fsPath(), &error);
    if (!error.empty())
    {
        const std::string state = uri.toString() + ":error:" + error;
        if (force || reportedContextStates.insert(state).second)
            sendPassiveNotification(kContextErrorNotification, lsp::MessageType::Warning, "Luduvo project context could not be read: " + error);
        return;
    }
    if (candidates.empty())
    {
        if (force)
            sendPassiveNotification(kContextStateNotification, lsp::MessageType::Info,
                "No captured Luduvo project contains this script. Open or attach it in Luduvo Studio, then run world.dump.");
        return;
    }
    if (candidates.size() > 1)
    {
        const std::string state = uri.toString() + ":ambiguous:" + std::to_string(candidates.size());
        if (!force && !reportedContextStates.insert(state).second)
            return;
        if (!notificationEnabled(kContextSelectionRequiredNotification))
        {
            workspaceFolder->client->log(
                logging::Level::Info, "other", "This script belongs to " + std::to_string(candidates.size()) + " captured Luduvo projects.");
            return;
        }
        if (candidates.size() <= 3)
        {
            std::vector<lsp::MessageActionItem> actions;
            std::vector<std::pair<std::string, std::string>> choices;
            for (const auto& candidate : candidates)
            {
                std::string title = "Use " + candidate.project.name;
                if (!candidate.project.directory.empty())
                    title += " (" + candidate.project.directory + ")";
                actions.push_back({title});
                choices.emplace_back(std::move(title), candidate.project.id);
            }
            notificationSender(workspaceFolder->client)
                .request(kContextSelectionRequiredNotification, lsp::MessageType::Info,
                    "This script belongs to more than one captured Luduvo project. Choose the project context to use.", actions,
                    [provider = std::weak_ptr<luduvo::ContextProvider>(contextProvider), scriptPath = uri.fsPath(), choices = std::move(choices)](
                        const JsonRpcMessage& response)
                    {
                        if (!response.result || response.result->is_null())
                            return;
                        const std::string title = response.result->get<lsp::MessageActionItem>().title;
                        const auto choice = std::find_if(choices.begin(), choices.end(),
                            [&](const auto& item)
                            {
                                return item.first == title;
                            });
                        if (choice != choices.end())
                            if (const auto locked = provider.lock())
                                locked->select(scriptPath, choice->second);
                    });
        }
        else
        {
            notificationSender(workspaceFolder->client)
                .request(kContextSelectionRequiredNotification, lsp::MessageType::Info,
                    "This script belongs to " + std::to_string(candidates.size()) +
                        " captured Luduvo projects. Use Choose Luduvo Project Context to select one.",
                    {{"Choose Project Context"}},
                    [client = workspaceFolder->client, uri](const JsonRpcMessage& response)
                    {
                        if (response.result && !response.result->is_null())
                            client->sendNotification("$/command", json{{"command", "luduvo-lsp.chooseProjectContext"}, {"data", uri.toString()}});
                    });
        }
        return;
    }

    const luduvo::ContextProject& project = candidates.front().project;
    if (project.fresh)
    {
        if (force)
            sendPassiveNotification(kContextStateNotification, lsp::MessageType::Info,
                "Luduvo project context for '" + project.name + "' is current as of the last world.dump.");
        return;
    }

    const auto capture = contextProvider->captureFeatures();
    if (!capture.savedScene && !capture.worldDump)
        return;
    const std::string state = uri.toString() + ":stale:" + project.id + ":" + std::to_string(project.worldGeneration) + ":" + project.staleReason;
    if (!force && !reportedContextStates.insert(state).second)
        return;

    const auto request = contextProvider->createDumpRequest(uri.fsPath(), &error);
    if (!request)
    {
        sendPassiveNotification(kContextRefreshRequiredNotification, lsp::MessageType::Warning, "Luduvo project context needs refreshing. " + error);
        return;
    }
    if (configuration.context.autoDump && startAutomaticDump(*request))
        return;
    if (capture.worldDump)
        showManualDumpRequest(*request,
            "Luduvo project context for '" + project.name + "' is stale. Run this command in Luduvo Studio:", kContextRefreshRequiredNotification);
    else
        sendPassiveNotification(kContextRefreshRequiredNotification, lsp::MessageType::Warning,
            "Luduvo project context for '" + project.name + "' is stale. Refresh project context to read the saved scene.");
}

void LuduvoPlatform::onDidChangeWatchedFiles(const lsp::FileEvent& change)
{
    if (!contextProvider || change.uri.scheme != "file")
        return;
    const auto root = findLuduvoProjectRoot(workspaceFolder->rootUri);
    if (!root)
        return;
    const auto path = std::filesystem::u8path(change.uri.fsPath());
    const bool scriptAddedOrRemoved = change.type != lsp::FileChangeType::Changed &&
                                      (path.extension() == ".lua" || path.extension() == ".luau") &&
                                      root->resolvePath("scripts").isAncestorOf(change.uri);
    if (change.uri == root->resolvePath("project.json") || scriptAddedOrRemoved)
    {
        contextProvider->updateProjectFiles();
        updateContextRegistration();
    }
}

void LuduvoPlatform::onDidOpenTextDocument(const lsp::DocumentUri& uri)
{
    if (uri.scheme == "file")
    {
        if (contextProvider)
            if (const auto root = findLuduvoProjectRoot(workspaceFolder->rootUri);
                root && root->resolvePath("scripts").isAncestorOf(uri) && contextProvider->projectsForScripts({uri.fsPath()}).empty())
                contextProvider->updateProjectFiles();
        openContextScripts.insert(luduvo::normalizeContextPath(uri.fsPath()));
        updateContextRegistration();
    }
    notifyContextState(uri, false);
}

void LuduvoPlatform::onDidCloseTextDocument(const lsp::DocumentUri& uri)
{
    if (schemas)
        schemas->forgetOverlay(uri.fsPath());
    if (uri.scheme != "file")
        return;
    openContextScripts.erase(luduvo::normalizeContextPath(uri.fsPath()));
    updateContextRegistration();
}

void LuduvoPlatform::onDidChangeTextDocument(const lsp::DocumentUri& uri)
{
    if (schemas && !publishedSchemaRevision)
        schemas->synchronize(fileResolver->getModuleName(uri));
}

std::unique_ptr<PlatformAnalysisOverlay> LuduvoPlatform::prepareAnalysis(const Luau::ModuleName& name)
{
    if (configuration.context.lazyRefresh && fileResolver)
        notifyContextState(fileResolver->getUri(name), false);
    return schemas ? schemas->prepare(name) : nullptr;
}

std::optional<json> LuduvoPlatform::handleWorkspaceCommand(std::string_view command, const std::vector<json>& arguments)
{
    constexpr std::string_view prefix = "luduvo.";
    if (command.compare(0, prefix.size(), prefix) != 0)
        return std::nullopt;
    if (workspaceFolder &&
        !workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform.featureEnabled("commands.platform." + std::string(command)))
        return json{{"success", false}, {"error", "This Luduvo command is disabled for the workspace"}};
    const auto contextCommandEnabled = [&](std::string_view name)
    {
        return !workspaceFolder || workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform.featureEnabled(
                                       "commands.context." + std::string(name));
    };
    const std::optional<json> commandDisabled{
        json{{"success", false}, {"error", "This Luduvo context command is disabled for the workspace"}}};
    if (!configuration.context.enabled)
        return json{{"enabled", false}, {"error", "Luduvo context integration is disabled"}};
    if (!contextProvider)
        return json{{"enabled", true}, {"error", "Luduvo context is unavailable for this workspace"}};

    if (command == "luduvo.inspectProjectSchemas" && schemas)
    {
        const auto script = commandScriptPath(arguments);
        if (!script)
            return json{{"error", "A script URI is required"}};
        const auto data = schemas->inspect(*script);
        if (data.is_null())
            return json{{"error", "No unambiguous project context contains this script"}};
        const auto root = std::filesystem::u8path(contextProvider->contextStore().directory()) / "reports";
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        const auto path = (root / ("schemas-" + luduvo::schemaFingerprint(*script) + ".md")).generic_u8string();
        std::string error;
        if (ec || !writeFileAtomically(path, luduvo::renderReportMarkdown(luduvo::buildProjectSchemaReport(data)), &error))
            return json{{"error", ec ? ec.message() : error}};
        if (!workspaceFolder->client->showDocument(Uri::file(path)))
            workspaceFolder->client->sendWindowMessage(lsp::MessageType::Info, "Project schema inspection: " + path);
        return json{{"uri", Uri::file(path)}, {"schemas", data}};
    }
    if (command == "luduvo.removeGeneratedTypes" && schemas)
    {
        const auto script = commandScriptPath(arguments);
        if (!script || arguments.empty() || !arguments.front().is_object())
            return json{{"error", "A script URI is required"}};
        const auto& options = arguments.front();
        const auto families = options.value("families", std::vector<std::string>{"handle", "event-table"});
        if (families.empty())
            return json{{"error", "Select at least one type family"}};
        for (const auto& family : families)
            if (family != "handle" && family != "event-table")
                return json{{"error", "Unknown type family: " + family}};
        const auto scope = options.value("scope", std::string("script"));
        if (scope != "script" && scope != "project")
            return json{{"error", "Scope must be script or project"}};
        std::vector<std::string> warnings;
        auto edit = schemas->removalEdits(*script, scope == "project", {families.begin(), families.end()}, warnings);
        if (options.value("apply", false) && warnings.empty() && edit.documentChanges && !edit.documentChanges->empty())
            workspaceFolder->client->applyEdit({"Remove generated project type dependencies", edit});
        return json{{"edit", edit}, {"warnings", warnings}};
    }

    if (command == "luduvo.contextHelperStatus")
    {
        if (!contextCommandEnabled("status"))
            return commandDisabled;
        std::string error;
        const auto status = contextProvider->contextStore().status(&error);
        if (!status)
            return json{{"enabled", true}, {"error", std::move(error)}};
        json result = *status;
        result["enabled"] = true;
        result["configuration"] = {{"enabled", configuration.context.enabled}, {"autoDump", configuration.context.autoDump},
            {"lazyRefresh", configuration.context.lazyRefresh}, {"dumpMethod", configuration.context.dumpMethod}};
        return result;
    }

    if (command == "luduvo.addProjectContext")
    {
        if (!contextCommandEnabled("update.project"))
            return commandDisabled;
        if (arguments.empty() || !arguments.front().is_object())
            return json{{"success", false}, {"error", "The command requires a project directory"}};
        const auto directory = arguments.front().find("directory");
        if (directory == arguments.front().end() || !directory->is_string() || directory->get_ref<const std::string&>().empty())
            return json{{"success", false}, {"error", "The command requires a project directory"}};
        const luduvo::ContextStoreResult result = contextProvider->addProject(directory->get<std::string>());
        return json{{"success", result.success}, {"projectId", result.projectId}, {"error", result.error}};
    }

    if (command == "luduvo.inspectProjectContext")
    {
        if (const auto scriptPath = commandScriptPath(arguments))
        {
            if (!contextCommandEnabled("inspect.script"))
                return commandDisabled;
            return contextProvider->inspect(*scriptPath);
        }
        if (!contextCommandEnabled("inspect.overview"))
            return commandDisabled;
        std::string error;
        const auto overview = contextProvider->contextStore().overview(&error);
        if (!overview)
            return json{{"error", std::move(error)}};
        json result = *overview;
        result["kind"] = "context";
        return result;
    }

    if (command == "luduvo.cleanProjectContext" || command == "luduvo.forgetProjectContext")
    {
        if (arguments.empty() || !arguments.front().is_object())
            return json{{"success", false}, {"error", "The command requires a context subject"}};
        const json& argument = arguments.front();
        const std::string kind = argument.value("kind", "");
        const std::string operation = command == "luduvo.cleanProjectContext" ? "clean." : "forget.";
        if (!contextCommandEnabled(operation + (kind.empty() ? "overview" : kind)))
            return commandDisabled;
        const std::vector<std::string> selectors = argument.value("selectors", std::vector<std::string>{});
        const bool all = argument.value("all", false);
        const luduvo::ContextStoreResult result = command == "luduvo.cleanProjectContext"
                                                      ? contextProvider->contextStore().clean(kind, selectors, all)
                                                      : contextProvider->contextStore().forget(kind, selectors, all);
        return json{{"success", result.success}, {"affected", result.affected}, {"error", result.error}};
    }

    const auto scriptPath = commandScriptPath(arguments);
    if (!scriptPath)
        return json{{"enabled", true}, {"error", "The command requires a file URI in its first argument"}};
    if (command == "luduvo.resolveProjectContext")
    {
        notifyContextState(lsp::DocumentUri::parse(arguments.front().at("uri").get<std::string>()), true);
        return json(nullptr);
    }
    if (command == "luduvo.resetProjectContext")
    {
        const luduvo::ContextStoreResult result = contextProvider->reset(*scriptPath);
        return json{{"success", result.success}, {"error", result.error}};
    }
    if (command == "luduvo.chooseProjectContext")
    {
        const json& context = arguments.front();
        const auto projectId = context.find("projectId");
        if (projectId == context.end() || !projectId->is_string())
            return json{{"success", false}, {"error", "The command requires a projectId"}};
        const luduvo::ContextStoreResult result = contextProvider->select(*scriptPath, projectId->get<std::string>());
        return json{{"success", result.success}, {"projectId", result.projectId}, {"error", result.error}};
    }
    if (command == "luduvo.refreshProjectContext")
    {
        std::string error;
        const auto request = contextProvider->createDumpRequest(*scriptPath, &error, true);
        if (!request)
            return json{{"success", false}, {"error", error}};
        const auto setting = configuration.context.dumpMethod;
        const auto sender = notificationSender(workspaceFolder->client);
        const auto method = luduvo::selectAllowedDumpMethod(configuredDumpMethod(setting), request->features);
        if (!method)
            return json{{"success", false}, {"error", "The selected context capture provider is disabled"}};
        if ((setting == "auto" && !configuration.context.autoDump && request->features.worldDump) ||
            (*method == luduvo::DumpMethod::Studio && !sender.available(kContextRefreshRequiredNotification)))
            return json{{"success", true}, {"command", request->command}, {"outputPath", request->outputPath}, {"projectId", request->projectId}};
        const auto lifetime = std::weak_ptr<int>(contextCallbackLifetime);
        const auto helper = std::weak_ptr<luduvo::ContextHelperSession>(contextHelperSession);
        auto* client = workspaceFolder->client;
        const auto local = luduvo::defaultLuduvoLocalDirectory(configuration.directories.local);
        const auto state = contextProvider->contextStore().directory();
        const bool scheduled = chooseDumpMethod(client, contextHelperSession, lifetime, *request, sender, setting, true,
            [client, lifetime, helper, sender, request = *request, local, state](luduvo::DumpMethod method)
            {
                            auto selected = request;
                selected.method = method;
                if (method == luduvo::DumpMethod::SavedScene)
                {
                    if (!sender.available(kContextRefreshRequiredNotification))
                    {
                        if (auto session = helper.lock())
                            return ::startAutomaticDump(client, session, lifetime, selected, sender);
                        return false;
                    }
                    if (const auto source = luduvo::selectWorldDumpSource(request.projectDirectory))
                    {
                        selected.outputPath += ".scene.json";
                        const auto tool = luduvo::sceneDumperPath(luduvo::defaultLuduvoEditorPath(local));
                        const auto directory =
                            quoteDumpCommandArgument(std::filesystem::u8path(selected.outputPath).parent_path().generic_u8string());
                        selected.command =
#ifdef _WIN32
                            "[void][IO.Directory]::CreateDirectory(" + directory + "); & " + quoteDumpCommandArgument(tool) + " --json " +
                            quoteDumpCommandArgument(source->path) + " | Set-Content -Encoding utf8 " + quoteDumpCommandArgument(selected.outputPath);
#else
                            "mkdir -p " + directory + " && " + quoteDumpCommandArgument(tool) + " --json " +
                            quoteDumpCommandArgument(source->path) + " > " +
                            quoteDumpCommandArgument(selected.outputPath);
#endif
                        sendManualDumpRequest(client, selected,
                            "Run now, or run the command below in a terminal. Import an external capture with luduvo-lsp context update dump " +
                                quoteDumpCommandArgument(selected.outputPath) + " --project-directory " +
                                quoteDumpCommandArgument(request.projectDirectory) + " --state-directory " + quoteDumpCommandArgument(state) + ".",
                            kContextRefreshRequiredNotification, sender, false,
                            [client, lifetime, helper, sender, request, method]
                            {
                                if (lifetime.expired())
                                    return;
                                if (auto session = helper.lock())
                                {
                                    auto run = request;
                                    run.method = method;
                                    if (::startAutomaticDump(client, session, lifetime, run, sender))
                                        return;
                                }
                                sender.show(kContextErrorNotification, lsp::MessageType::Warning, "The context helper could not start the dump.");
                            });
                        return true;
                    }
                    sender.show(kContextErrorNotification, lsp::MessageType::Warning, "Could not locate a saved scene to capture.");
                    return false;
                }
                else if (method == luduvo::DumpMethod::Auto)
                    if (auto session = helper.lock(); session && ::startAutomaticDump(client, session, lifetime, selected, sender))
                        return true;
                sendManualDumpRequest(client, request, "Run this command in Luduvo Studio:", kContextRefreshRequiredNotification, sender);
                return true;
            });
        if (!scheduled)
            return json{{"success", false}, {"error", "Could not start the selected context capture"}};
        return json{{"success", true}, {"automatic", true}, {"projectId", request->projectId}};
    }
    return std::nullopt;
}

bool LuduvoPlatform::isLintIgnored(const Luau::LintWarning& lint) const
{
    if (lint.code == Luau::LintWarning::Code_CommentDirective && lint.text.find("unknown lint rule 'luduvo/") != std::string::npos)
        return true;

    if (lint.code != Luau::LintWarning::Code_FunctionUnused)
        return false;

    for (const LuduvoLifecycleFunction& lifecycle : luduvoLifecycleFunctions)
    {
        if (lint.text == "Function '" + std::string(lifecycle.name) + "' is never used; prefix with '_' to silence")
            return true;
    }
    return false;
}

bool LuduvoPlatform::diagnosticsRequireFullTypeGraphs() const
{
    return std::any_of(luduvo::diagnostics::rules.begin(), luduvo::diagnostics::rules.end(),
        [&](const auto& rule)
        {
            return diagnosticSettings.resolve(rule.metadata.id, LuduvoDiagnosticRuleLevel::Default) != LuduvoDiagnosticRuleLevel::Off;
        });
}

std::vector<PlatformDiagnostic> LuduvoPlatform::collectDiagnostics(const PlatformDiagnosticContext& context)
{
    return collectLuduvoPlatformDiagnostics(diagnosticSettings, context, schemas ? schemas->indexedProject(context.uri.fsPath()) : nullptr);
}

std::vector<PlatformLintRuleCompletion> LuduvoPlatform::getLintRuleCompletions() const
{
    return getLuduvoLintRuleCompletions();
}
