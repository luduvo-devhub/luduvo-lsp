#include "LSP/Workspace.hpp"

#include <algorithm>
#include <memory>
#include <unordered_set>

#include "LSP/Diagnostics.hpp"
#include "LSP/DocumentationParser.hpp"
#include "Platform/LSPPlatform.hpp"
#include "Platform/PlatformDefinitionLoader.hpp"
#include "Platform/RobloxPlatform.hpp"
#include "Plugin/PluginManager.hpp"
#include "Plugin/PluginDefinitions.hpp"
#include "glob/match.h"
#include "Luau/BuiltinDefinitions.h"
#include "Luau/Clone.h"
#include "Luau/NotNull.h"
#include "Luau/Parser.h"
#include "Luau/TimeTrace.h"
#include "Luau/Type.h"
#include "LuauFileUtils.hpp"

LUAU_FASTFLAG(LuauSolverV2)

static void filterIgnoredLints(Luau::CheckResult& result, const LSPPlatform& platform)
{
    const auto ignored = [&platform](const Luau::LintWarning& lint)
    {
        return platform.isLintIgnored(lint);
    };
    result.lintResult.errors.erase(
        std::remove_if(result.lintResult.errors.begin(), result.lintResult.errors.end(), ignored), result.lintResult.errors.end());
    result.lintResult.warnings.erase(
        std::remove_if(result.lintResult.warnings.begin(), result.lintResult.warnings.end(), ignored), result.lintResult.warnings.end());
}

void throwIfCancelled(const LSPCancellationToken& cancellationToken)
{
    if (cancellationToken && cancellationToken->requested())
        throw RequestCancelledException();
}

const Luau::ModulePtr WorkspaceFolder::getModule(const Luau::ModuleName& moduleName, bool forAutocomplete) const
{
    if (FFlag::LuauSolverV2 || !forAutocomplete)
        return frontend.moduleResolver.getModule(moduleName);
    else
        return frontend.moduleResolverForAutocomplete.getModule(moduleName);
}

void WorkspaceFolder::openTextDocument(const lsp::DocumentUri& uri, const lsp::DidOpenTextDocumentParams& params)
{
    LUAU_ASSERT(isReady);
    fileResolver.managedFiles.emplace(
        std::make_pair(uri, TextDocument(uri, params.textDocument.languageId, params.textDocument.version, params.textDocument.text)));

    // Mark the file as dirty as we don't know what changes were made to it
    auto moduleName = fileResolver.getModuleName(uri);
    frontend.markDirty(moduleName);
    platform->onDidOpenTextDocument(uri);
}

static bool isWorkspaceDiagnosticsEnabled(const Client* client, const ClientConfiguration& config)
{
    return client->getWorkspaceDiagnosticsToken() && config.diagnostics.workspace;
}

std::vector<Luau::ModuleName> WorkspaceFolder::updateTextDocument(
    const lsp::DocumentUri& uri, const lsp::DidChangeTextDocumentParams& params, bool deferDiagnostics)
{
    LUAU_ASSERT(isReady);

    if (fileResolver.managedFiles.find(uri) == fileResolver.managedFiles.end())
    {
        client->log(logging::Level::Error, "workspace.definitions", "Text Document not loaded locally: " + uri.toString());
        return {};
    }
    auto& textDocument = fileResolver.managedFiles.at(uri);
    textDocument.update(params.contentChanges, params.textDocument.version);

    // Invalidate plugin cache for this document - forces re-transformation on next access
    fileResolver.invalidatePluginDocument(uri);

    // Keep a vector of reverse dependencies marked dirty to extend diagnostics for them
    std::vector<Luau::ModuleName> markedDirty{};

    // Mark the module dirty for the typechecker
    frontend.markDirty(fileResolver.getModuleName(uri), &markedDirty);
    platform->onDidChangeTextDocument(uri);

    // In pull based diagnostics module, documentDiagnostics will update the necessary files
    // But if we are still using push-based diagnostics, we need to send updates
    if (!deferDiagnostics && !usingPullDiagnostics(client->capabilities))
        publishEditDiagnostics(uri, params.textDocument.version, markedDirty);
    return markedDirty;
}

void WorkspaceFolder::publishEditDiagnostics(const lsp::DocumentUri& uri, size_t version, const std::vector<Luau::ModuleName>& markedDirty)
{
    const auto config = client->getConfiguration(rootUri);
    auto diagnostics = documentDiagnostics(lsp::DocumentDiagnosticParams{{uri}}, /* cancellationToken= */ nullptr);
    client->publishDiagnostics(lsp::PublishDiagnosticsParams{uri, version, diagnostics.items});

    if (config.diagnostics.includeDependents)
    {
        for (const auto& moduleName : markedDirty)
        {
            auto dirtyUri = fileResolver.getUri(moduleName);
            if (dirtyUri != uri && diagnostics.relatedDocuments.find(dirtyUri) == diagnostics.relatedDocuments.end() &&
                !isIgnoredFile(dirtyUri, config))
            {
                auto dependencyDiags = documentDiagnostics(
                    lsp::DocumentDiagnosticParams{{dirtyUri}}, /* cancellationToken=*/nullptr, /* allowUnmanagedFiles= */ true);
                client->publishDiagnostics(lsp::PublishDiagnosticsParams{dirtyUri, std::nullopt, dependencyDiags.items});
            }
        }
    }
}

