#include "LSP/LanguageServer.hpp"
#include "Flags.hpp"
#include "Luau/TimeTrace.h"

#include <string>
#include <variant>
#include <exception>
#include <algorithm>

#include "LSP/Uri.hpp"
#include "LSP/DocumentationParser.hpp"
#include "LSP/Diagnostics.hpp"
#include "Platform/luduvo/LuduvoDefinitionResolver.hpp"
#include "Platform/luduvo/LuduvoSlang.hpp"

LUAU_FASTFLAG(LuauSolverV2)

#ifdef LSP_BUILD_WITH_SENTRY
// sentry.h pulls in <windows.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif
#define SENTRY_BUILD_STATIC 1
#include <sentry.h>
#endif

#define ASSERT_PARAMS(params, method) \
    if (!params) \
        throw json_rpc::JsonRpcException(lsp::ErrorCode::InvalidParams, "params not provided for " method);

LanguageServer::LanguageServer(LSPClient* aClient, std::optional<Luau::Config> aDefaultConfig)
    : client(aClient)
    , defaultConfig(std::move(aDefaultConfig))
    , nullWorkspace(std::make_shared<WorkspaceFolder>(client, "$NULL_WORKSPACE", Uri(), defaultConfig, true))
{
    messageProcessorThread = Thread(
        [this]
        {
            while (auto message = popMessage())
                handleMessage(*message);
        });
}

/// Finds the workspace which the file belongs to.
/// If no workspace is found, the file is attached to the null workspace
WorkspaceFolderPtr LanguageServer::findWorkspace(const lsp::DocumentUri& file, bool shouldInitialize)
{
    if (file == nullWorkspace->rootUri)
    {
        if (shouldInitialize)
            nullWorkspace->lazyInitialize();
        return nullWorkspace;
    }

    WorkspaceFolderPtr bestWorkspace;
    for (const auto& workspace : workspaceFolders)
    {
        if (file == workspace->rootUri)
        {
            bestWorkspace = workspace;
            break;
        }
        if (workspace->rootUri.isAncestorOf(file) &&
            (!bestWorkspace || workspace->rootUri.path.size() > bestWorkspace->rootUri.path.size()))
            bestWorkspace = workspace;
    }

    const bool isScript = file.scheme == "file" && (file.extension() == ".lua" || file.extension() == ".luau");
    if (shouldInitialize && isScript && (!bestWorkspace || bestWorkspace->rootUri == file))
    {
        // Give loose scripts from different places separate definition environments.
        const auto& configurationUri = bestWorkspace ? bestWorkspace->rootUri : nullWorkspace->rootUri;
        const auto config = client->getConfiguration(configurationUri);
        if (config.platform.type == LSPPlatformConfig::Luduvo)
            if (const auto root = findLuduvoProjectRoot(file); root && *root != file)
            {
                const auto existing = std::find_if(workspaceFolders.begin(), workspaceFolders.end(),
                    [&](const auto& workspace)
                    {
                        return workspace->rootUri == *root;
                    });
                if (existing != workspaceFolders.end())
                    bestWorkspace = *existing;
                else
                {
                    client->configStore.try_emplace(*root, config);
                    bestWorkspace = std::make_shared<WorkspaceFolder>(client, root->filename(), *root, defaultConfig, true);
                    bestWorkspace->hasConfiguration = true;
                    workspaceFolders.push_back(bestWorkspace);
                }
            }
    }

    if (bestWorkspace)
    {
        if (shouldInitialize)
            bestWorkspace->lazyInitialize();
        return bestWorkspace;
    }

    client->sendTrace("cannot find workspace for " + file.toString());
    if (shouldInitialize)
        nullWorkspace->lazyInitialize();
    return nullWorkspace;
}

