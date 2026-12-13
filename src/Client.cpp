#include "LSP/Client.hpp"
#include "LSP/Transport/StdioTransport.hpp"
#include "Protocol/WorkDoneProgress.hpp"

#include <iostream>
#include <optional>

void Client::log(lsp::MessageType type, std::string_view category, std::string message) const
{
    log(type == lsp::MessageType::Error     ? logging::Level::Error
        : type == lsp::MessageType::Warning ? logging::Level::Warning
        : type == lsp::MessageType::Info    ? logging::Level::Info
                                            : logging::Level::Debug,
        category, std::move(message));
}

void Client::log(logging::Level level, std::string_view category, std::string message) const
{
    logging::Logger destination(
        [this](const logging::Record& record)
        {
            sendLogRecord(record);
        });
    destination.configure(logging::logger().settings());
    destination.write(level, category, std::move(message));
}

void Client::sendLogRecord(const logging::Record& record) const
{
    const auto type = record.level == logging::Level::Error     ? lsp::MessageType::Error
                      : record.level == logging::Level::Warning ? lsp::MessageType::Warning
                      : record.level == logging::Level::Info    ? lsp::MessageType::Info
                                                                : lsp::MessageType::Log;
    sendLogMessage(type, logging::format(record));
}

LSPClient::LSPClient()
    : transport(std::make_unique<StdioTransport>())
{
}

LSPClient::LSPClient(std::unique_ptr<Transport> transport)
    : transport(std::move(transport))
{
}

void LSPClient::sendRequest(
    const id_type& id, const std::string& method, const std::optional<json>& params, const std::optional<ResponseHandler>& handler)
{
    json msg{
        {"jsonrpc", "2.0"},
        {"method", method},
        {"id", id},
        {"params", params},
    };

    // Register a response handler
    if (handler)
    {
        std::lock_guard guard(*transportMutex);
        responseHandler.emplace(id, *handler);
    }

    sendRawMessage(msg);
}

void LSPClient::sendResponse(const id_type& id, const json& result)
{
    json msg{
        {"jsonrpc", "2.0"},
        {"result", result},
        {"id", id},
    };

    sendRawMessage(msg);
}

void LSPClient::sendError(const std::optional<id_type>& id, const JsonRpcException& e)
{
    json msg{
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", {{"code", e.code}, {"message", e.message}, {"data", e.data}}},
    };

    sendRawMessage(msg);
}

void LSPClient::sendNotification(const std::string& method, const std::optional<json>& params) const
{
    json msg{
        {"jsonrpc", "2.0"},
        {"method", method},
        {"params", params},
    };

    sendRawMessage(msg);
}

static bool supportsWorkDoneProgress(const lsp::ClientCapabilities& capabilities)
{
    return capabilities.window && capabilities.window->workDoneProgress;
}

void LSPClient::createWorkDoneProgress(const lsp::ProgressToken& token)
{
    if (!supportsWorkDoneProgress(capabilities))
        return;

    // TODO: handle responses?
    sendRequest(nextRequestId++, "window/workDoneProgress/create", lsp::WorkDoneProgressCreateParams{token});
}

bool LSPClient::requestWorkDoneProgress(const lsp::ProgressToken& token, const ResponseHandler& handler)
{
    if (!supportsWorkDoneProgress(capabilities))
        return false;
    sendRequest(nextRequestId++, "window/workDoneProgress/create", lsp::WorkDoneProgressCreateParams{token}, handler);
    return true;
}

void LSPClient::sendWorkDoneProgressBegin(
    const lsp::ProgressToken& token, const std::string& title, std::optional<std::string> message, std::optional<uint8_t> percentage)
{
    if (!supportsWorkDoneProgress(capabilities))
        return;

    lsp::WorkDoneProgressBegin workDone;
    workDone.title = title;
    workDone.cancellable = false;
    workDone.message = message;
    workDone.percentage = percentage;

    sendProgress(lsp::ProgressParams{token, workDone});
}

void LSPClient::sendWorkDoneProgressReport(const lsp::ProgressToken& token, std::optional<std::string> message, std::optional<uint8_t> percentage)
{
    if (!supportsWorkDoneProgress(capabilities))
        return;

    lsp::WorkDoneProgressReport workDone;
    workDone.cancellable = false;
    workDone.message = message;
    workDone.percentage = percentage;

    sendProgress(lsp::ProgressParams{token, workDone});
}