void WorkspaceFolder::onDidSaveTextDocument(const lsp::DocumentUri& uri, const lsp::DidSaveTextDocumentParams& params)
{
    LUAU_ASSERT(isReady);

    auto config = client->getConfiguration(rootUri);
    if (isWorkspaceDiagnosticsEnabled(client, config))
    {
        Luau::DenseHashSet<Luau::ModuleName> dependents{};
        frontend.traverseDependents(fileResolver.getModuleName(uri),
            [&dependents](Luau::SourceNode& sourceNode)
            {
                if (dependents.contains(sourceNode.name))
                    return false;

                dependents.insert(sourceNode.name);
                return true;
            });

        lsp::WorkspaceDiagnosticReportPartialResult report;

        // Convert the diagnostics report into a series of diagnostics published for each relevant file
        auto diagnostics = documentDiagnostics(lsp::DocumentDiagnosticParams{{uri}}, /* cancellationToken= */ nullptr);

        lsp::WorkspaceDocumentDiagnosticReport mainDocumentReport;
        mainDocumentReport.uri = uri;
        mainDocumentReport.kind = diagnostics.kind;
        mainDocumentReport.items = diagnostics.items;
        mainDocumentReport.items = diagnostics.items;
        report.items.emplace_back(mainDocumentReport);

        for (auto& moduleName : dependents)
        {
            auto dirtyUri = fileResolver.getUri(moduleName);
            if (dirtyUri != uri && !isIgnoredFile(dirtyUri, config))
            {
                auto dependencyDiags =
                    documentDiagnostics(lsp::DocumentDiagnosticParams{{dirtyUri}}, /* cancellationToken= */ nullptr, /* allowUnmanagedFiles= */ true);

                lsp::WorkspaceDocumentDiagnosticReport documentReport;
                documentReport.uri = dirtyUri;
                documentReport.kind = dependencyDiags.kind;
                documentReport.items = dependencyDiags.items;
                documentReport.items = dependencyDiags.items;
                report.items.emplace_back(documentReport);
            }
        }

        client->sendProgress({*client->getWorkspaceDiagnosticsToken(), report});
    }
}

void WorkspaceFolder::closeTextDocument(const lsp::DocumentUri& uri)
{
    platform->onDidCloseTextDocument(uri);
    fileResolver.managedFiles.erase(uri);

    // Mark the module as dirty as we no longer track its changes
    auto config = client->getConfiguration(rootUri);
    auto moduleName = fileResolver.getModuleName(uri);
    frontend.markDirty(moduleName);

    // Refresh workspace diagnostics to clear diagnostics on ignored files
    if (!config.diagnostics.workspace || isIgnoredFile(uri))
        clearDiagnosticsForFile(uri);
}

void WorkspaceFolder::clearDiagnosticsForFiles(const std::vector<lsp::DocumentUri>& uris) const
{
    if (!client->capabilities.textDocument || !client->capabilities.textDocument->diagnostic)
    {
        for (const auto& uri : uris)
            client->publishDiagnostics(lsp::PublishDiagnosticsParams{uri, std::nullopt, {}});
    }
    else if (client->getWorkspaceDiagnosticsToken())
    {
        std::vector<lsp::WorkspaceDocumentDiagnosticReport> reports;
        reports.reserve(uris.size());
        for (const auto& uri : uris)
        {
            lsp::WorkspaceDocumentDiagnosticReport report;
            report.uri = uri;
            report.kind = lsp::DocumentDiagnosticReportKind::Full;
            reports.push_back(report);
        }
        lsp::WorkspaceDiagnosticReportPartialResult report{reports};
        client->sendProgress({client->getWorkspaceDiagnosticsToken().value(), report});
    }
    else
    {
        client->refreshWorkspaceDiagnostics();
    }
}

void WorkspaceFolder::clearDiagnosticsForFile(const lsp::DocumentUri& uri)
{
    clearDiagnosticsForFiles({uri});
}

static const char* kWatchedFilesProgressToken = "luau/onDidChangeWatchedFiles";