lsp::ServerCapabilities LanguageServer::getServerCapabilities()
{
    lsp::ServerCapabilities capabilities;
    // Text Document Sync
    lsp::TextDocumentSyncOptions textDocumentSyncOptions;
    textDocumentSyncOptions.openClose = true;
    textDocumentSyncOptions.change = lsp::TextDocumentSyncKind::Incremental;
    textDocumentSyncOptions.save = {/* includeText= */ false};
    capabilities.textDocumentSync = textDocumentSyncOptions;
    // Completion
    std::vector<std::string> completionTriggerCharacters{".", ":", "'", "\"", "/", "\n"}; // \n is used to trigger end completion
    lsp::CompletionOptions::CompletionItem completionItem{/* labelDetailsSupport: */ true};
    capabilities.completionProvider = {completionTriggerCharacters, std::nullopt, /* resolveProvider: */ false, completionItem};
    // Hover Provider
    capabilities.hoverProvider = true;
    // Signature Help
    std::vector<std::string> signatureHelpTriggerCharacters{"(", ","};
    capabilities.signatureHelpProvider = {signatureHelpTriggerCharacters};
    // Go To Declaration Provider
    capabilities.declarationProvider = false; // TODO: does this apply to Luau?
    // Go To Definition Provider
    capabilities.definitionProvider = true;
    // Go To Type Definition Provider
    capabilities.typeDefinitionProvider = true;
    // Go To Implementation Provider
    capabilities.implementationProvider = false; // TODO: does this apply to Luau?
    // Find References Provider
    capabilities.referencesProvider = true;
    // Document Symbol Provider
    capabilities.documentSymbolProvider = true;
    // Color Provider
    capabilities.colorProvider = true;
    // Document Link Provider
    capabilities.documentLinkProvider = {false};
    // Code Action Provider
    capabilities.codeActionProvider = {
        std::vector<lsp::CodeActionKind>{
            lsp::CodeActionKind::QuickFix,
            lsp::CodeActionKind::RefactorExtract,
            lsp::CodeActionKind::RefactorInline,
            lsp::CodeActionKind::Source,
            lsp::CodeActionKind::SourceOrganizeImports,
        },
        /* resolveProvider: */ true,
    };
    // Rename Provider
    capabilities.renameProvider = true;
    // Folding Range Provider
    capabilities.foldingRangeProvider = true;
    // Inlay Hint Provider
    capabilities.inlayHintProvider = true;
    // Diagnostics Provider
    capabilities.diagnosticProvider = {"luau", /* interFileDependencies: */ true, /* workspaceDiagnostics: */ true};
    // Workspace Symbols Provider
    capabilities.workspaceSymbolProvider = true;
    capabilities.executeCommandProvider =
        lsp::ExecuteCommandOptions{{"luduvo.addProjectContext", "luduvo.inspectProjectContext", "luduvo.chooseProjectContext",
            "luduvo.refreshProjectContext", "luduvo.resetProjectContext", "luduvo.resolveProjectContext", "luduvo.contextHelperStatus",
            "luduvo.cleanProjectContext", "luduvo.forgetProjectContext", "luduvo.inspectProjectSchemas", "luduvo.removeGeneratedTypes"}};
    // Call Hierarchy Provider
    capabilities.callHierarchyProvider = true;
    // Semantic Tokens Provider
    capabilities.semanticTokensProvider = {
        {
            std::vector<lsp::SemanticTokenTypes>(std::begin(lsp::SemanticTokenTypesList), std::end(lsp::SemanticTokenTypesList)),
            std::vector<lsp::SemanticTokenModifiers>(std::begin(lsp::SemanticTokenModifiersList), std::end(lsp::SemanticTokenModifiersList)),
        },
        /* range: */ false,
        /* full: */ true,
    };
    // Document On Type Formatting Provider
    capabilities.documentOnTypeFormattingProvider = lsp::DocumentOnTypeFormattingOptions{"{", std::nullopt};
    // Workspaces
    lsp::WorkspaceFoldersServerCapabilities workspaceFolderCapabilities{true, false};
    capabilities.workspace = lsp::WorkspaceCapabilities{workspaceFolderCapabilities};
    return capabilities;
}