void LSPClient::sendWorkDoneProgressEnd(const lsp::ProgressToken& token, std::optional<std::string> message)
{
    if (!supportsWorkDoneProgress(capabilities))
        return;

    lsp::WorkDoneProgressEnd workDone;
    workDone.message = message;

    sendProgress(lsp::ProgressParams{token, workDone});
}

bool Client::isNotificationSuppressed(std::string_view id) const
{
    std::lock_guard guard(notificationSuppression->mutex);
    return notificationSuppression->ids.count(std::string(id)) != 0;
}

void Client::setNotificationSuppressed(std::string id, bool suppressed)
{
    std::lock_guard guard(notificationSuppression->mutex);
    if (suppressed)
        notificationSuppression->ids.insert(std::move(id));
    else
        notificationSuppression->ids.erase(id);
}

void LSPClient::sendLogMessage(const lsp::MessageType& type, const std::string& message) const
{
    json params{
        {"type", type},
        {"message", message},
    };
    sendNotification("window/logMessage", params);
}

void LSPClient::sendTrace(const std::string& message, const std::optional<std::string>& verbose) const
{
    if (traceMode == lsp::TraceValue::Off)
        return;
    json params{{"message", message}};
    if (verbose && traceMode == lsp::TraceValue::Verbose)
        params["verbose"] = verbose.value();
    sendNotification("$/logTrace", params);
}

void LSPClient::sendWindowMessage(const lsp::MessageType& type, const std::string& message) const
{
    lsp::ShowMessageParams params{type, message};
    sendNotification("window/showMessage", params);
}

void LSPClient::pickDumpMethod(const json& params, const ResponseHandler& handler)
{
    sendRequest(nextRequestId++, "$/luduvo/pickDumpMethod", std::optional<json>{std::in_place, params}, handler);
}

void LSPClient::sendWindowMessageRequest(const lsp::MessageType& type, const std::string& message, const std::vector<lsp::MessageActionItem>& actions,
    const std::optional<ResponseHandler>& handler)
{
    lsp::ShowMessageRequestParams params{type, message, actions};
    sendRequest(nextRequestId++, "window/showMessageRequest", params, handler);
}

void LSPClient::registerCapability(const std::string& registrationId, const std::string& method, const json& registerOptions)
{
    lsp::Registration registration{registrationId, method, registerOptions};
    // TODO: handle responses?
    sendRequest(nextRequestId++, "client/registerCapability", lsp::RegistrationParams{{registration}});
}

void LSPClient::unregisterCapability(const std::string& registrationId, const std::string& method)
{
    lsp::Unregistration unregistration{registrationId, method};
    // TODO: handle responses?
    sendRequest(nextRequestId++, "client/unregisterCapability", lsp::UnregistrationParams{{unregistration}});
}

ClientConfiguration LSPClient::getConfiguration(const lsp::DocumentUri& uri)
{
    if (configStore.find(uri) != configStore.end())
        return configStore[uri];
    return globalConfig;
}

void LSPClient::applyLaunchOverrides(ClientConfiguration& config) const
{
    if (launchScriptApiLevel)
        config.platform.luduvo.definitions.scriptApiLevel = *launchScriptApiLevel;
    for (const auto& [name, enabled] : launchFeatures)
        config.platform.features.categories.insert_or_assign(name, enabled);
}

void LSPClient::removeConfiguration(const lsp::DocumentUri& uri)
{
    configStore.erase(uri);
}