void WorkspaceFolder::onDidChangeWatchedFiles(const std::vector<lsp::FileEvent>& changes)
{
    client->sendTrace("workspace: processing " + std::to_string(changes.size()) + " watched files changes");

    client->createWorkDoneProgress(kWatchedFilesProgressToken);
    client->sendWorkDoneProgressBegin(kWatchedFilesProgressToken, "Luau: Processing " + std::to_string(changes.size()) + " file changes");

    auto config = client->getConfiguration(rootUri);

    std::vector<Luau::ModuleName> dirtyFiles;
    std::vector<Luau::ModuleName> deletedModules;
    std::vector<Uri> deletedFiles;
    std::unordered_set<Luau::ModuleName> changedRequireTargets;
    bool pluginFileChanged = false;

    for (const auto& change : changes)
    {
        platform->onDidChangeWatchedFiles(change);

        if (change.uri.filename() == ".luaurc" || change.uri.filename() == ".robloxrc" || change.uri.filename() == ".config.luau")
        {
            client->log(
                logging::Level::Info, "workspace.definitions", "Acknowledge config changed for workspace " + name + ", clearing configuration cache");
            fileResolver.clearConfigCache();

            // Recompute diagnostics
            recomputeDiagnostics(config);
        }
        else if (change.uri.extension() == ".lua" || change.uri.extension() == ".luau")
        {
            // Notify if it was a definitions file
            if (isDefinitionFile(change.uri, config))
            {
                client->sendWindowMessage(
                    lsp::MessageType::Info, "Detected changes to global definitions files. Please reload your workspace for this to take effect");
                continue;
            }

            if (!pluginFileChanged && isPluginFile(change.uri))
                pluginFileChanged = true;

            auto moduleName = fileResolver.getModuleName(change.uri);

            if (change.type != lsp::FileChangeType::Changed)
            {
                const auto addRequireTargets = [&](const std::string& stem)
                {
                    for (const char* extension : {".lua", ".luau"})
                    {
                        const Uri candidate{change.uri.scheme, change.uri.authority, stem + extension};
                        changedRequireTargets.insert(fileResolver.getModuleName(candidate));
                        if (candidate.scheme == "file")
                            changedRequireTargets.insert(fileResolver.getModuleName(Uri::file(candidate.fsPath())));
                    }
                };
                addRequireTargets(change.uri.path.substr(0, change.uri.path.size() - change.uri.extension().size()));
                if (isInitLuauFile(change.uri))
                    if (auto directory = change.uri.parent())
                        addRequireTargets(directory->path);
            }

            if (change.type == lsp::FileChangeType::Deleted)
            {
                // Fully erase the module from the frontend's caches (including `sourceNodes`, which
                // is what drives string require auto-import suggestions) so a renamed/deleted file
                // stops being suggested. This also marks any dependents dirty so they get rechecked.
                deletedModules.push_back(moduleName);
                deletedFiles.push_back(change.uri);
            }
            else
            {
                // Note: we should always mark as dirty, even if the file is ignored
                frontend.markDirty(moduleName, &dirtyFiles);
                if (change.type == lsp::FileChangeType::Created && !frontend.sourceNodes.count(moduleName) && !isIgnoredFile(change.uri, config))
                    dirtyFiles.push_back(moduleName);
            }
        }
    }

    if (pluginFileChanged)
        reloadPlugins();

    if (!deletedModules.empty())
        frontend.clearModules(deletedModules);

    std::vector<Luau::ModuleName> dirtyRequireUsers;
    if (!changedRequireTargets.empty())
        for (const auto& [name, trace] : frontend.requireTrace)
            for (const auto& [target, _] : trace.requireList)
                if (changedRequireTargets.count(target))
                {
                    // A missing require can have no reverse dependency node, or point to the .lua fallback.
                    frontend.markDirty(name, &dirtyRequireUsers);
                    break;
                }
    dirtyFiles.insert(dirtyFiles.end(), dirtyRequireUsers.begin(), dirtyRequireUsers.end());

    // Parse require graph for files if indexing enable
    if (config.index.enabled && appliedFirstTimeConfiguration)
        frontend.parseModules(dirtyFiles);

    // Clear the diagnostics for files in case it was not managed
    clearDiagnosticsForFiles(deletedFiles);

    if (!dirtyRequireUsers.empty())
    {
        if (usingPullDiagnostics(client->capabilities))
        {
            // Without a workspace diagnostic stream, clearDiagnosticsForFiles already requested a refresh.
            if (client->getWorkspaceDiagnosticsToken())
                client->refreshWorkspaceDiagnostics();
        }
        else
        {
            std::sort(dirtyRequireUsers.begin(), dirtyRequireUsers.end());
            dirtyRequireUsers.erase(std::unique(dirtyRequireUsers.begin(), dirtyRequireUsers.end()), dirtyRequireUsers.end());
            for (const auto& name : dirtyRequireUsers)
                if (auto document = fileResolver.getTextDocument(fileResolver.getUri(name)))
                    pushDiagnostics(document->uri(), document->version());
        }
    }

    client->sendWorkDoneProgressEnd(kWatchedFilesProgressToken);
}

/// Whether the file has been marked as ignored by any of the ignored lists in the configuration
bool WorkspaceFolder::isIgnoredFile(const Uri& uri, const std::optional<ClientConfiguration>& givenConfig) const
{
    // We want to test globs against a relative path to workspace, since that's what makes most sense
    auto relativePathString = uri.lexicallyRelative(rootUri);
    auto config = givenConfig ? *givenConfig : client->getConfiguration(rootUri);
    std::vector<std::string> patterns = config.ignoreGlobs; // TODO: extend further?
    for (auto& pattern : patterns)
    {
        if (glob::gitignore_glob_match(relativePathString, pattern))
        {
            return true;
        }
    }
    return false;
}

bool WorkspaceFolder::isIgnoredFileForAutoImports(const Uri& uri, const std::optional<ClientConfiguration>& givenConfig) const
{
    // We want to test globs against a relative path to workspace, since that's what makes most sense
    auto relativePathString = uri.lexicallyRelative(rootUri);
    auto config = givenConfig ? *givenConfig : client->getConfiguration(rootUri);
    std::vector<std::string> patterns = config.completion.imports.ignoreGlobs;
    for (auto& pattern : patterns)
    {
        if (glob::gitignore_glob_match(relativePathString, pattern))
        {
            return true;
        }
    }
    return false;
}

bool WorkspaceFolder::isDefinitionFile(const Uri& path, const std::optional<ClientConfiguration>& givenConfig) const
{
    auto config = givenConfig ? *givenConfig : client->getConfiguration(rootUri);

    for (auto& [_, file] : config.types.definitionFiles)
    {
        if (rootUri.resolvePath(resolvePath(file)) == path)
        {
            return true;
        }
    }

    return false;
}