void LanguageServer::onRequest(const id_type& id, const std::string& method, std::optional<json> baseParams)
{
    LUAU_TIMETRACE_SCOPE("LanguageServer::onRequest", "LSP");
    LUAU_TIMETRACE_ARGUMENT("method", method.c_str());
    const std::string logCategory = method == "textDocument/hover"                                              ? "requests.hover"
                                    : method == "textDocument/completion" || method == "completionItem/resolve" ? "requests.completion"
                                    : method == "textDocument/signatureHelp"                                    ? "requests.signatureHelp"
                                                                                                                : "requests";
    logging::Operation operation(logCategory, method + " request " + json(id).dump());

    // Handle request
    // If a request has been sent before the server is initialized, we should error
    if (!isInitialized && method != "initialize")
        throw JsonRpcException(lsp::ErrorCode::ServerNotInitialized, "server not initialized");
    // If we received a request after a shutdown, then we error with InvalidRequest
    if (shutdownRequested)
        throw JsonRpcException(lsp::ErrorCode::InvalidRequest, "server is shutting down");

    std::shared_ptr<Luau::FrontendCancellationToken> cancellationToken;
    {
        std::unique_lock guard(messagesMutex);
        if (const auto& it = cancellationTokens.find(id); it != cancellationTokens.end())
            cancellationToken = it->second;
    }

    if (cancellationToken && cancellationToken->requested())
        throw JsonRpcException(lsp::ErrorCode::RequestCancelled, "request cancelled by client");

    Response response;

    if (method == "initialize")
    {
        response = onInitialize(JSON_REQUIRED_PARAMS(baseParams, "initialize"));
    }
    else if (method == "shutdown")
    {
        // NO-OP: shutdown is processed on the main loop
        LUAU_ASSERT(false);
    }
    else if (method == "textDocument/completion")
    {
        ASSERT_PARAMS(baseParams, "textDocument/completion")
        auto params = baseParams->get<lsp::CompletionParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->completion(params, cancellationToken);
    }
    else if (method == "textDocument/documentLink")
    {
        response = documentLink(JSON_REQUIRED_PARAMS(baseParams, "textDocument/documentLink"));
    }
    else if (method == "textDocument/hover")
    {
        ASSERT_PARAMS(baseParams, "textDocument/hover")
        auto params = baseParams->get<lsp::HoverParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->hover(params, cancellationToken);
    }
    else if (method == "textDocument/signatureHelp")
    {
        ASSERT_PARAMS(baseParams, "textDocument/signatureHelp")
        auto params = baseParams->get<lsp::SignatureHelpParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->signatureHelp(params, cancellationToken);
    }
    else if (method == "textDocument/definition")
    {
        ASSERT_PARAMS(baseParams, "textDocument/definition")
        auto params = baseParams->get<lsp::DefinitionParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->gotoDefinition(params, cancellationToken);
    }
    else if (method == "textDocument/typeDefinition")
    {
        ASSERT_PARAMS(baseParams, "textDocument/typeDefinition")
        auto params = baseParams->get<lsp::TypeDefinitionParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->gotoTypeDefinition(params, cancellationToken);
    }
    else if (method == "textDocument/references")
    {
        ASSERT_PARAMS(baseParams, "textDocument/references")
        auto params = baseParams->get<lsp::ReferenceParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->references(params, cancellationToken);
    }
    else if (method == "textDocument/rename")
    {
        ASSERT_PARAMS(baseParams, "textDocument/rename")
        auto params = baseParams->get<lsp::RenameParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->rename(params, cancellationToken);
    }
    else if (method == "textDocument/documentSymbol")
    {
        response = documentSymbol(JSON_REQUIRED_PARAMS(baseParams, "textDocument/documentSymbol"));
    }
    else if (method == "textDocument/codeAction")
    {
        ASSERT_PARAMS(baseParams, "textDocument/codeAction")
        auto params = baseParams->get<lsp::CodeActionParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->codeAction(params, cancellationToken);
    }
    else if (method == "codeAction/resolve")
    {
        ASSERT_PARAMS(baseParams, "codeAction/resolve")
        auto action = baseParams->get<lsp::CodeAction>();
        if (action.data && action.data->contains("uri"))
        {
            auto uri = lsp::DocumentUri::parse(action.data->at("uri").get<std::string>());
            auto workspace = findWorkspace(uri);
            response = workspace->codeActionResolve(action, cancellationToken);
        }
        else
        {
            response = action;
        }
    }
    else if (method == "textDocument/semanticTokens/full")
    {
        ASSERT_PARAMS(baseParams, "textDocument/semanticTokens/full")
        auto params = baseParams->get<lsp::SemanticTokensParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->semanticTokens(params, cancellationToken);
    }
    else if (method == "textDocument/inlayHint")
    {
        ASSERT_PARAMS(baseParams, "textDocument/inlayHint")
        auto params = baseParams->get<lsp::InlayHintParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->inlayHint(params, cancellationToken);
    }
    else if (method == "textDocument/documentColor")
    {
        response = documentColor(JSON_REQUIRED_PARAMS(baseParams, "textDocument/documentColor"));
    }
    else if (method == "textDocument/colorPresentation")
    {
        response = colorPresentation(JSON_REQUIRED_PARAMS(baseParams, "textDocument/colorPresentation"));
    }
    else if (method == "textDocument/prepareCallHierarchy")
    {
        ASSERT_PARAMS(baseParams, "textDocument/prepareCallHierarchy")
        auto params = baseParams->get<lsp::CallHierarchyPrepareParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->prepareCallHierarchy(params, cancellationToken);
    }
    else if (method == "callHierarchy/incomingCalls")
    {
        ASSERT_PARAMS(baseParams, "callHierarchy/incomingCalls")
        auto params = baseParams->get<lsp::CallHierarchyIncomingCallsParams>();
        auto workspace = findWorkspace(params.item.uri);
        response = workspace->callHierarchyIncomingCalls(params);
    }
    else if (method == "callHierarchy/outgoingCalls")
    {
        ASSERT_PARAMS(baseParams, "callHierarchy/outgoingCalls")
        auto params = baseParams->get<lsp::CallHierarchyOutgoingCallsParams>();
        auto workspace = findWorkspace(params.item.uri);
        response = workspace->callHierarchyOutgoingCalls(params);
    }
    else if (method == "textDocument/foldingRange")
    {
        ASSERT_PARAMS(baseParams, "textDocument/foldingRange")
        auto params = baseParams->get<lsp::FoldingRangeParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->foldingRange(params);
    }
    else if (method == "textDocument/diagnostic")
    {
        ASSERT_PARAMS(baseParams, "textDocument/diagnostic")
        auto params = baseParams->get<lsp::DocumentDiagnosticParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        if (client->capabilities.workspace && client->capabilities.workspace->diagnostics &&
            client->capabilities.workspace->diagnostics->refreshSupport)
            if (auto syntax = workspace->pendingDefinitionDiagnostics(params.textDocument.uri))
            {
                const auto document = workspace->fileResolver.getTextDocument(params.textDocument.uri);
                scheduleDiagnostics(params.textDocument.uri, workspace, document->version(), PendingDiagnosticKind::Refresh);
                client->sendResponse(id, *syntax);
                return;
            }
        response = workspace->documentDiagnostics(params, cancellationToken);
    }
    else if (method == "textDocument/onTypeFormatting")
    {
        ASSERT_PARAMS(baseParams, "textDocument/onTypeFormatting")
        auto params = baseParams->get<lsp::DocumentOnTypeFormattingParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->onTypeFormatting(params);
    }
    else if (method == "workspace/diagnostic")
    {
        // This request has partial request support.
        // If workspaceDiagnostic returns nothing, then we don't signal a response (as data will be sent as progress notifications)
        if (auto report = workspaceDiagnostic(JSON_REQUIRED_PARAMS(baseParams, "workspace/diagnostic")))
        {
            response = report;
        }
        else
        {
            client->workspaceDiagnosticsRequestId = id;
            return;
        }
    }
    else if (method == "workspace/symbol")
    {
        ASSERT_PARAMS(baseParams, "workspace/symbol")
        auto params = baseParams->get<lsp::WorkspaceSymbolParams>();

        std::vector<lsp::WorkspaceSymbol> result;
        for (auto& workspace : workspaceFolders)
        {
            auto report = workspace->workspaceSymbol(params);
            if (report)
                result.insert(result.end(), std::make_move_iterator(report->begin()), std::make_move_iterator(report->end()));
        }
        response = result;
    }
    else if (method == "workspace/executeCommand")
    {
        ASSERT_PARAMS(baseParams, "workspace/executeCommand")
        const auto params = baseParams->get<lsp::ExecuteCommandParams>();
        std::optional<lsp::DocumentUri> targetUri;
        if (!params.arguments.empty() && params.arguments.front().is_object())
        {
            const json& context = params.arguments.front();
            if (const auto uri = context.find("uri"); uri != context.end() && uri->is_string())
                targetUri = lsp::DocumentUri::parse(uri->get<std::string>());
        }

        std::vector<WorkspaceFolderPtr> candidates;
        if (targetUri)
            candidates.push_back(findWorkspace(*targetUri));
        else
            candidates = workspaceFolders;
        if (candidates.empty())
            candidates.push_back(nullWorkspace);

        bool handled = false;
        for (const WorkspaceFolderPtr& workspace : candidates)
        {
            if (!client->getConfiguration(workspace->rootUri).platform.featureEnabled("commands.platform"))
                continue;
            workspace->lazyInitialize();
            if (!workspace->platform)
                continue;
            if (auto result = workspace->platform->handleWorkspaceCommand(params.command, params.arguments))
            {
                response = std::move(*result);
                handled = true;
                break;
            }
        }
        if (!handled)
            throw JsonRpcException(lsp::ErrorCode::InvalidParams, "unsupported workspace command: " + params.command);
    }
    else if (method == "luau-lsp/bytecode")
    {
        ASSERT_PARAMS(baseParams, "luau-lsp/bytecode")
        auto params = baseParams->get<lsp::BytecodeParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->bytecode(params);
    }
    else if (method == "luau-lsp/compilerRemarks")
    {
        ASSERT_PARAMS(baseParams, "luau-lsp/compilerRemarks")
        auto params = baseParams->get<lsp::CompilerRemarksParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->compilerRemarks(params);
    }
    else if (method == "luau-lsp/codeGen")
    {
        ASSERT_PARAMS(baseParams, "luau-lsp/codeGen")
        auto params = baseParams->get<lsp::CodegenParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->codeGen(params);
    }
    else if (method == "luau-lsp/requireGraph")
    {
        ASSERT_PARAMS(baseParams, "luau-lsp/requireGraph")
        auto params = baseParams->get<lsp::RequireGraphParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        response = workspace->requireGraph(params);
    }
    else if (method == "luau-lsp/debug/viewInternalSource")
    {
        ASSERT_PARAMS(baseParams, "luau-lsp/debug/viewInternalSource")
        auto params = baseParams->get<lsp::InternalSourceParams>();
        auto workspace = findWorkspace(params.textDocument.uri);
        if (!client->getConfiguration(workspace->rootUri).platform.featureEnabled("debug.internalSource"))
            throw JsonRpcException(lsp::ErrorCode::RequestFailed, "Viewing internal source is disabled for this workspace");
        auto textDocument = workspace->fileResolver.getTextDocument(params.textDocument.uri);
        if (!textDocument)
            throw JsonRpcException(lsp::ErrorCode::RequestFailed, "No managed text document for " + params.textDocument.uri.toString());
        response = textDocument->getText();
    }
    else
    {
        throw JsonRpcException(lsp::ErrorCode::MethodNotFound, "method not found / supported: " + method);
    }

    client->sendResponse(id, response);
}