void LSPClient::requestConfiguration(const std::vector<lsp::DocumentUri>& uris)
{
    std::vector<lsp::ConfigurationItem> items{};
    for (auto& uri : uris)
    {
        if (uri == Uri()) // Handle null workspace (global config)
            items.emplace_back(lsp::ConfigurationItem{std::nullopt, configurationSection});
        else
            items.emplace_back(lsp::ConfigurationItem{uri, configurationSection});
    }


    ResponseHandler handler = [uris, this](const JsonRpcMessage& message)
    {
        if (auto result = message.result)
        {
            if (result->is_array())
            {
                lsp::GetConfigurationResponse configs = *result;

                auto workspaceIt = uris.begin();
                auto configIt = configs.begin();

                while (workspaceIt != uris.end() && configIt != configs.end())
                {
                    auto uri = *workspaceIt;
                    ClientConfiguration config;
                    try
                    {
                        if (!configIt->is_null())
                            config = *configIt;
                    }
                    catch (const std::exception& error)
                    {
                        log(logging::Level::Warning, "server.configuration", std::string("Rejected configuration: ") + error.what());
                        // A typo in logging must not prevent the workspace from
                        // initializing. Retain the previous logging policy while
                        // still applying otherwise valid workspace settings.
                        try
                        {
                            json fallback = *configIt;
                            fallback.erase("reporting");
                            config = fallback;
                            const auto previous = configStore.find(uri);
                            config.reporting = previous == configStore.end() ? globalConfig.reporting : previous->second.reporting;
                        }
                        catch (const std::exception&)
                        {
                            ++workspaceIt;
                            ++configIt;
                            continue;
                        }
                    }

                    applyLaunchOverrides(config);
                    ClientConfiguration* oldConfig = nullptr;
                    if (auto it = configStore.find(uri); it != configStore.end())
                        oldConfig = &it->second;

                    configStore.insert_or_assign(uri, config);
                    logging::logger().configure(config.reporting);
                    log(logging::Level::Info, "server.configuration", "loaded configuration for " + uri.toString());
                    log(logging::Level::Debug, "server.configuration",
                        "Platform " + json(config.platform.type).dump() + "; configured new solver " +
                            (config.fflags.enableNewSolver ? "enabled" : "disabled") + "; workspace " + uri.toString());
                    if (configChangedCallback)
                        configChangedCallback(uri, config, oldConfig);
                    ++workspaceIt;
                    ++configIt;
                }

                // See if we have some remainders
                if (workspaceIt != uris.end() || configIt != configs.end())
                {
                    log(logging::Level::Warning, "server.configuration", "erroneous config provided");
                }
            }
        }
    };

    sendRequest(nextRequestId++, "workspace/configuration", lsp::ConfigurationParams{items}, handler);
}

void LSPClient::applyEdit(const lsp::ApplyWorkspaceEditParams& params, const std::optional<ResponseHandler>& handler)
{
    sendRequest(nextRequestId++, "workspace/applyEdit", params, handler);
}

bool LSPClient::showDocument(const Uri& uri)
{
    if (!capabilities.window || !capabilities.window->showDocument || !capabilities.window->showDocument->support)
        return false;
    sendRequest(nextRequestId++, "window/showDocument", json{{"uri", uri}, {"takeFocus", true}});
    return true;
}

void LSPClient::publishDiagnostics(const lsp::PublishDiagnosticsParams& params)
{
    sendNotification("textDocument/publishDiagnostics", params);
}

void LSPClient::refreshWorkspaceDiagnostics()
{
    if (capabilities.workspace && capabilities.workspace->diagnostics && capabilities.workspace->diagnostics->refreshSupport)
    {
        sendRequest(nextRequestId++, "workspace/diagnostic/refresh", nullptr);
    }
}

void LSPClient::refreshInlayHints()
{
    if (capabilities.workspace && capabilities.workspace->inlayHint && capabilities.workspace->inlayHint->refreshSupport)
        sendRequest(nextRequestId++, "workspace/inlayHint/refresh", nullptr);
}

void LSPClient::setTrace(const lsp::SetTraceParams& params)
{
    traceMode = params.value;
}

bool LSPClient::readRawMessage(std::string& output) const
{
    return json_rpc::readRawMessage(transport.get(), output);
}

void LSPClient::handleResponse(const JsonRpcMessage& message)
{
    // We run our own exception catcher here because we don't want an exception escaping
    // and then the main loop handler returning that. Since the client has sent a response
    // they no longer have knowledge about this. If we fail, we should just log it and move on.
    try
    {
        if (message.id)
        {
            ResponseHandler handler;
            {
                std::lock_guard guard(*transportMutex);
                const auto found = responseHandler.find(*message.id);
                if (found == responseHandler.end())
                    return;
                handler = std::move(found->second);
                responseHandler.erase(found);
            }
            handler(message);
        }
    }
    catch (const std::exception& e)
    {
        log(logging::Level::Error, "server.communication", "failed to process response " + json(message.id).dump() + " - " + e.what());
    }
}

void LSPClient::sendRawMessage(const json& message) const
{
    std::lock_guard guard(*transportMutex);
    json_rpc::sendRawMessage(transport.get(), message);
}