bool WorkspaceFolder::isPluginFile(const Uri& uri) const
{
    return fileResolver.pluginManager && fileResolver.pluginManager->isPluginFile(uri);
}

void WorkspaceFolder::reloadPlugins()
{
    if (!fileResolver.pluginManager)
        return;

    client->log(logging::Level::Info, "workspace.definitions", "Plugin file changed, reloading plugins");

    fileResolver.pluginManager->reload();
    fileResolver.clearPluginDocuments();

    // Any source node could have plugin transformations applied (including non-managed files), so mark all dirty
    for (const auto& [name, _] : frontend.sourceNodes)
        frontend.markDirty(name);
}

// Runs `Frontend::check` on the module and DISCARDS THE TYPE GRAPH.
// Uses the diagnostic type checker, so strictness and DM awareness is not enforced
// NOTE: do NOT use this if you later retrieve a ModulePtr (via frontend.moduleResolver.getModule). Instead use `checkStrict`
// NOTE: use `frontend.parse` if you do not care about typechecking
Luau::CheckResult WorkspaceFolder::checkSimple(const Luau::ModuleName& moduleName, const LSPCancellationToken& cancellationToken)
{
    ensureDefinitionEnvironments(moduleName);
    logging::Operation operation("analysis", "analysis of " + moduleName);
    try
    {
        Luau::FrontendOptions options{/* retainFullTypeGraphs: */ false, /* forAutocomplete: */ false, /* runLintChecks: */ true};
        options.cancellationToken = cancellationToken;
        auto overlay = platform->prepareAnalysis(moduleName);
        auto result = frontend.check(moduleName, options);
        filterIgnoredLints(result, *platform);
        return result;
    }
    catch (Luau::InternalCompilerError& err)
    {
        // TODO: RecursionLimitException is leaking out of frontend.check
        // https://github.com/Roblox/luau/issues/975
        // Remove this try-catch block once the above issue is fixed
        client->log(logging::Level::Warning, "analysis", "Luau InternalCompilerError caught in " + moduleName + ": " + err.what());
        return Luau::CheckResult{};
    }
}

// Runs `Frontend::check` on the module whilst retaining the type graph.
// Uses the autocomplete typechecker to enforce strictness and DM awareness.
// NOTE: a disadvantage of the autocomplete typechecker is that it has a timeout restriction that
// can often be hit
Luau::CheckResult WorkspaceFolder::checkStrict(
    const Luau::ModuleName& moduleName, const LSPCancellationToken& cancellationToken, bool forAutocomplete)
{
    ensureDefinitionEnvironments(moduleName);
    if (FFlag::LuauSolverV2)
        forAutocomplete = false;

    // HACK: note that a previous call to `Frontend::check(moduleName, { retainTypeGraphs: false })`
    // and then a call `Frontend::check(moduleName, { retainTypeGraphs: true })` will NOT actually
    // retain the type graph if the module is not marked dirty.
    // We do a manual check and dirty marking to fix this
    auto module = getModule(moduleName, forAutocomplete);
    if (module && module->internalTypes->types.empty()) // If we didn't retain type graphs, then the internalTypes arena is empty
        frontend.markDirty(moduleName);

    Luau::FrontendOptions options{/* retainFullTypeGraphs: */ true, forAutocomplete, /* runLintChecks: */ true};
    options.cancellationToken = cancellationToken;
    auto overlay = platform->prepareAnalysis(moduleName);
    auto result = frontend.check(moduleName, options);
    filterIgnoredLints(result, *platform);
    return result;
}

Luau::CheckResult WorkspaceFolder::checkForDiagnostics(const Luau::ModuleName& moduleName, const LSPCancellationToken& cancellationToken)
{
    if (FFlag::LuauSolverV2 || platform->diagnosticsRequireFullTypeGraphs())
        return checkStrict(moduleName, cancellationToken, /* forAutocomplete= */ false);
    return checkSimple(moduleName, cancellationToken);
}

static const char* kIndexProgressToken = "luau/indexFiles";

void WorkspaceFolder::indexFiles(const ClientConfiguration& config)
{
    LUAU_TIMETRACE_SCOPE("WorkspaceFolder::indexFiles", "LSP");
    if (!config.index.enabled || !config.platform.featureEnabled("indexing"))
        return;

    if (isNullWorkspace())
        return;

    client->sendTrace("workspace: indexing all files");
    client->createWorkDoneProgress(kIndexProgressToken);
    client->sendWorkDoneProgressBegin(kIndexProgressToken, "Luau: Indexing");

    std::vector<Luau::ModuleName> moduleNames;
    std::vector<std::string> directories{rootUri.fsPath()};

    auto luauConfig = fileResolver.readConfigRec(rootUri, limits);
    for (const auto& [aliasName, aliasInfo] : luauConfig.aliases)
    {
        auto uri = resolveAliasLocation(aliasInfo);
        if (!rootUri.isAncestorOf(uri))
        {
            if (uri.isDirectory())
                directories.emplace_back(uri.fsPath());
            else
                moduleNames.emplace_back(fileResolver.getModuleName(uri));
        }
    }

    bool sentMessage = false;
    for (const auto& directory : directories)
    {
        client->sendTrace("workspace: indexing files from '" + directory + "'");
        Luau::FileUtils::traverseDirectoryRecursive(directory,
            [&](auto& path)
            {
                if (moduleNames.size() >= config.index.maxFiles)
                {
                    if (!sentMessage)
                    {
                        client->sendWindowMessage(
                            lsp::MessageType::Warning, "The maximum workspace index limit (" + std::to_string(config.index.maxFiles) +
                                                           ") has been hit. This may cause some language features to only work partially "
                                                           "(Find All References, Rename). If necessary, consider increasing the limit");
                        sentMessage = true;
                    }
                    return;
                }

                auto uri = Uri::file(path);
                auto ext = uri.extension();
                if ((ext == ".lua" || ext == ".luau") && !isDefinitionFile(uri, config) && !isIgnoredFile(uri, config))
                {
                    auto moduleName = fileResolver.getModuleName(uri);
                    moduleNames.emplace_back(moduleName);
                }
            });
    }

    client->sendWorkDoneProgressReport(kIndexProgressToken, std::to_string(moduleNames.size()) + " files");

    frontend.clearStats();
    frontend.parseModules(moduleNames);

    client->log(logging::Level::Info, "workspace.definitions",
        "Indexed " + std::to_string(frontend.stats.files) + " files (" + std::to_string(frontend.stats.lines) +
            " lines)\n Time read: " + std::to_string(frontend.stats.timeRead) + "\n Time parse: " + std::to_string(frontend.stats.timeParse));

    client->sendWorkDoneProgressEnd(kIndexProgressToken, "Indexed " + std::to_string(moduleNames.size()) + " files");
    client->sendTrace("workspace: indexing all files COMPLETED");
}