void LanguageServer::onNotification(const std::string& method, std::optional<json> params)
{
    LUAU_TIMETRACE_SCOPE("LanguageServer::onNotification", "LSP");
    LUAU_TIMETRACE_ARGUMENT("method", method.c_str());

    // Handle notification
    // If a notification is sent before the server is initialized or after a shutdown is requested (unless its exit), we should
    // drop it
    if ((!isInitialized || shutdownRequested) && method != "exit")
        return;

    if (method == "exit")
    {
        // Exit the process loop
        std::exit(shutdownRequested ? 0 : 1);
    }
    else if (method == "initialized")
    {
        onInitialized(JSON_REQUIRED_PARAMS(params, "initialized"));
    }
    else if (method == "$/setTrace")
    {
        client->setTrace(JSON_REQUIRED_PARAMS(params, "$/setTrace"));
    }
    else if (method == "$/cancelRequest")
    {
        // NO-OP: cancellation is handled in main loop
    }
    else if (method == "$/flushTimeTrace")
    {
#if defined(LUAU_ENABLE_TIME_TRACE)
        Luau::TimeTrace::getThreadContext().flushEvents();
#endif
    }
    else if (method == "textDocument/didOpen")
    {
        onDidOpenTextDocument(JSON_REQUIRED_PARAMS(params, "textDocument/didOpen"));
    }
    else if (method == "textDocument/didChange")
    {
        onDidChangeTextDocument(JSON_REQUIRED_PARAMS(params, "textDocument/didChange"));
    }
    else if (method == "textDocument/didSave")
    {
        onDidSaveTextDocument(JSON_REQUIRED_PARAMS(params, "textDocument/didSave"));
    }
    else if (method == "textDocument/didClose")
    {
        onDidCloseTextDocument(JSON_REQUIRED_PARAMS(params, "textDocument/didClose"));
    }
    else if (method == "workspace/didChangeConfiguration")
    {
        onDidChangeConfiguration(JSON_REQUIRED_PARAMS(params, "workspace/didChangeConfiguration"));
    }
    else if (method == "workspace/didChangeWorkspaceFolders")
    {
        onDidChangeWorkspaceFolders(JSON_REQUIRED_PARAMS(params, "workspace/didChangeWorkspaceFolders"));
    }
    else if (method == "workspace/didChangeWatchedFiles")
    {
        onDidChangeWatchedFiles(JSON_REQUIRED_PARAMS(params, "workspace/didChangeWatchedFiles"));
    }
    else
    {
        bool handled = false;
        for (auto& workspace : workspaceFolders)
        {
            if (workspace->platform && workspace->platform->handleNotification(method, params))
                handled = true;
        }

        if (!handled)
            client->log(logging::Level::Warning, "server.communication", "unknown notification method: " + method);
    }
}

