#include "doctest.h"
#include "LSP/LanguageServer.hpp"
#include "Protocol/Lifecycle.hpp"
#include "TestClient.h"
#include "Fixture.h"

TEST_SUITE_BEGIN("LanguageServer");

LUAU_FASTFLAG(DebugLuauTimeTracing)
LUAU_FASTFLAG(LuauSolverV2)

TEST_CASE("language_server_handles_fflags_in_initialization_options")
{
    TestClient client;
    LanguageServer server(&client, std::nullopt);

    InitializationOptions initializationOptions{};
    initializationOptions.fflags.insert_or_assign("DebugLuauTimeTracing", "True");

    lsp::InitializeParams params;
    params.initializationOptions = initializationOptions;
    server.onRequest(0, "initialize", params);

    CHECK_EQ(FFlag::DebugLuauTimeTracing.value, true);

    server.shutdown();

    // NOTE: Setting FFlags can virally affect other tests! We must reset here
    FFlag::DebugLuauTimeTracing.value = false;
}

TEST_CASE("language_server_accepts_an_editor_configuration_namespace")
{
    TestClient client;
    LanguageServer server(&client, std::nullopt);

    InitializationOptions initializationOptions{};
    initializationOptions.configurationSection = "luduvo-lsp";

    lsp::InitializeParams params;
    params.initializationOptions = initializationOptions;
    server.onRequest(0, "initialize", params);

    CHECK_EQ(client.configurationSection, "luduvo-lsp");
    server.shutdown();
}

TEST_CASE("language_server_advertises_luduvo_context_commands")
{
    const lsp::ServerCapabilities capabilities = LanguageServer::getServerCapabilities();
    REQUIRE(capabilities.executeCommandProvider);
    const std::vector<std::string>& commands = capabilities.executeCommandProvider->commands;
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.addProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.inspectProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.chooseProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.refreshProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.resetProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.resolveProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.contextHelperStatus") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.cleanProjectContext") != commands.end());
    CHECK(std::find(commands.begin(), commands.end(), "luduvo.forgetProjectContext") != commands.end());
}

TEST_CASE("language_server_lazily_initializes_workspace_folders")
{
    TestClient client;
    LanguageServer server(&client, std::nullopt);

    // Indexing throws errors as the workspace doesn't exist
    client.globalConfig.index.enabled = false;
    client.globalConfig.platform.type = LSPPlatformConfig::Roblox;

    auto workspaceUri = Uri::file("project");

    lsp::InitializeParams initializeParams;
    std::vector<lsp::WorkspaceFolder> workspaceFolders;
    workspaceFolders.emplace_back(lsp::WorkspaceFolder{workspaceUri, "project"});
    initializeParams.workspaceFolders = workspaceFolders;

    server.onRequest(0, "initialize", initializeParams);
    server.onNotification("initialized", std::make_optional(lsp::InitializedParams{}));

    auto uri = workspaceUri.resolvePath("example.luau");
    auto workspaceFolder = server.findWorkspace(uri, /* shouldInitialize= */ false);

    REQUIRE(workspaceFolder);
    CHECK_FALSE(workspaceFolder->isNullWorkspace());
    CHECK_FALSE(workspaceFolder->isReady);

    lsp::DidOpenTextDocumentParams openParams;
    openParams.textDocument = {uri, "luau", 0, "print()"};
    server.onNotification("textDocument/didOpen", std::make_optional(openParams));

    CHECK(workspaceFolder->isReady);

    server.shutdown();
}

TEST_CASE("language_server_uses_luduvo_project_definitions_for_standalone_scripts")
{
    ScopedFastFlag solver{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_standalone_script");
    const auto root = Uri::file(temp.write_child("place/project.json", "{}")).parent().value();
    const auto script = Uri::file(temp.write_child("place/scripts/Tools.server.luau", ""));
    const auto module = Uri::file(temp.write_child("place/scripts/Helper.luau", ""));
    const auto other = Uri::file(temp.write_child("other/Loose.luau", ""));
    temp.write_child("place/luduvo.d.luau", "declare projectValue: number");
    temp.write_child("place/luduvo.client.d.luau", "declare projectValue: string");
    temp.write_child("content/current", "23\n");
    temp.write_child("content/versions/23/stdlib/tools.luau", "return { Number = 42 }");

    TestClient client;
    client.globalConfig.platform.type = LSPPlatformConfig::Luduvo;
    client.globalConfig.platform.luduvo.context.enabled = false;
    client.globalConfig.platform.luduvo.dataDirectory = temp.path();
    client.globalConfig.index.enabled = false;
    LanguageServer server(&client, std::nullopt);
    server.onRequest(0, "initialize", lsp::InitializeParams{});
    server.onNotification("initialized", std::make_optional(lsp::InitializedParams{}));

    lsp::DidOpenTextDocumentParams open;
    open.textDocument = {script, "luau", 0,
        "--!strict\nlocal value: number = projectValue\n"
        "local number: number = require('@luduvo/tools').Number\nprint(value, number)"};
    server.onNotification("textDocument/didOpen", std::make_optional(open));

    const auto workspace = server.findWorkspace(script, false);
    REQUIRE(workspace);
    CHECK(workspace->rootUri == root);
    CHECK(server.findWorkspace(module, false) == workspace);
    CHECK(server.findWorkspace(other, false)->isNullWorkspace());
    CHECK(workspace->checkStrict(workspace->fileResolver.getModuleName(script), nullptr).errors.empty());
    server.shutdown();
}

TEST_CASE("language_server_can_process_string_ids")
{
    TestClient client;
    LanguageServer server(&client, std::nullopt);

    auto workspaceUri = Uri::file("project");
    lsp::InitializeParams initializeParams;
    std::vector<lsp::WorkspaceFolder> workspaceFolders;
    workspaceFolders.emplace_back(lsp::WorkspaceFolder{workspaceUri, "project"});
    initializeParams.workspaceFolders = workspaceFolders;

    server.handleMessage(json_rpc::JsonRpcMessage{"0", "initialize", initializeParams});
    server.shutdown();

    REQUIRE(client.errorQueue.empty());
}

TEST_SUITE_END();