static void clearDisabledGlobals(const Client* client, const Luau::GlobalTypes& globalTypes, const std::vector<std::string>& disabledGlobals)
{
    const auto targetScope = globalTypes.globalScope;
    for (const auto& disabledGlobal : disabledGlobals)
    {
        std::string library = disabledGlobal;
        std::optional<std::string> method = std::nullopt;

        if (const auto separator = disabledGlobal.find('.'); separator != std::string::npos)
        {
            library = disabledGlobal.substr(0, separator);
            method = disabledGlobal.substr(separator + 1);
        }

        const auto globalName = globalTypes.globalNames.names->get(library.c_str());
        if (globalName.value == nullptr)
        {
            client->log(logging::Level::Warning, "workspace.definitions", "disabling globals: skipping unknown global - " + disabledGlobal);
            continue;
        }

        if (auto binding = targetScope->bindings.find(globalName); binding != targetScope->bindings.end())
        {
            if (method)
            {
                const auto typeId = Luau::follow(binding->second.typeId);
                if (const auto ttv = Luau::getMutable<Luau::TableType>(typeId))
                {
                    if (contains(ttv->props, *method))
                    {
                        client->log(logging::Level::Info, "workspace.definitions", "disabling globals: erasing global - " + disabledGlobal);
                        ttv->props.erase(*method);
                    }
                    else
                        client->log(logging::Level::Warning, "workspace.definitions", "disabling globals: could not find method - " + disabledGlobal);
                }
                else if (const auto ctv = Luau::getMutable<Luau::ExternType>(typeId))
                {
                    if (contains(ctv->props, *method))
                    {
                        client->log(logging::Level::Info, "workspace.definitions", "disabling globals: erasing global - " + disabledGlobal);
                        ctv->props.erase(*method);
                    }
                    else
                        client->log(logging::Level::Warning, "workspace.definitions", "disabling globals: could not find method - " + disabledGlobal);
                }
                else
                {
                    client->log(logging::Level::Warning, "workspace.definitions",
                        "disabling globals: cannot clear method from global, only tables or classes are supported - " + disabledGlobal);
                }
            }
            else
            {
                client->log(logging::Level::Info, "workspace.definitions", "disabling globals: erasing global - " + disabledGlobal);
                targetScope->bindings.erase(globalName);
            }
        }
        else
        {
            client->log(logging::Level::Warning, "workspace.definitions", "disabling globals: skipping unknown global - " + disabledGlobal);
        }
    }
}

static void assignNestedDocumentationSymbols(
    Luau::TypeId type, const std::string& symbol, Luau::DenseHashSet<Luau::TypeId>& seen, bool authoritativeRoot = false)
{
    type = Luau::follow(type);
    // Primitive, singleton and other structural leaf types are shared between unrelated
    // declarations. Their documentation belongs to the binding/property, never the leaf.
    if (!Luau::is<Luau::TableType, Luau::ExternType, Luau::FunctionType, Luau::IntersectionType>(type))
        return;
    if (seen.contains(type))
        return;
    seen.insert(type);

    std::string typeSymbol = symbol;
    if (authoritativeRoot || !type->documentationSymbol)
        Luau::asMutable(type)->documentationSymbol = symbol;
    else
        typeSymbol = *type->documentationSymbol;

    auto assignProperties = [&](auto& properties)
    {
        for (auto& [name, property] : properties)
        {
            std::string propertySymbol = typeSymbol + "." + name;
            property.documentationSymbol = propertySymbol;
            if (property.readTy)
                assignNestedDocumentationSymbols(*property.readTy, propertySymbol, seen);
        }
    };

    if (auto table = Luau::getMutable<Luau::TableType>(type))
        assignProperties(table->props);
    else if (auto externType = Luau::getMutable<Luau::ExternType>(type))
        assignProperties(externType->props);
}