bool LanguageServer::allWorkspacesReceivedConfiguration() const
{
    for (auto& workspace : workspaceFolders)
    {
        if (!workspace->hasConfiguration)
            return false;
    }

    return true;
}

void LanguageServer::clearCancellationToken(const json_rpc::JsonRpcMessage& msg)
{
    if (!msg.is_request())
        return;

    std::unique_lock guard(messagesMutex);
    if (const auto& it = cancellationTokens.find(*msg.id); it != cancellationTokens.end())
        cancellationTokens.erase(it);
}

static bool notificationRequiresWorkspace(std::string_view method)
{
    return Luau::startsWith(method, "textDocument/") || Luau::startsWith(method, "workspace/");
}

static std::string id_to_string(const json_rpc::id_type& id)
{
    if (auto str = std::get_if<std::string>(&id))
        return *str;
    else if (auto num = std::get_if<int>(&id))
        return std::to_string(*num);
    else
    {
        LUAU_ASSERT(!"Unhandled ID type");
        return "<unknown>"; // this function is only used for debugging purposes, so having a fallback is fine
    }
}

void LanguageServer::handleMessage(const json_rpc::JsonRpcMessage& msg)
{
    try
    {
        if (msg.is_request())
        {
            if (isInitialized && !allWorkspacesReceivedConfiguration())
            {
                client->sendTrace("workspaces not configured, postponing message: " + msg.method.value());
                configPostponedMessages.emplace_back(msg);
                return;
            }

            client->sendTrace("Server now processing " + *msg.method + " (" + id_to_string(*msg.id) + ")");
            onRequest(msg.id.value(), msg.method.value(), msg.params);
            clearCancellationToken(msg);
        }
        else if (msg.is_response())
        {
            client->sendTrace("Server now processing response to request " + (msg.id ? id_to_string(*msg.id) : "<no id>"));
            client->handleResponse(msg);

            // Receiving configuration is always at the end of a response. Now we can check to see if we can process any postponed messages
            if (!configPostponedMessages.empty() && allWorkspacesReceivedConfiguration())
            {
                client->sendTrace("workspaces configured, handling postponed messages");
                for (const auto& postponedMessage : configPostponedMessages)
                    handleMessage(postponedMessage);
                configPostponedMessages.clear();
                client->sendTrace("workspaces configured, handling postponed COMPLETED");
            }
        }
        else if (msg.is_notification())
        {
            if (isInitialized && !allWorkspacesReceivedConfiguration() && notificationRequiresWorkspace(msg.method.value()))
            {
                client->sendTrace("workspaces not configured, postponing notification: " + msg.method.value());
                configPostponedMessages.emplace_back(msg);
                return;
            }

            client->sendTrace("Server now processing notification: " + *msg.method);
            onNotification(msg.method.value(), msg.params);
        }
        else
        {
            throw JsonRpcException(lsp::ErrorCode::InvalidRequest, "invalid json-rpc message");
        }
    }
    catch (const JsonRpcException& e)
    {
        client->sendError(msg.id, e);
        clearCancellationToken(msg);
    }
    catch (const std::exception& e)
    {
#ifdef LSP_BUILD_WITH_SENTRY
        sentry_value_t event = sentry_value_new_event();
        sentry_value_t exc = sentry_value_new_exception("CaughtException", e.what());
        sentry_value_set_stacktrace(exc, NULL, 0);
        sentry_value_set_by_key(exc, "handled", sentry_value_new_bool(true));
        sentry_event_add_exception(event, exc);
        sentry_capture_event(event);
#endif
        client->sendError(msg.id, JsonRpcException(lsp::ErrorCode::InternalError, e.what()));
        clearCancellationToken(msg);
    }
}

std::optional<json_rpc::JsonRpcMessage> LanguageServer::popMessage()
{
    std::unique_lock guard(messagesMutex);

    while (messages.empty() && !shutdownRequested)
    {
        const auto next = std::min_element(pendingEditDiagnostics.begin(), pendingEditDiagnostics.end(),
            [](const auto& a, const auto& b)
            {
                return a.second.due < b.second.due;
            });
        if (next == pendingEditDiagnostics.end())
        {
            messagesCv.wait(guard);
            continue;
        }
        if (messagesCv.wait_until(guard, next->second.due) != std::cv_status::timeout || !messages.empty() || shutdownRequested)
            continue;

        auto pending = pendingEditDiagnostics.extract(next);
        guard.unlock();
        const auto& edit = pending.mapped();
        if (auto workspace = edit.workspace.lock())
        {
            const auto document = workspace->fileResolver.getTextDocument(pending.key());
            if (document && document->version() == edit.version)
            {
                try
                {
                    switch (edit.kind)
                    {
                    case PendingDiagnosticKind::Open:
                        workspace->pushDiagnostics(pending.key(), edit.version);
                        break;
                    case PendingDiagnosticKind::Edit:
                        workspace->publishEditDiagnostics(pending.key(), edit.version, edit.dependents);
                        break;
                    case PendingDiagnosticKind::Refresh:
                        workspace->documentDiagnostics(lsp::DocumentDiagnosticParams{{pending.key()}}, nullptr);
                        client->refreshWorkspaceDiagnostics();
                        break;
                    }
                }
                catch (const std::exception& e)
                {
                    client->log(logging::Level::Error, "requests.diagnostics", e.what());
                }
            }
        }
        guard.lock();
    }

    if (shutdownRequested)
        return std::nullopt;

    auto message = messages.front();
    messages.pop();
    return message;
}