static void assignNestedDocumentationSymbols(const Luau::ScopePtr& scope)
{
    for (const auto& [_, binding] : scope->exportedTypeBindings)
    {
        if (binding.type->documentationSymbol)
        {
            Luau::DenseHashSet<Luau::TypeId> seen;
            assignNestedDocumentationSymbols(binding.type, *binding.type->documentationSymbol, seen, true);
        }
    }
    for (const auto& [_, binding] : scope->bindings)
    {
        if (binding.documentationSymbol)
        {
            Luau::DenseHashSet<Luau::TypeId> seen;
            assignNestedDocumentationSymbols(binding.typeId, *binding.documentationSymbol, seen);
        }
    }
}

static void persistDefinitionTypes(
    const Luau::ModulePtr& module, Luau::GlobalTypes& globals, const Luau::ScopePtr& targetScope, const std::string& packageName)
{
    Luau::CloneState cloneState{globals.builtinTypes};
    std::vector<Luau::TypeId> persistedTypes;
    persistedTypes.reserve(module->declaredGlobals.size() + module->exportedTypeBindings.size());

    for (const auto& [name, type] : module->declaredGlobals)
    {
        Luau::TypeId persistedType = Luau::clone(type, globals.globalTypes, cloneState);
        const std::string documentationSymbol = packageName + "/global/" + name;
        Luau::DenseHashSet<Luau::TypeId> seen;
        assignNestedDocumentationSymbols(persistedType, documentationSymbol, seen, true);
        targetScope->bindings[globals.globalNames.names->getOrAdd(name.c_str())] = {persistedType, Luau::Location(), false, {}, documentationSymbol};
        persistedTypes.push_back(persistedType);
    }

    for (const auto& [name, typeFunction] : module->exportedTypeBindings)
    {
        Luau::TypeFun persistedType = Luau::clone(typeFunction, globals.globalTypes, cloneState);
        const std::string documentationSymbol = packageName + "/globaltype/" + name;
        Luau::DenseHashSet<Luau::TypeId> seen;
        assignNestedDocumentationSymbols(persistedType.type, documentationSymbol, seen, true);
        persistedTypes.push_back(persistedType.type);
        targetScope->exportedTypeBindings[name] = std::move(persistedType);
    }

    for (Luau::TypeId type : persistedTypes)
        Luau::persist(type);
}

static Luau::LoadDefinitionFileResult loadScopedDefinitionFile(Luau::Frontend& frontend, Luau::GlobalTypes& globals,
    const Luau::ScopePtr& targetScope, const std::string& source, const std::string& packageName, bool exposePrivateTypes, bool extendScope)
{
    Luau::SourceModule sourceModule;
    sourceModule.name = packageName;
    sourceModule.humanReadableName = packageName;

    Luau::ParseOptions options;
    options.allowDeclarationSyntax = true;
    options.captureComments = true;
    Luau::ParseResult parseResult = Luau::Parser::parse(source.data(), source.size(), *sourceModule.names, *sourceModule.allocator, options);
    sourceModule.root = parseResult.root;
    sourceModule.mode = Luau::Mode::Definition;
    sourceModule.hotcomments = parseResult.hotcomments;
    sourceModule.commentLocations = parseResult.commentLocations;

    if (!parseResult.errors.empty())
        return {false, std::move(parseResult), std::move(sourceModule), nullptr};

    // Platform definition files describe a global environment. When explicitly enabled,
    // treat their top-level private type declarations as exports before type checking so
    // globals and aliases are cloned as one coherent public type graph.
    if (exposePrivateTypes)
        for (Luau::AstStat* statement : sourceModule.root->body)
        {
            if (auto alias = statement->as<Luau::AstStatTypeAlias>())
                alias->exported = true;
            else if (auto typeFunction = statement->as<Luau::AstStatTypeFunction>())
                typeFunction->exported = true;
        }

    auto prepareModuleScope = [&frontend](const Luau::ModuleName& name, const Luau::ScopePtr& scope)
    {
        if (frontend.prepareModuleScope)
            frontend.prepareModuleScope(name, scope, false);
    };

    Luau::InternalErrorReporter iceHandler{frontend.onInternalError, sourceModule.name};
    Luau::Frontend::Stats stats;
    Luau::ModulePtr checkedModule = Luau::check(sourceModule, Luau::Mode::Definition, {}, frontend.builtinTypes, Luau::NotNull{&iceHandler},
        Luau::NotNull{&frontend.moduleResolver}, Luau::NotNull{frontend.fileResolver}, extendScope ? targetScope : globals.globalScope,
        globals.globalTypeFunctionScope, prepareModuleScope, frontend.options, {}, false, stats, frontend.writeJsonLog);

    if (!checkedModule->errors.empty())
        return {false, std::move(parseResult), std::move(sourceModule), std::move(checkedModule)};

    persistDefinitionTypes(checkedModule, globals, targetScope, packageName);
    return {true, std::move(parseResult), std::move(sourceModule), std::move(checkedModule)};
}