void LanguageServer::processInputLoop()
{
    std::string jsonString;
    while (std::cin)
    {
        if (client->readRawMessage(jsonString))
        {
            std::optional<id_type> id = std::nullopt;
            try
            {
                // Parse the input
                auto msg = json_rpc::parse(jsonString);
                id = msg.id;

                if (msg.is_request() && msg.method == "shutdown")
                {
                    shutdown();
                    client->sendResponse(*id, {});
                }
                else if (msg.is_notification() && msg.method == "exit")
                {
                    // Exit the process loop
                    std::exit(shutdownRequested ? 0 : 1);
                }
                else if (shutdownRequested)
                {
                    client->sendError(msg.id, JsonRpcException(lsp::ErrorCode::InvalidRequest, "server is shutting down"));
                }
                else
                {
                    {
                        std::unique_lock guard(messagesMutex);
                        if (msg.is_request())
                            cancellationTokens[*msg.id] = std::make_shared<Luau::FrontendCancellationToken>();
                        else if (msg.is_notification() && msg.method == "$/cancelRequest")
                        {
                            ASSERT_PARAMS(msg.params, "$/cancelRequest")
                            auto params = msg.params->get<lsp::CancelParams>();
                            if (const auto& it = cancellationTokens.find(params.id); it != cancellationTokens.end())
                                it->second->cancel();

                            client->sendTrace("Processed cancellation for " + msg.params->dump());
                            continue;
                        }
                        messages.push(std::move(msg));
                    }

                    messagesCv.notify_one();
                }
            }
            catch (const json::exception& e)
            {
                client->sendError(id, JsonRpcException(lsp::ErrorCode::ParseError, e.what()));
            }
        }
    }
}

bool LanguageServer::requestedShutdown()
{
    std::unique_lock lock(messagesMutex);
    return shutdownRequested;
}

// Dispatch handlers
lsp::InitializeResult LanguageServer::onInitialize(const lsp::InitializeParams& params)
{
    LUAU_TIMETRACE_SCOPE("LanguageServer::onInitialize", "LSP");

    // Set provided settings
    client->sendTrace("client capabilities: " + json(params.capabilities).dump(), std::nullopt);
    client->capabilities = params.capabilities;
    client->traceMode = params.trace;

    // Set FFlags
    if (params.initializationOptions.has_value())
    {
        try
        {
            InitializationOptions options = params.initializationOptions.value();
            client->nativeDumpMethodPicker = options.nativeDumpMethodPicker;
            if (options.configurationSection && !options.configurationSection->empty())
                client->configurationSection = *options.configurationSection;
            if (!options.fflags.empty())
            {
                registerFastFlags(
                    options.fflags,
                    [this](const std::string& message)
                    {
                        client->log(logging::Level::Error, "server.lifecycle", message);
                    },
                    [this](const std::string& message)
                    {
                        client->log(logging::Level::Info, "server.lifecycle", message);
                    });
            }
        }
        catch (const json::exception& err)
        {
            client->log(logging::Level::Error, "server.configuration", std::string("Failed to parse initialization options: ") + err.what());
        }
    }

    // Update the solver mode for null workspace after FFlags are configured
    nullWorkspace->frontend.setLuauSolverMode(FFlag::LuauSolverV2 ? Luau::SolverMode::New : Luau::SolverMode::Old);

    // Configure workspaces
    if (params.workspaceFolders.has_value())
    {
        for (auto& folder : params.workspaceFolders.value())
        {
            workspaceFolders.push_back(std::make_shared<WorkspaceFolder>(client, folder.name, folder.uri, defaultConfig, true));
        }
    }
    else if (params.rootUri.has_value())
    {
        workspaceFolders.push_back(std::make_shared<WorkspaceFolder>(client, "$ROOT", params.rootUri.value(), defaultConfig, true));
    }

    isInitialized = true;
    lsp::InitializeResult result;
    result.capabilities = getServerCapabilities();
    result.serverInfo = lsp::InitializeResult::ServerInfo{LSP_NAME, LSP_VERSION};

    // Position Encoding
    if (client->capabilities.general && client->capabilities.general->positionEncodings && !client->capabilities.general->positionEncodings->empty())
    {
        auto& encodings = *client->capabilities.general->positionEncodings;
        if (encodings[0] == lsp::PositionEncodingKind::UTF8 || encodings[0] == lsp::PositionEncodingKind::UTF16)
            positionEncoding() = encodings[0];
    }
    result.capabilities.positionEncoding = positionEncoding();
    client->log(logging::Level::Info, "server.lifecycle", "negotiated position encoding: " + json(positionEncoding()).dump());

    client->sendTrace("server capabilities:" + json(result).dump(), std::nullopt);
    return result;
}

void LanguageServer::startSlangExport(const Uri& workspace, const ClientConfiguration& config)
{
    if ((workspace == Uri() && !workspaceFolders.empty()) || slangExports.count(workspace))
        return;
    if (auto task = luduvo::startSlangExport(config.platform, workspace, client); task.valid())
        slangExports.emplace(workspace, std::move(task));
}