Luau::LoadDefinitionFileResult WorkspaceFolder::loadDefinitionFile(const std::string& packageName, const std::string& source,
    std::optional<nlohmann::json> metadata, std::optional<Luau::ScopePtr> targetScope, bool exposePrivateTypes, bool extendScope)
{
    auto result = targetScope && (exposePrivateTypes || extendScope)
                      ? loadScopedDefinitionFile(frontend, frontend.globals, *targetScope, source, packageName, exposePrivateTypes, extendScope)
                  : targetScope ? frontend.loadDefinitionFile(frontend.globals, *targetScope, source, packageName, /* captureComments= */ true)
                                : types::registerDefinitions(frontend, frontend.globals, packageName, source);
    if (!targetScope && !FFlag::LuauSolverV2)
        types::registerDefinitions(frontend, frontend.globalsForAutocomplete, packageName, source);

    if (result.success && targetScope)
        assignNestedDocumentationSymbols(*targetScope);

    platform->mutateRegisteredDefinitions(frontend.globals, metadata, targetScope.value_or(frontend.globals.globalScope));
    platform->mutateRegisteredDefinitions(
        frontend.globalsForAutocomplete, metadata, targetScope.value_or(frontend.globalsForAutocomplete.globalScope));

    if (result.success)
    {
        for (auto it = definitionTypeDocumentation.begin(); it != definitionTypeDocumentation.end();)
            if (it->second.scope.expired())
                it = definitionTypeDocumentation.erase(it);
            else
                ++it;
        const auto rememberTypeDeclarations = [&](const Luau::ScopePtr& scope)
        {
            auto& declarations = definitionTypeDocumentation[scope.get()];
            declarations.scope = scope;
            for (const auto& [name, type] : result.module->exportedTypeBindings)
                declarations.symbols[name] = packageName + "/globaltype/" + name;
        };
        rememberTypeDeclarations(targetScope.value_or(frontend.globals.globalScope));
        if (!targetScope && !FFlag::LuauSolverV2)
            rememberTypeDeclarations(frontend.globalsForAutocomplete.globalScope);

        TextDocument textDocument(Uri(), "luau", 0, source);
        definitionsFileState.emplace(packageName, DefinitionsFileState{std::move(textDocument), result.sourceModule, std::move(result.module)});
    }

    return result;
}

void WorkspaceFolder::setDefinitionFileSource(const std::string& packageName, const Uri& uri, const std::string& source)
{
    if (auto it = definitionsFileState.find(packageName); it != definitionsFileState.end())
        it->second.textDocument = TextDocument(uri, "luau", 0, source);
}

void WorkspaceFolder::registerTypes(const std::vector<std::string>& disabledGlobals)
{
    LUAU_TIMETRACE_SCOPE("WorkspaceFolder::initialize", "LSP");
    client->sendTrace("workspace initialization: registering Luau globals");
    Luau::registerBuiltinGlobals(frontend, frontend.globals);
    if (!FFlag::LuauSolverV2)
        Luau::registerBuiltinGlobals(frontend, frontend.globalsForAutocomplete);

    auto& tagRegisterGlobals = FFlag::LuauSolverV2 ? frontend.globals : frontend.globalsForAutocomplete;
    Luau::attachTag(Luau::getGlobalBinding(tagRegisterGlobals, "require"), "Require");

    // Register LSPPlugin environment for plugin type checking
    client->sendTrace("workspace initialization: registering LSPPlugin environment");
    frontend.registerBuiltinDefinition("LSPPlugin",
        [this](Luau::Frontend& frontend, Luau::GlobalTypes& globals, Luau::ScopePtr scope)
        {
            auto result = frontend.loadDefinitionFile(
                globals, scope, Luau::LanguageServer::Plugin::LSPPLUGIN_DEFINITIONS, "@LSPPlugin", /* captureComments */ true);
            if (result.success)
            {
                TextDocument textDocument(
                    Uri::parse("internal://environments/LSPPlugin"), "luau", 0, Luau::LanguageServer::Plugin::LSPPLUGIN_DEFINITIONS);
                definitionsFileState.emplace(
                    "@LSPPlugin", DefinitionsFileState{std::move(textDocument), std::move(result.sourceModule), std::move(result.module)});
            }
            else
            {
                client->log(logging::Level::Warning, "workspace.definitions", "Failed to register plugin type definitions");
            }
        });
    frontend.addEnvironment("LSPPlugin");
    frontend.applyBuiltinDefinitionToEnvironment("LSPPlugin", "LSPPlugin");
    client->sendTrace("workspace initialization: registering LSPPlugin environment COMPLETED");

    auto platformDefinitionEnvironments = platform->getDefinitionEnvironments();
    if (const auto* documentation = platform->getBuiltinDocumentation())
        parseDocumentationContents(documentation, "bundled platform documentation", bundledDocumentation, client,
            /* overwriteExisting= */ false, &bundledDocumentationMetadata);
    if (client->definitionsFiles.empty() && !platform->getBuiltinDefinitions() && platformDefinitionEnvironments.empty())
        client->log(logging::Level::Warning, "workspace.definitions", "No definitions file provided by client");

    const PlatformDefinitionConfiguration definitionConfiguration = platform->getDefinitionConfiguration();
    const auto config = client->getConfiguration(rootUri);
    const bool defer = loadDefinitionsOnDemand && FFlag::LuauSolverV2 && config.platform.type == LSPPlatformConfig::Luduvo &&
                       config.platform.featureEnabled("definitions.loadOnDemand") && disabledGlobals.empty() && client->definitionsFiles.empty() &&
                       definitionConfiguration.globalPolicy != PlatformGlobalDefinitionsPolicy::DefinitionFilesOnly &&
                       !platformDefinitionEnvironments.empty() && platform->getRequirements(true).empty();
    if (defer)
    {
        for (auto& environment : platformDefinitionEnvironments)
        {
            const auto name = environment.environmentName;
            frontend.addEnvironment(name);
            pendingDefinitionEnvironments.emplace(name, std::move(environment));
        }
        platform->setDefinitionEnvironmentsActive(true);
    }
    else
    {
        PlatformDefinitionLoadResult loadResult =
            PlatformDefinitionLoader(*this).load(definitionConfiguration, std::move(platformDefinitionEnvironments));
        platform->setDefinitionEnvironmentsActive(loadResult.platformDefinitionsActive);
        platform->reportDefinitionLoadWarnings(client, loadResult.platformWarnings);
    }

    if (!disabledGlobals.empty())
    {
        client->sendTrace("workspace initialization: removing disabled globals");
        clearDisabledGlobals(client, frontend.globals, disabledGlobals);
        if (!FFlag::LuauSolverV2)
            clearDisabledGlobals(client, frontend.globalsForAutocomplete, disabledGlobals);
        client->sendTrace("workspace initialization: removing disabled globals COMPLETED");
    }

    Luau::freeze(frontend.globals.globalTypes);
    if (!FFlag::LuauSolverV2)
        Luau::freeze(frontend.globalsForAutocomplete.globalTypes);
}