void LanguageServer::startSlangExportsWithGlobalConfiguration()
{
    startSlangExport(nullWorkspace->rootUri, client->globalConfig);
    for (const auto& folder : workspaceFolders)
        startSlangExport(folder->rootUri, client->globalConfig);
}

void LanguageServer::onInitialized([[maybe_unused]] const lsp::InitializedParams& params)
{
    LUAU_TIMETRACE_SCOPE("LanguageServer::onInitialized", "LSP");

    // Client received result of initialize
    client->log(logging::Level::Info, "server.lifecycle", "server initialized!");
    client->log(logging::Level::Info, "server.lifecycle", "trace level: " + json(client->traceMode).dump());

    // Handle configuration responses
    client->configChangedCallback = [&](const lsp::DocumentUri& workspaceUri, const ClientConfiguration& config, const ClientConfiguration* oldConfig)
    {
        auto workspace = findWorkspace(workspaceUri, /* shouldInitialize = */ false);

        workspace->hasConfiguration = true;
        startSlangExport(workspaceUri, config);
        if (!workspace->isReady)
            return;

        // Update the workspace setup with the new configuration
        workspace->setupWithConfiguration(config);

        // Refresh diagnostics
        workspace->recomputeDiagnostics(config);

        // Refresh inlay hint if changed
        if (!oldConfig || oldConfig->inlayHints != config.inlayHints)
            client->refreshInlayHints();
    };

    // Request configuration if the client supports it
    bool requestedConfiguration = false;
    if (client->capabilities.workspace && client->capabilities.workspace->configuration)
    {
        client->sendTrace("client supports configuration");
        requestedConfiguration = true;

        // Send off requests to get the configuration for each workspace
        client->sendTrace("config: requesting initial configuration for each workspace");
        std::vector<lsp::DocumentUri> items{nullWorkspace->rootUri};
        for (auto& workspace : workspaceFolders)
            items.emplace_back(workspace->rootUri);
        client->requestConfiguration(items);
    }

    // Dynamically register for configuration changed notifications
    if (client->capabilities.workspace && client->capabilities.workspace->didChangeConfiguration &&
        client->capabilities.workspace->didChangeConfiguration->dynamicRegistration)
    {
        client->sendTrace("client supports didChangedConfiguration, registering capability");
        client->registerCapability("didChangeConfigurationCapability", "workspace/didChangeConfiguration", nullptr);
    }

    // Dynamically register file watchers
    if (client->capabilities.workspace && client->capabilities.workspace->didChangeWatchedFiles &&
        client->capabilities.workspace->didChangeWatchedFiles->dynamicRegistration)
    {
        client->log(logging::Level::Info, "server.lifecycle", "registering didChangedWatchedFiles capability");

        std::vector<lsp::FileSystemWatcher> watchers{};
        watchers.push_back(lsp::FileSystemWatcher{"**/.luaurc"});
        watchers.push_back(lsp::FileSystemWatcher{"**/.robloxrc"});
        watchers.push_back(lsp::FileSystemWatcher{"**/.config.luau"});
        watchers.push_back(lsp::FileSystemWatcher{"**/project.json"});
        watchers.push_back(lsp::FileSystemWatcher{"**/*.{lua,luau}"});
        client->registerCapability(
            "didChangedWatchedFilesCapability", "workspace/didChangeWatchedFiles", lsp::DidChangeWatchedFilesRegistrationOptions{watchers});
    }
    else
    {
        client->log(logging::Level::Warning, "server.lifecycle",
            "client does not allow didChangeWatchedFiles registration - automatic updating on sourcemap/config changes will not be provided");
    }

    nullWorkspace->hasConfiguration = true;
    // Client does not support retrieving configuration information, so we just set up the workspaces with the default, global, configuration
    if (!requestedConfiguration)
    {
        for (auto& folder : workspaceFolders)
            folder->hasConfiguration = true;
        startSlangExportsWithGlobalConfiguration();
    }
}

void LanguageServer::onDidOpenTextDocument(const lsp::DidOpenTextDocumentParams& params)
{
    // Start managing the file in-memory
    auto workspace = findWorkspace(params.textDocument.uri);
    workspace->openTextDocument(params.textDocument.uri, params);

    // Trigger diagnostics
    // By default, we rely on the pull based diagnostics model (based on documentDiagnostic)
    // however if a client doesn't yet support it, we push the diagnostics instead
    if (!usingPullDiagnostics(client->capabilities))
    {
        const auto& uri = params.textDocument.uri;
        const auto version = params.textDocument.version;
        if (auto syntax = workspace->pendingDefinitionDiagnostics(uri))
        {
            client->publishDiagnostics({uri, version, std::move(syntax->items)});
            scheduleDiagnostics(uri, workspace, version, PendingDiagnosticKind::Open);
        }
        else
            workspace->pushDiagnostics(uri, version);
    }
}