void WorkspaceFolder::ensureDefinitionEnvironments(const Luau::ModuleName& moduleName)
{
    if (pendingDefinitionEnvironments.empty())
        return;
    frontend.parse(moduleName);
    std::vector<Luau::ModuleName> pending{moduleName};
    std::unordered_set<Luau::ModuleName> visited{moduleName};
    std::vector<std::string> required;
    for (size_t i = 0; i < pending.size(); ++i)
    {
        const auto source = frontend.getSourceModule(pending[i]);
        if (source && source->environmentName && pendingDefinitionEnvironments.count(*source->environmentName))
            if (std::find(required.begin(), required.end(), *source->environmentName) == required.end())
                required.push_back(*source->environmentName);
        if (const auto node = frontend.sourceNodes.find(pending[i]); node != frontend.sourceNodes.end())
            for (const auto& dependency : node->second->requireSet)
                if (visited.insert(dependency).second)
                    pending.push_back(dependency);
    }
    if (required.empty())
        return;

    auto& arena = frontend.globals.globalTypes;
    struct UnfrozenArena
    {
        Luau::TypeArena& arena;
        explicit UnfrozenArena(Luau::TypeArena& arena)
            : arena(arena)
        {
            Luau::unfreeze(arena);
        }
        ~UnfrozenArena()
        {
            Luau::freeze(arena);
        }
    } editing(arena);

    PlatformDefinitionLoader loader(*this);
    std::vector<std::string> warnings;
    for (const auto& name : required)
    {
        auto environment = pendingDefinitionEnvironments.extract(name);
        loader.loadEnvironment(environment.mapped(), frontend.getEnvironmentScope(name), warnings);
    }
    platform->reportDefinitionLoadWarnings(client, warnings);
}

void WorkspaceFolder::lazyInitialize()
{
    if (isReady)
        return;

    LUAU_TIMETRACE_SCOPE("WorkspaceFolder::lazyInitialize", "LSP");

    if (isNullWorkspace())
    {
        client->sendTrace("initializing null workspace");
        setupWithConfiguration(client->globalConfig);
    }
    else
    {
        client->sendTrace("initializing workspace: " + rootUri.toString());
        auto config = client->getConfiguration(rootUri);
        setupWithConfiguration(config);
    }

    isReady = true;
}

void WorkspaceFolder::setupWithConfiguration(const ClientConfiguration& configuration)
{
    logging::logger().configure(configuration.reporting);
    logging::write(logging::Level::Debug, "server.configuration", "Applying workspace configuration: " + rootUri.toString());
    LUAU_TIMETRACE_SCOPE("WorkspaceFolder::setupWithConfiguration", "LSP");
    client->sendTrace("workspace: setting up with configuration");

    // Apply first-time configuration
    if (!appliedFirstTimeConfiguration)
    {
        appliedFirstTimeConfiguration = true;

        client->sendTrace("workspace: first time configuration, setting appropriate platform");
        platform = LSPPlatform::getPlatform(configuration, &fileResolver, this);
        fileResolver.platform = platform.get();
        fileResolver.requireSuggester = fileResolver.platform->getRequireSuggester();

        registerTypes(configuration.types.disabledGlobals);
    }

    client->sendTrace("workspace: apply platform-specific configuration");

    platform->setupWithConfiguration(configuration);

    // Configure plugins
    if (configuration.plugins.enabled && !configuration.plugins.paths.empty())
    {
        client->sendTrace("workspace: configuring plugins");

        // Always recreate the plugin manager to ensure clean state
        fileResolver.pluginManager = std::make_unique<Luau::LanguageServer::Plugin::PluginManager>(client, Luau::NotNull<WorkspaceFolder>{this});

        size_t loadedCount = fileResolver.pluginManager->configure(configuration.plugins.paths, configuration.plugins.timeoutMs);
        client->log(logging::Level::Info, "workspace.definitions",
            "Loaded " + std::to_string(loadedCount) + " of " + std::to_string(configuration.plugins.paths.size()) + " plugins");

        // Clear plugin document cache when plugins change
        fileResolver.clearPluginDocuments();
    }
    else if (fileResolver.pluginManager)
    {
        // Plugins disabled - clear plugin manager and caches
        fileResolver.pluginManager.reset();
        fileResolver.clearPluginDocuments();
    }

    if (configuration.index.enabled)
        indexFiles(configuration);

    client->sendTrace("workspace: setting up with configuration COMPLETED");
}