void LanguageServer::onDidChangeTextDocument(const lsp::DidChangeTextDocumentParams& params)
{
    const auto& uri = params.textDocument.uri;
    auto workspace = findWorkspace(uri);
    const auto config = client->getConfiguration(workspace->rootUri);
    const bool defer = config.platform.type == LSPPlatformConfig::Luduvo && config.platform.featureEnabled("diagnostics.deferEdits") &&
                       !usingPullDiagnostics(client->capabilities);
    auto dirty = workspace->updateTextDocument(uri, params, defer);
    if (defer)
        scheduleDiagnostics(uri, workspace, params.textDocument.version, PendingDiagnosticKind::Edit, dirty);
    else if (auto pending = pendingEditDiagnostics.find(uri); pending != pendingEditDiagnostics.end())
    {
        if (pending->second.kind == PendingDiagnosticKind::Refresh && usingPullDiagnostics(client->capabilities))
            scheduleDiagnostics(uri, workspace, params.textDocument.version, PendingDiagnosticKind::Refresh);
        else
            pendingEditDiagnostics.erase(pending);
    }
}

void LanguageServer::scheduleDiagnostics(const lsp::DocumentUri& uri, const WorkspaceFolderPtr& workspace, size_t version,
    PendingDiagnosticKind kind, const std::vector<Luau::ModuleName>& dependents)
{
    if (!workspace->fileResolver.getTextDocument(uri))
        return;
    if (kind == PendingDiagnosticKind::Refresh)
        if (const auto existing = pendingEditDiagnostics.find(uri); existing != pendingEditDiagnostics.end() &&
            existing->second.version == version && existing->second.kind == kind)
            return;
    auto& pending = pendingEditDiagnostics[uri];
    pending.workspace = workspace;
    pending.version = version;
    pending.kind = kind;
    pending.dependents.insert(pending.dependents.end(), dependents.begin(), dependents.end());
    std::sort(pending.dependents.begin(), pending.dependents.end());
    pending.dependents.erase(std::unique(pending.dependents.begin(), pending.dependents.end()), pending.dependents.end());
    pending.due = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
}

void LanguageServer::onDidSaveTextDocument(const lsp::DidSaveTextDocumentParams& params)
{
    auto workspace = findWorkspace(params.textDocument.uri);
    workspace->onDidSaveTextDocument(params.textDocument.uri, params);
}

void LanguageServer::onDidCloseTextDocument(const lsp::DidCloseTextDocumentParams& params)
{
    pendingEditDiagnostics.erase(params.textDocument.uri);
    // Release managed in-memory file
    auto workspace = findWorkspace(params.textDocument.uri);
    workspace->closeTextDocument(params.textDocument.uri);
}

void LanguageServer::onDidChangeConfiguration(const lsp::DidChangeConfigurationParams& params)
{
    // We can't tell what workspace this is for, so we will have to request it from the client directly again
    if (client->capabilities.workspace && client->capabilities.workspace->configuration)
    {
        // Send off requests to get the configuration again for each workspace
        std::vector<lsp::DocumentUri> items{nullWorkspace->rootUri};
        for (auto& workspace : workspaceFolders)
            items.emplace_back(workspace->rootUri);
        client->requestConfiguration(items);
    }
    else
    {
        // We just have to assume these are the new global settings
        // We can't assume its formed correctly, so lets wrap it in a try-catch
        try
        {
            client->globalConfig = params.settings;
            client->applyLaunchOverrides(client->globalConfig);
            logging::logger().configure(client->globalConfig.reporting);
            startSlangExportsWithGlobalConfiguration();
        }
        catch (const std::exception& e)
        {
            client->log(logging::Level::Error, "server.configuration", std::string("failed to refresh global configuration: ") + e.what());
        }
    }
}

void LanguageServer::onDidChangeWorkspaceFolders(const lsp::DidChangeWorkspaceFoldersParams& params)
{
    // Erase all old folders (this is O(n^2))
    for (auto it = workspaceFolders.begin(); it != workspaceFolders.end();)
    {
        const auto root = (*it)->rootUri;
        if (std::any_of(params.event.removed.begin(), params.event.removed.end(),
                [&](const auto& folder)
                {
                    return folder.uri == root;
                }))
        {
            client->removeConfiguration(root);
            it = workspaceFolders.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // Add new folders
    std::vector<lsp::DocumentUri> configItems{};
    for (auto& folder : params.event.added)
    {
        const auto existing = std::find_if(workspaceFolders.begin(), workspaceFolders.end(),
            [&](const auto& workspace)
            {
                return workspace->rootUri == folder.uri;
            });
        if (existing != workspaceFolders.end())
            (*existing)->name = folder.name;
        else
            workspaceFolders.emplace_back(std::make_shared<WorkspaceFolder>(client, folder.name, folder.uri, defaultConfig, true));
        configItems.emplace_back(folder.uri);
    }
    client->requestConfiguration(configItems);
}

void LanguageServer::onDidChangeWatchedFiles(const lsp::DidChangeWatchedFilesParams& params)
{
    Luau::DenseHashMap<WorkspaceFolderPtr, std::vector<lsp::FileEvent>> workspaceChanges{};

    for (const auto& change : params.changes)
    {
        auto workspace = findWorkspace(change.uri, /* shouldInitialize= */ false);
        if (!workspace->isReady)
            continue;

        if (!workspaceChanges.find(workspace))
            workspaceChanges[workspace] = {};
        workspaceChanges[workspace].push_back(change);
    }

    for (const auto& [workspace, changes] : workspaceChanges)
        workspace->onDidChangeWatchedFiles(changes);
}

void LanguageServer::shutdown()
{
    client->log(logging::Level::Info, "server.lifecycle", "Client requested shutdown");

    {
        std::unique_lock lock(messagesMutex);
        shutdownRequested = true;
    }

    messagesCv.notify_all();
    messageProcessorThread.join();
    // The exit notification bypasses destruction of the server's local state.
    slangExports.clear();
}
