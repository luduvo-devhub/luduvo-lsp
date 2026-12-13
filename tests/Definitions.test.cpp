#include "doctest.h"
#include "Fixture.h"
#include "Platform/RobloxPlatform.hpp"
#include "Platform/luduvo/LuduvoBindings.hpp"
#include "Platform/luduvo/LuduvoDefinitionResolver.hpp"
#include "Platform/luduvo/LuduvoResourceCatalog.hpp"
#include "Platform/luduvo/context/LuduvoContextStore.hpp"
#include "TempDir.h"
#include "LuauFileUtils.hpp"

#include <algorithm>

using namespace Luau::LanguageServer;

TEST_SUITE_BEGIN("Definitions");

TEST_CASE("luduvo_resource_catalog_resolves_group_sources")
{
    TempDir temp("luduvo_resource_catalog");
    temp.write_child("content/current", "42\n");
    temp.touch_child("content/versions/42/prefabs/Installed.ldv");
    temp.touch_child("content/versions/42/prefabs/Another.LDV");
    temp.touch_child("content/versions/42/prefabs/ignored.txt");

    LuduvoResourceCatalog catalog(R"({
        "formatVersion": 2,
        "resources": {
            "component": [{"name": "Position", "documentation": "World-space position"}, "Health", "Position"],
            "prefab": ["Bundled"]
        }
    })");
    ClientLuduvoConfiguration config;
    config.dataDirectory = temp.path();
    catalog.configure(config);

    CHECK_EQ(catalog.names("component"), std::vector<std::string>({"Health", "Position"}));
    CHECK_EQ(catalog.names("prefab"), std::vector<std::string>({"Another", "Installed"}));
    REQUIRE(catalog.group("component"));
    CHECK_EQ(catalog.group("component")->kind, "component");
    REQUIRE_EQ(catalog.group("component")->resources.size(), 2);
    CHECK(catalog.group("component")->resources[0].builtIn);
    CHECK_EQ(catalog.group("component")->resources[1].documentation, "World-space position");
    REQUIRE(catalog.group("prefab"));
    REQUIRE_EQ(catalog.group("prefab")->resources.size(), 2);
    CHECK(catalog.group("prefab")->resources[0].builtIn);

    TempDir roaming("luduvo_resource_catalog_roaming");
    roaming.write_child("Client/content/current", "50\n");
    roaming.touch_child("Client/content/versions/50/prefabs/Preferred.ldv");
    config.directories.roaming = roaming.path();
    catalog.configure(config);
    CHECK_EQ(catalog.names("prefab"), std::vector<std::string>({"Preferred"}));
    config.directories.roaming.clear();

    config.resources.sources["custom-components"].values = {
        "Custom", ClientLuduvoResourcesConfiguration::Source::Value{"Documented", "Project component documentation"}};
    config.resources.sources["default-states"].values = {"Running", "Idle"};
    config.resources.groups["component"] = {"string", true, {"custom-components"}};
    config.resources.groups["animation-state"] = {"string", false, {"default-states"}};
    catalog.configure(config);
    CHECK_EQ(catalog.names("component"), std::vector<std::string>({"Custom", "Documented", "Health", "Position"}));
    const auto documented = std::find_if(catalog.group("component")->resources.begin(), catalog.group("component")->resources.end(),
        [](const LuduvoResourceName& resource)
        {
            return resource.name == "Documented";
        });
    REQUIRE(documented != catalog.group("component")->resources.end());
    CHECK_EQ(documented->documentation, "Project component documentation");
    CHECK_FALSE(documented->builtIn);
    REQUIRE(catalog.group("animation-state"));
    CHECK_EQ(catalog.names("animation-state"), std::vector<std::string>({"Idle", "Running"}));
    CHECK_FALSE(catalog.group("animation-state")->resources[0].builtIn);

    config.resources.groups["prefab"] = {"string", false, {}};
    config.resources.groups["component"] = {"string", false, {"custom-components"}};
    catalog.configure(config);
    CHECK(catalog.names("prefab").empty());
    CHECK_EQ(catalog.names("component"), std::vector<std::string>({"Custom", "Documented"}));
    REQUIRE(catalog.group("component"));
    REQUIRE_EQ(catalog.group("component")->resources.size(), 2);
    CHECK_FALSE(catalog.group("component")->resources[0].builtIn);

    LuduvoResourceCatalog legacyCatalog(R"({"formatVersion": 1, "resources": {"component": ["Position"]}})");
    legacyCatalog.configure(ClientLuduvoConfiguration{});
    CHECK_EQ(legacyCatalog.names("component"), std::vector<std::string>({"Position"}));

    config.resources.groups["missing-group"] = {"string", false, {"missing-source"}};
    catalog.configure(config);
    REQUIRE_EQ(catalog.configurationWarnings().size(), 1);
    CHECK(catalog.configurationWarnings()[0].find("missing-source") != std::string::npos);
}

TEST_CASE("use_platform_metadata_from_first_registered_definitions_file")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri(), std::nullopt);

    client.definitionsFiles.emplace("@roblox", "./tests/testdata/standard_definitions.d.luau");
    client.definitionsFiles.emplace("@roblox1", "./tests/testdata/extra_definitions_relying_on_mutations.d.luau");

    workspace.setupWithConfiguration(defaultTestClientConfiguration());
    workspace.isReady = true;

    REQUIRE(workspace.definitionsFileMetadata);

    RobloxDefinitionsFileMetadata metadata = workspace.definitionsFileMetadata.value();
    REQUIRE(!metadata.SERVICES.empty());
    REQUIRE(!metadata.CREATABLE_INSTANCES.empty());
}

TEST_CASE("handles_definitions_files_relying_on_mutations")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);

    client.definitionsFiles.emplace("@roblox", "./tests/testdata/standard_definitions.d.luau");
    client.definitionsFiles.emplace("@roblox1", "./tests/testdata/extra_definitions_relying_on_mutations.d.luau");

    workspace.setupWithConfiguration(defaultTestClientConfiguration());
    workspace.isReady = true;

    auto document = newDocument(workspace, "foo.luau", R"(
        local x: ExtraDataRelyingOnMutations
        local y = x.RigType
    )");

    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    REQUIRE(result.errors.empty());
}

TEST_CASE("dont_crash_when_mutating_a_definitions_file_that_does_not_contain_expected_state")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri(), std::nullopt);

    client.definitionsFiles.emplace("@roblox", "./tests/testdata/bad_standard_definitions.d.luau");

    workspace.setupWithConfiguration(defaultTestClientConfiguration());

    REQUIRE(workspace.definitionsFileMetadata);
}

TEST_CASE("support_disabling_global_types")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);

    auto config = defaultTestClientConfiguration();
    config.types.disabledGlobals = {
        "table",
    };

    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "foo.luau", R"(
        --!strict
        local x = string.split("", "")
        local y = table.insert({}, 1)
    )");

    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    REQUIRE_EQ(result.errors.size(), 1);

    auto err = Luau::get<Luau::UnknownSymbol>(result.errors[0]);
    REQUIRE(err);
    CHECK_EQ(err->name, "table");
    CHECK_EQ(err->context, Luau::UnknownSymbol::Context::Binding);
}

TEST_CASE("support_disabling_methods_in_global_types")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);

    auto config = defaultTestClientConfiguration();
    config.types.disabledGlobals = {
        "table.insert",
    };

    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "foo.luau", R"(
        --!strict
        local x = table.find({}, "value")
        local y = table.insert({}, 1)
    )");

    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    REQUIRE_EQ(result.errors.size(), 1);

    auto err = Luau::get<Luau::UnknownProperty>(result.errors[0]);
    REQUIRE(err);
    CHECK_EQ(Luau::toString(err->table), "typeof(table)");
    CHECK_EQ(err->key, "insert");
}

TEST_CASE("package_name_is_recorded_onto_the_loaded_types")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);

    client.definitionsFiles.emplace("@example", "./tests/testdata/standard_definitions.d.luau");

    workspace.setupWithConfiguration(defaultTestClientConfiguration());
    workspace.isReady = true;

    auto document = newDocument(workspace, "foo.luau", R"(
        local x: Instance
    )");

    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    auto module = workspace.frontend.moduleResolver.getModule(workspace.fileResolver.getModuleName(document));
    REQUIRE(module);

    auto binding = module->getModuleScope()->linearSearchForBinding("x");
    REQUIRE(binding);

    auto ty = Luau::follow(binding->typeId);
    CHECK_EQ(ty->documentationSymbol, "@example/globaltype/Instance");

    auto ctv = Luau::get<Luau::ExternType>(ty);
    REQUIRE(ctv);
    CHECK_EQ(ctv->definitionModuleName, "@example");
}

TEST_CASE("support_disabling_methods_in_extern_types_globals")
{
    TestClient client;
    auto workspace = WorkspaceFolder(&client, "$TEST_WORKSPACE", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);

    client.definitionsFiles.emplace("@roblox", "./tests/testdata/standard_definitions.d.luau");

    auto config = defaultTestClientConfiguration();
    config.types.disabledGlobals = {
        "game.BindToClose",
    };

    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "foo.luau", R"(
        --!strict
        game:BindToClose(function() end)
    )");

    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    REQUIRE_EQ(result.errors.size(), 1);

    auto err = Luau::get<Luau::UnknownProperty>(result.errors[0]);
    REQUIRE(err);
    CHECK_EQ(Luau::toString(err->table), "DataModel");
    CHECK_EQ(err->key, "BindToClose");
}

TEST_CASE_FIXTURE(Fixture, "type_functions_in_definition_files_work")
{
    ENABLE_NEW_SOLVER();

    loadDefinition("@test", R"(
        export type function foo(ty)
            return types.negationof(ty)
        end
    )");

    auto result = check(R"(
        local x: foo<number> = nil :: any
    )");
    REQUIRE(result.errors.empty());
}

TEST_SUITE_END();

TEST_SUITE_BEGIN("LuduvoDefinitions");

TEST_CASE("luduvo_platform_loads_bundled_definitions_without_client_files")
{
    LuduvoFixture fixture("luduvo_bundled_definitions");
    REQUIRE(fixture.client.definitionsFiles.empty());
    CHECK_EQ(fixture.config.platform.luduvo.dataDirectory, fixture.tempDir.path());
    auto document = fixture.newDocument("luduvo-test.server.luau", R"(
        --!strict
        local entity: Entity = self
        entity.Anchored = true
        local world = World
    )");
    auto result = fixture.workspace.frontend.check(fixture.workspace.fileResolver.getModuleName(document));
    REQUIRE(result.errors.empty());

    auto badDocument = fixture.newDocument("luduvo-bad.server.luau", R"(
        --!strict
        self.Anchored = "wrong"
    )");
    auto badResult = fixture.workspace.frontend.check(fixture.workspace.fileResolver.getModuleName(badDocument));
    REQUIRE_EQ(badResult.errors.size(), 1);
}

TEST_CASE("luduvo_world_query_does_not_match_wildcard_overloads_for_components")
{
    const std::string definitions = R"(
        declare extern type WorldType with end
        declare extern type Character with end
        declare Component: { Character: { read _val: Character } }
        declare World: WorldType & {
            read Query: (<T>(a: { read _any: T }) -> { T }) & (<A>(a: { read _val: A }) -> { A }),
        }
    )";
    LuduvoFixture fixture("luduvo_query_overloads", {}, definitions, definitions);
    const auto document = fixture.newDocument("query.server.luau", R"(--!strict
        local query = World.Query(Component.Character)
        local ok: Character = query[1]
        local bad: number = query[1]
    )");
    const auto result = fixture.workspace.checkStrict(fixture.workspace.fileResolver.getModuleName(document), nullptr);
    REQUIRE_EQ(result.errors.size(), 1);
    CHECK_EQ(result.errors.front().location.begin.line, 3);
}

TEST_CASE("luduvo_platform_ignores_unused_lifecycle_functions")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_lifecycle_functions");
    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "$LUDUVO_LINT_TEST", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "luduvo-lifecycle.luau", R"(
        local function Update(dt) print(dt) end
        local function PhysicsUpdate(dt) print(dt) end
        local function Migrate(old) print(old) end
        local function StillUnused() end
    )");
    auto result = workspace.checkSimple(workspace.fileResolver.getModuleName(document), nullptr);
    REQUIRE_EQ(result.lintResult.warnings.size(), 1);
    CHECK(result.lintResult.warnings[0].text.find("StillUnused") != std::string::npos);
}

TEST_CASE("luduvo_platform_configuration_round_trips")
{
    auto config = json::parse(
        R"({"platform":{"type":"luduvo","luduvo":{"dataDirectory":"data","directories":{"roaming":"roaming-data","local":"local-data"},"context":{"enabled":true,"autoDump":true},"notifications":{"categories":{"context.updated":false}},"definitions":{"serverOverride":"server.luau","clientOverride":"client.luau","defaultScriptSide":"client","globalPolicy":"preferDefinitionFiles","conflictWinner":"definitionFiles","exposePrivateTypes":false},"hover":{"presentation":"standard","maxTitleLength":null,"maxTypeDefinitionLength":4096},"resources":{"groups":{"component":{"dataType":"string","includeBuiltins":false,"sources":["test-components"]},"prefab":{"dataType":"string","includeBuiltins":false,"sources":[]}},"sources":{"test-components":{"provider":"static","values":["Health",{"name":"Position","documentation":"World-space position"}]}},"bindings":[{"symbol":"MyLibrary.Query","parameter":"components","kind":"component","variadic":true,"pluralResourceNoun":true}],"completion":{"enabled":false,"disabledKinds":["component"],"disabledApis":["game.World.Query"]}}}}})")
                      .get<ClientConfiguration>();
    CHECK(config.platform.type == LSPPlatformConfig::Luduvo);
    CHECK_EQ(config.platform.luduvo.dataDirectory, "data");
    CHECK_EQ(config.platform.luduvo.directories.roaming, "roaming-data");
    CHECK_EQ(config.platform.luduvo.directories.local, "local-data");
    CHECK(config.platform.luduvo.context.enabled);
    CHECK(config.platform.luduvo.context.autoDump);
    CHECK_EQ(config.platform.luduvo.notifications.categories, std::map<std::string, bool>{{"context.updated", false}});
    CHECK_EQ(config.platform.luduvo.definitions.serverOverride, "server.luau");
    CHECK_EQ(config.platform.luduvo.definitions.clientOverride, "client.luau");
    CHECK(config.platform.luduvo.definitions.defaultScriptSide == LuduvoScriptSide::Client);
    CHECK(config.platform.luduvo.definitions.globalPolicy == LuduvoGlobalDefinitionsPolicy::PreferDefinitionFiles);
    CHECK(config.platform.luduvo.definitions.conflictWinner == LuduvoDefinitionConflictWinner::DefinitionFiles);
    CHECK_FALSE(config.platform.luduvo.definitions.exposePrivateTypes);
    CHECK(config.platform.luduvo.hover.presentation == LuduvoHoverPresentation::Standard);
    CHECK_FALSE(config.platform.luduvo.hover.maxTitleLength);
    REQUIRE(config.platform.luduvo.hover.maxTypeDefinitionLength);
    CHECK_EQ(*config.platform.luduvo.hover.maxTypeDefinitionLength, 4096);
    CHECK_EQ(config.platform.luduvo.resources.groups.at("component").dataType, "string");
    CHECK_FALSE(config.platform.luduvo.resources.groups.at("component").includeBuiltins);
    CHECK_EQ(config.platform.luduvo.resources.groups.at("component").sources, std::vector<std::string>({"test-components"}));
    CHECK(config.platform.luduvo.resources.groups.at("prefab").sources.empty());
    CHECK_EQ(config.platform.luduvo.resources.sources.at("test-components").provider, "static");
    const auto& componentValues = config.platform.luduvo.resources.sources.at("test-components").values;
    REQUIRE_EQ(componentValues.size(), 2);
    CHECK_EQ(componentValues[0].name, "Health");
    CHECK_FALSE(componentValues[0].documentation);
    CHECK_EQ(componentValues[1].name, "Position");
    CHECK_EQ(componentValues[1].documentation, "World-space position");
    REQUIRE_EQ(config.platform.luduvo.resources.bindings.size(), 1);
    CHECK_EQ(config.platform.luduvo.resources.bindings[0].symbol, "MyLibrary.Query");
    CHECK_EQ(config.platform.luduvo.resources.bindings[0].parameter, "components");
    CHECK_EQ(config.platform.luduvo.resources.bindings[0].kind, "component");
    CHECK(config.platform.luduvo.resources.bindings[0].variadic);
    CHECK(config.platform.luduvo.resources.bindings[0].pluralResourceNoun);
    CHECK_FALSE(config.platform.luduvo.resources.completion.enabled);
    CHECK_EQ(config.platform.luduvo.resources.completion.disabledKinds, std::vector<std::string>{"component"});
    CHECK_EQ(config.platform.luduvo.resources.completion.disabledApis, std::vector<std::string>{"game.World.Query"});
    CHECK(json(config)["platform"]["type"] == "luduvo");
    CHECK(json(config)["platform"]["luduvo"]["directories"]["roaming"] == "roaming-data");
    CHECK(json(config)["platform"]["luduvo"]["directories"]["local"] == "local-data");
    CHECK(json(config)["platform"]["luduvo"]["context"]["enabled"]);
    CHECK(json(config)["platform"]["luduvo"]["context"]["autoDump"]);
    CHECK(json(config)["platform"]["luduvo"]["definitions"]["defaultScriptSide"] == "client");
    CHECK(json(config)["platform"]["luduvo"]["definitions"]["globalPolicy"] == "preferDefinitionFiles");
    CHECK(json(config)["platform"]["luduvo"]["hover"]["presentation"] == "standard");
    CHECK(json(config)["platform"]["luduvo"]["hover"]["maxTitleLength"].is_null());
    CHECK(json(config)["platform"]["luduvo"]["hover"]["maxTypeDefinitionLength"] == 4096);
    CHECK(json(config)["platform"]["luduvo"]["resources"]["groups"]["component"]["dataType"] == "string");
    CHECK_FALSE(json(config)["platform"]["luduvo"]["resources"]["groups"]["component"]["includeBuiltins"]);
    CHECK(json(config)["platform"]["luduvo"]["resources"]["groups"]["component"]["sources"] == json::array({"test-components"}));
    CHECK(json(config)["platform"]["luduvo"]["resources"]["groups"]["prefab"]["sources"] == json::array());
    CHECK(json(config)["platform"]["luduvo"]["resources"]["sources"]["test-components"]["provider"] == "static");
    CHECK(json(config)["platform"]["luduvo"]["resources"]["sources"]["test-components"]["values"] ==
          json::array({"Health", {{"name", "Position"}, {"documentation", "World-space position"}}}));
    CHECK(json(config)["platform"]["luduvo"]["resources"]["bindings"][0]["parameter"] == "components");
    CHECK(json(config)["platform"]["luduvo"]["resources"]["bindings"][0]["variadic"]);
    CHECK(json(config)["platform"]["luduvo"]["resources"]["bindings"][0]["pluralResourceNoun"]);
    CHECK_FALSE(json(config)["platform"]["luduvo"]["resources"]["completion"]["enabled"]);
}

TEST_CASE("luduvo_resource_configuration_defaults")
{
    ClientConfiguration config;
    CHECK(config.platform.luduvo.directories.roaming.empty());
    CHECK(config.platform.luduvo.directories.local.empty());
    CHECK_FALSE(config.platform.luduvo.context.enabled);
    CHECK(config.platform.luduvo.resources.groups.empty());
    CHECK(config.platform.luduvo.resources.sources.empty());
    CHECK(config.platform.luduvo.resources.bindings.empty());
    CHECK(config.platform.luduvo.resources.completion.enabled);
    CHECK(config.platform.luduvo.resources.completion.disabledKinds.empty());
    CHECK(config.platform.luduvo.resources.completion.disabledApis.empty());
}

TEST_CASE("luduvo_general_bindings_round_trip")
{
    const json input = json::parse(R"({
        "platform": {"luduvo": {
            "bindings": [
                {"symbol": "MyLibrary.Spawn", "kind": "resource", "target": {"parameter": "name"}, "group": "prefab"},
                {"symbol": "Color3.fromRGB", "kind": "color", "target": {"parameters": ["r", "g", "b"]}, "encoding": "rgb255"},
                {"symbol": "Color3.fromHex", "kind": "color", "parameter": "hex", "encoding": "hex"}
            ]
        }}
    })");
    const ClientConfiguration config = input.get<ClientConfiguration>();
    REQUIRE_EQ(config.platform.luduvo.bindings.size(), 3);
    CHECK_EQ(config.platform.luduvo.bindings[0].kind, "resource");
    CHECK_EQ(config.platform.luduvo.bindings[0].group, "prefab");
    REQUIRE(config.platform.luduvo.bindings[0].target);
    CHECK_EQ(config.platform.luduvo.bindings[0].target->parameter, "name");
    REQUIRE(config.platform.luduvo.bindings[1].target);
    CHECK_EQ(config.platform.luduvo.bindings[1].target->parameters, std::vector<std::string>({"r", "g", "b"}));
    CHECK_EQ(config.platform.luduvo.bindings[2].encoding, "hex");

    const json output = config;
    CHECK_EQ(output["platform"]["luduvo"]["bindings"][0]["group"], "prefab");
    CHECK_EQ(output["platform"]["luduvo"]["bindings"][0]["target"]["parameter"], "name");
    CHECK_EQ(output["platform"]["luduvo"]["bindings"][1]["target"]["parameters"], json::array({"r", "g", "b"}));
    CHECK_EQ(output["platform"]["luduvo"]["bindings"][2]["kind"], "color");
}

TEST_CASE("luduvo_binding_registry_rejects_unsupported_and_incomplete_bindings")
{
    ClientLuduvoConfiguration config;
    config.bindings.push_back({"Paint", "future-kind"});
    config.bindings.push_back({"Paint", "color", "red", {}, {}, "rgb"});
    ClientLuduvoBindingConfiguration ambiguous;
    ambiguous.symbol = "Paint";
    ambiguous.kind = "resource";
    ambiguous.parameter = "legacy";
    ambiguous.group = "prefab";
    ambiguous.target = ClientLuduvoBindingConfiguration::Target{"current"};
    config.bindings.push_back(std::move(ambiguous));

    LuduvoBindingRegistry registry;
    registry.configure(config);
    REQUIRE_EQ(registry.configurationWarnings().size(), 3);
    CHECK(registry.configurationWarnings()[0].find("unsupported kind") != std::string::npos);
    CHECK(registry.configurationWarnings()[1].find("requires 3") != std::string::npos);
    CHECK(registry.configurationWarnings()[2].find("cannot combine target") != std::string::npos);
}

TEST_CASE("luduvo_rich_hover_configuration_defaults")
{
    ClientConfiguration config;
    CHECK(config.platform.luduvo.hover.presentation == LuduvoHoverPresentation::Rich);
    REQUIRE(config.platform.luduvo.hover.maxTitleLength);
    CHECK_EQ(*config.platform.luduvo.hover.maxTitleLength, 96);
    REQUIRE(config.platform.luduvo.hover.maxTypeDefinitionLength);
    CHECK_EQ(*config.platform.luduvo.hover.maxTypeDefinitionLength, 2000);
}

TEST_CASE("luduvo_is_the_default_platform")
{
    ClientConfiguration config;
    CHECK(config.platform.type == LSPPlatformConfig::Luduvo);
    CHECK(json(config)["platform"]["type"] == "luduvo");
}

TEST_CASE("luduvo_platform_selects_server_and_client_types_from_file_names")
{
    LuduvoFixture fixture("luduvo_surface_types", LuduvoFixture::Api::Legacy54);
    auto& workspace = fixture.workspace;

    auto serverDocument = newDocument(workspace, "physics.server.luau", "--!strict\nlocal explode = game.Physics.Explode");
    auto clientDocument = newDocument(workspace, "physics.client.luau", "--!strict\nlocal explode = game.Physics.Explode");
    auto plainDocument = newDocument(workspace, "physics.luau", "--!strict\nlocal explode = game.Physics.Explode");

    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(serverDocument)).errors.empty());
    CHECK_EQ(workspace.frontend.check(workspace.fileResolver.getModuleName(clientDocument)).errors.size(), 1);
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(plainDocument)).errors.empty());

    CHECK_EQ(*workspace.fileResolver.getEnvironmentForModule(workspace.fileResolver.getModuleName(serverDocument)), "LuduvoServer");
    CHECK_EQ(*workspace.fileResolver.getEnvironmentForModule(workspace.fileResolver.getModuleName(clientDocument)), "LuduvoClient");
}

TEST_CASE("luduvo_platform_exposes_named_types_in_side_specific_environments")
{
    auto config = defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_side_specific_named_types", LuduvoFixture::Api::Legacy54, config);
    auto& workspace = fixture.workspace;

    auto serverDocument = newDocument(
        workspace, "raycast.server.luau", "--!strict\nlocal hit: RaycastResult? = game.Physics.Raycast(Vector3.zero, Vector3.yAxis, 100)");
    auto clientDocument = newDocument(
        workspace, "raycast.client.luau", "--!strict\nlocal hit: RaycastResult? = game.Physics.Raycast(Vector3.zero, Vector3.yAxis, 100)");

    const auto serverScope = workspace.frontend.getEnvironmentScope("LuduvoServer");
    const auto clientScope = workspace.frontend.getEnvironmentScope("LuduvoClient");
    REQUIRE(serverScope);
    REQUIRE(clientScope);
    CHECK(serverScope->exportedTypeBindings.find("RaycastResult") != serverScope->exportedTypeBindings.end());
    CHECK(clientScope->exportedTypeBindings.find("RaycastResult") != clientScope->exportedTypeBindings.end());

    const auto serverResult = workspace.frontend.check(workspace.fileResolver.getModuleName(serverDocument));
    const auto clientResult = workspace.frontend.check(workspace.fileResolver.getModuleName(clientDocument));
    if (!serverResult.errors.empty())
        CAPTURE(Luau::toString(serverResult.errors.front()));
    if (!clientResult.errors.empty())
        CAPTURE(Luau::toString(clientResult.errors.front()));
    CHECK(serverResult.errors.empty());
    CHECK(clientResult.errors.empty());
}

TEST_CASE("luduvo_platform_can_leave_private_definition_types_private")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_private_definition_types");
    const std::string serverDefinitions =
        temp.write_child("server.luau", "type PrivateAlias = string\ndeclare valueUsingPrivateAlias: PrivateAlias\n");

    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.serverOverride = serverDefinitions;
    config.platform.luduvo.definitions.exposePrivateTypes = false;
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "$LUDUVO_PRIVATE_TYPE_TEST", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto valueDocument = newDocument(workspace, "value.server.luau", "local value: string = valueUsingPrivateAlias");
    auto aliasDocument = newDocument(workspace, "alias.server.luau", "local value: PrivateAlias = valueUsingPrivateAlias");

    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(valueDocument)).errors.empty());
    CHECK_EQ(workspace.frontend.check(workspace.fileResolver.getModuleName(aliasDocument)).errors.size(), 1);
}

TEST_CASE("luduvo_platform_uses_configured_default_and_exact_script_suffixes")
{
    auto config = defaultTestClientConfiguration();
    TempDir files("luduvo_default_environment_files");
    const auto tools = files.write_child("tools.d.luau", "declare toolOnly: number");
    auto& definitions = config.platform.luduvo.definitions;
    definitions.defaultScriptSide = LuduvoScriptSide::Client;
    definitions.defaultEnvironment = "tools";
    definitions.environments["tools"] = {std::vector<std::string>{".tool.luau"}, tools};

    LuduvoFixture fixture("luduvo_default_environment", config,
        "declare serverOnly: boolean", "declare clientOnly: boolean");

    const auto plain = fixture.newDocument("plain.luau", "--!strict\nlocal value: number = toolOnly");
    const auto clientLast = fixture.newDocument("mixed.server.client.luau", "--!strict\nlocal value: boolean = clientOnly");
    const auto serverLast = fixture.newDocument("mixed.client.server.luau", "--!strict\nlocal value: boolean = serverOnly");
    auto& workspace = fixture.workspace;
    const auto plainName = workspace.fileResolver.getModuleName(plain);
    const auto clientName = workspace.fileResolver.getModuleName(clientLast);
    const auto serverName = workspace.fileResolver.getModuleName(serverLast);

    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(plainName), "LuduvoCustom:tools");
    CHECK(workspace.checkSimple(plainName, {}).errors.empty());
    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(clientName), "LuduvoClient");
    CHECK(workspace.checkSimple(clientName, {}).errors.empty());
    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(serverName), "LuduvoServer");
    CHECK(workspace.checkSimple(serverName, {}).errors.empty());

    auto& current = fixture.client.globalConfig;
    current.platform.luduvo.definitions.defaultEnvironment.reset();
    workspace.setupWithConfiguration(current);
    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(plainName), "LuduvoClient");

    current.platform.luduvo.definitions.defaultEnvironment = "plugin";
    workspace.setupWithConfiguration(current);
    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(plainName), "LuduvoPlugin");

    current.platform.luduvo.definitions.defaultEnvironment = "typo";
    workspace.setupWithConfiguration(current);
    CHECK_EQ(workspace.fileResolver.getEnvironmentForModule(plainName), "LuduvoServer");
}

TEST_CASE("luduvo_platform_falls_back_when_configured_definitions_do_not_parse")
{
    LuduvoFixture fixture("luduvo_definition_fallback", LuduvoFixture::Api::Legacy54, defaultTestClientConfiguration(), "declare this is not Luau");
    auto& workspace = fixture.workspace;
    auto& client = fixture.client;

    auto document = newDocument(workspace, "fallback.server.luau", "local explode = game.Physics.Explode");
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(document)).errors.empty());

    size_t warningRequest = client.requestQueue.size();
    for (size_t index = 0; index < client.requestQueue.size(); ++index)
    {
        if (client.requestQueue[index].first == "window/showMessageRequest")
        {
            warningRequest = index;
            break;
        }
    }
    REQUIRE(warningRequest < client.requestQueue.size());
    REQUIRE(client.requestQueue[warningRequest].second);
    const json& warning = *client.requestQueue[warningRequest].second;
    CHECK(warning["type"] == lsp::MessageType::Warning);
    CHECK(warning["message"].get<std::string>().find("luau-lsp.platform.luduvo.dataDirectory") != std::string::npos);
    CHECK(warning["actions"][0]["title"] == "Open Luduvo Settings");

    REQUIRE(client.requestHandlers[warningRequest]);
    JsonRpcMessage response;
    response.result = json{{"title", "Open Luduvo Settings"}};
    (*client.requestHandlers[warningRequest])(response);
    REQUIRE(!client.notificationQueue.empty());
    const auto& [method, params] = client.notificationQueue.back();
    CHECK_EQ(method, "$/command");
    REQUIRE(params);
    CHECK((*params)["command"] == "workbench.action.openSettings");
    CHECK((*params)["data"] == "luau-lsp.platform.luduvo.dataDirectory");
}

TEST_CASE("luduvo_platform_prefers_installed_definitions_over_embedded_definitions")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_installed_definitions");
    temp.write_child("content/current", "42\n");
    temp.write_child("content/versions/42/defs/luduvo.d.luau", "declare installedServerOnly: string\n");

    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "$LUDUVO_INSTALLED_TEST", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "installed.server.luau", "local value: string = installedServerOnly");
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(document)).errors.empty());
}

TEST_CASE("luduvo workspace selects declarations for its saved script API level")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_level_definitions");
    temp.write_child("content/current", "18\n");
    for (const char* file : {"luduvo.d.luau", "luduvo.client.d.luau"})
    {
        temp.write_child(std::string("content/versions/18/defs/") + file,
            "-- Luduvo level 58 script API definitions (fixture)\ndeclare levelValue: string\n");
        temp.write_child(std::string("content/versions/18/defs-legacy/") + file,
            "-- Luduvo script API definitions (fixture)\ndeclare levelValue: number\n");
    }

    const auto legacy = Uri::file(temp.write_child("legacy/project.json", "{}")).parent().value();
    const auto strict = Uri::file(temp.write_child("strict/project.json", "{}")).parent().value();
    temp.write_child("Shared.luau", "--!strict\nreturn levelValue");
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.directories.context = temp.path() + "/context";
    config.platform.luduvo.context.enabled = false;
    luduvo::ContextStore store(config.platform.luduvo.directories.context);
    luduvo::WorldDumpSnapshot snapshot;
    snapshot.sceneFormat = 30;
    snapshot.scriptApiLevel = 54;
    REQUIRE(store.updateWorld(snapshot, "Legacy", legacy.fsPath()).success);
    snapshot.scriptApiLevel = 58;
    REQUIRE(store.updateWorld(snapshot, "Strict", strict.fsPath()).success);

    TestClient client;
    client.globalConfig = config;
    WorkspaceFolder legacyWorkspace(&client, "Legacy", legacy, std::nullopt);
    WorkspaceFolder strictWorkspace(&client, "Strict", strict, std::nullopt);
    legacyWorkspace.setupWithConfiguration(config);
    strictWorkspace.setupWithConfiguration(config);
    auto check = [](WorkspaceFolder& workspace, const char* script)
    {
        workspace.isReady = true;
        auto document = newDocument(workspace, "check.server.luau", script);
        return workspace.frontend.check(workspace.fileResolver.getModuleName(document)).errors.empty();
    };
    CHECK(check(strictWorkspace, "--!strict\nlocal value: string = require('../Shared')"));
    CHECK(check(legacyWorkspace, "--!strict\nlocal value: number = require('../Shared')"));

    config.platform.luduvo.definitions.scriptApiLevel = 58;
    WorkspaceFolder migrationWorkspace(&client, "Migration", legacy, std::nullopt);
    migrationWorkspace.setupWithConfiguration(config);
    CHECK(check(migrationWorkspace, "--!strict\nlocal value: string = require('../Shared')"));

    const auto candidates = resolveLuduvoDefinitionCandidates(LuduvoDefinitionKind::Server, config.platform.luduvo,
        "-- Luduvo level 58 script API definitions (fixture)\ndeclare strictOnly: string\n", 54);
    REQUIRE_EQ(candidates.size(), 1);
    REQUIRE(candidates.front().source);
    CHECK(candidates.front().source->find("levelValue: number") != std::string::npos);
}

TEST_CASE("luduvo uses archived API 54 declarations when local declarations are unavailable")
{
    auto config = defaultTestClientConfiguration();
    config.platform.luduvo.definitions.scriptApiLevel = 54;
    LuduvoFixture fixture("luduvo_embedded_api54", config);
    for (const char* script : {"embedded.server.luau", "embedded.client.luau"})
    {
        CAPTURE(script);
        const auto document = fixture.newDocument(script, R"(
            --!strict
            local events: EventTable = game.EventTable("Embedded")
        )");
        CHECK(fixture.workspace.frontend.check(fixture.workspace.fileResolver.getModuleName(document)).errors.empty());
    }
}

TEST_CASE("luduvo prefers matching declarations and keeps a fallback for newer script API levels")
{
    TempDir temp("luduvo_future_api_level");
    temp.write_child("content/current", "25\n");
    const auto write = [&](uint32_t level, const std::string& directory)
    {
        return temp.write_child(directory + "/luduvo.d.luau",
            "-- Luduvo level " + std::to_string(level) + " script API definitions (fixture)\ndeclare check: number\n");
    };
    const auto project = write(58, "project");
    write(60, "content/versions/25/defs60"); // Obsolete directory must be ignored.
    const auto api62 = write(62, "content/versions/25/defs");
    const auto legacy = temp.write_child("content/versions/25/defs-legacy/luduvo.d.luau",
        "-- Luduvo script API definitions (fixture)\ndeclare legacy: number\n");
    ClientLuduvoConfiguration config;
    config.dataDirectory = temp.path();
    const auto candidates = [&](uint32_t level)
    {
        return resolveLuduvoDefinitionCandidates(LuduvoDefinitionKind::Server, config, "", level, temp.path() + "/project");
    };
    REQUIRE_EQ(candidates(58).front().sourceUri, Uri::file(project));
    REQUIRE_EQ(candidates(60).front().sourceUri, Uri::file(project));
    REQUIRE_EQ(candidates(62).front().sourceUri, Uri::file(api62));
    const auto future = candidates(63);
    REQUIRE_EQ(future.front().sourceUri, Uri::file(api62));
    CHECK(future.front().label.find("script API 62 fallback for 63") != std::string::npos);
    REQUIRE_EQ(candidates(54).front().sourceUri, Uri::file(legacy));
}

TEST_CASE("luduvo discovers project declarations and selects custom environments by suffix")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_project_declarations");
    temp.write_child("content/current", "18\n");
    temp.write_child("content/versions/18/defs/luduvo.d.luau",
        "-- Luduvo level 58 script API definitions (fixture)\ndeclare serverOnly: number\n");
    temp.write_child("content/versions/18/defs/luduvo.client.d.luau",
        "-- Luduvo level 58 script API definitions (fixture)\ndeclare clientOnly: number\n");
    temp.write_child("luduvo.d.luau",
        "-- Luduvo level 58 script API definitions (fixture)\ndeclare serverOnly: string\n"
        "export type Entity = { Name: string }\ndeclare self: Entity\n");
    temp.write_child("custom.d.luau", "declare toolsOnly: boolean\n");
    temp.write_child("scripts/settings.luau", "return 1");
    temp.write_child("content/versions/18/stdlib/health.luau", "return { Max = 100 }");
    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.context.enabled = false;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.scriptApiLevel = 58;
    config.platform.luduvo.definitions.environments["tools"] = {std::vector<std::string>{".tool.luau"}, "custom.d.luau"};
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "Declarations", Uri::file(temp.path()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    const auto server = newDocument(workspace, "check.server.luau", "--!strict\nlocal value: string = serverOnly");
    const auto tools = newDocument(workspace, "check.tool.luau",
        "--!strict\nlocal value: boolean = toolsOnly\nlocal health: number = require('@luduvo/health').Max\n"
        "local settings: number = require('@scripts/settings')");
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(server)).errors.empty());
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(tools)).errors.empty());
    for (const char* path : {"scripts/Shared.luau", "scripts/autorun/Startup.server.luau"})
    {
        const auto script = newDocument(workspace, path, "--!strict\nlocal value: nil = self");
        CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(script)).errors.empty());
    }
    const auto attached = newDocument(workspace, "scripts/Attached.server.luau", "--!strict\nlocal entity: Entity = self");
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(attached)).errors.empty());

    const auto candidates = resolveLuduvoDefinitionCandidates(
        LuduvoDefinitionKind::Server, config.platform.luduvo, "", 54, temp.path());
    REQUIRE_FALSE(candidates.empty());
    CHECK_FALSE(candidates.front().source);
}

TEST_CASE("luduvo_platform_prefers_configured_definitions_over_installed_definitions")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_configured_definitions");
    temp.write_child("content/current", "42\n");
    temp.write_child("content/versions/42/defs/luduvo.d.luau", "declare installedServerOnly: string\n");
    const std::string configured = temp.write_child("configured-server.luau", "declare configuredServerOnly: string\n");

    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.serverOverride = configured;
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "$LUDUVO_CONFIGURED_TEST", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document =
        newDocument(workspace, "configured.server.luau", "--!strict\nlocal value: string = configuredServerOnly\nlocal absent = installedServerOnly");
    auto result = workspace.frontend.check(workspace.fileResolver.getModuleName(document));
    REQUIRE_EQ(result.errors.size(), 1);
    auto unknown = Luau::get<Luau::UnknownSymbol>(result.errors[0]);
    REQUIRE(unknown);
    CHECK_EQ(unknown->name, "installedServerOnly");
}

TEST_CASE("luduvo configures built-in declaration environments without pinning both to files")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_builtin_environments");
    temp.write_child("content/current", "fixture\n");
    temp.write_child("content/versions/fixture/defs-legacy/luduvo.client.d.luau",
        "-- Luduvo script API definitions (fixture)\ndeclare clientOnly: number\n");
    temp.write_child("server.d.luau", "declare serverOnly: string\n");
    const auto oldOverride = temp.write_child("old-server.d.luau", "declare serverOnly: boolean\n");

    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions = json::parse(R"({
        "scriptApiLevel": 54,
        "environments": {
            "server": { "file": "server.d.luau" },
            "client": { "suffixes": [".frontend.luau"] }
        }
    })").get<ClientLuduvoDefinitionsConfiguration>();
    config.platform.luduvo.definitions.serverOverride = oldOverride;
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "Built-in environments", Uri::file(temp.path()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    for (const auto* filename : {"check.server.lua", "check.server.luau", "check.client.luau"})
    {
        const auto document = newDocument(workspace, filename, "--!strict\nlocal value: string = serverOnly");
        const auto module = workspace.fileResolver.getModuleName(document);
        CHECK_EQ(workspace.platform->getEnvironmentForModule(module), "LuduvoServer");
        CHECK(workspace.frontend.check(module).errors.empty());
    }
    const auto document = newDocument(workspace, "check.frontend.luau", "--!strict\nlocal value: number = clientOnly");
    const auto module = workspace.fileResolver.getModuleName(document);
    CHECK_EQ(workspace.platform->getEnvironmentForModule(module), "LuduvoClient");
    CHECK(workspace.frontend.check(module).errors.empty());
}

TEST_CASE("luduvo loads plugin declarations on top of the selected server API")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_plugin_environment");
    temp.write_child("server.d.luau",
        "declare extern type Entity with end\n"
        "declare extern type vector with end\n"
        "declare self: Entity\n"
        "declare serverOnly: number\n");

    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.scriptApiLevel = 58;
    config.platform.luduvo.definitions.environments["server"].file = "server.d.luau";
    config.platform.luduvo.definitions.serverOverride = temp.write_child("old-server.d.luau", "declare serverOnly: boolean");
    client.globalConfig = config;

    WorkspaceFolder workspace(&client, "Plugin declarations", Uri::file(temp.path()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    for (const auto* filename : {"plugins/tool/init.lua", "tool.plugin.luau", "tool.plugins.luau"})
    {
        CAPTURE(filename);
        const auto document = newDocument(workspace, filename, "--!strict\n"
            "local function create(ctx: PluginContext): Entity?\n"
            "    local edit = ctx.Edit\n"
            "    if edit then return edit:Create(\"Part\", {}) end\n"
            "    return nil\n"
            "end\n"
            "local level: number = serverOnly\n"
            "local selected: Plugin = plugin\n"
            "local noSelf: nil = self\n");
        const auto module = workspace.fileResolver.getModuleName(document);
        CHECK_EQ(workspace.platform->getEnvironmentForModule(module), "LuduvoPlugin");
        const auto diagnostics = workspace.checkSimple(module, {}).errors;
        for (const auto& error : diagnostics)
            INFO(Luau::toString(error));
        CHECK(diagnostics.empty());
    }

    for (const auto* filename : {"scripts/regular.server.luau", "scripts/tool/init.lua"})
    {
        const auto document = newDocument(workspace, filename, "--!strict\nlocal selected = plugin");
        const auto module = workspace.fileResolver.getModuleName(document);
        CHECK_EQ(workspace.platform->getEnvironmentForModule(module), "LuduvoServer");
        CHECK_EQ(workspace.checkSimple(module, {}).errors.size(), 1);
    }
}

TEST_CASE("luduvo bundled documentation follows the workspace API level and feature flags")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_versioned_documentation");
    const auto legacy = temp.write_child("legacy/project.json", "{}");
    const auto modern = temp.write_child("modern/project.json", "{}");
    const auto definitions = temp.write_child("global.d.luau", "declare placeholder: boolean");
    TestClient client;

    const auto configure = [&](WorkspaceFolder& workspace, uint32_t level,
                               std::optional<std::pair<uint32_t, bool>> catalogOverride = std::nullopt, bool bundled = true)
    {
        auto config = defaultTestClientConfiguration();
        config.platform.type = LSPPlatformConfig::Luduvo;
        config.platform.luduvo.dataDirectory = temp.path();
        config.platform.luduvo.definitions.scriptApiLevel = level;
        config.platform.luduvo.definitions.serverOverride = definitions;
        config.platform.luduvo.definitions.clientOverride = definitions;
        config.platform.features.categories["documentation.luduvo"] = bundled;
        if (catalogOverride)
            config.platform.features.categories["documentation.luduvo." + std::to_string(catalogOverride->first)] = catalogOverride->second;
        client.globalConfig = config;
        workspace.setupWithConfiguration(config);
    };

    WorkspaceFolder oldWorkspace(&client, "Legacy docs", *Uri::file(legacy).parent(), std::nullopt);
    WorkspaceFolder newWorkspace(&client, "Modern docs", *Uri::file(modern).parent(), std::nullopt);
    configure(oldWorkspace, 54, std::nullopt);
    configure(newWorkspace, 61);

    const auto event = "@luduvo/server/global/game.EventTable";
    const auto net = "@luduvo/server/global/Net";
    CHECK(oldWorkspace.documentationForSymbol(event));
    CHECK_FALSE(oldWorkspace.documentationForSymbol(net));
    CHECK_FALSE(newWorkspace.documentationForSymbol(event));
    CHECK(newWorkspace.documentationForSymbol(net));

    WorkspaceFolder forcedWorkspace(&client, "Forced legacy docs", *Uri::file(modern).parent(), std::nullopt);
    configure(forcedWorkspace, 58, std::pair{54u, true});
    CHECK(forcedWorkspace.printDocumentationForSymbol(event));
    CHECK_FALSE(forcedWorkspace.printDocumentationForSymbol(net));
    CHECK(newWorkspace.documentationForSymbol(net));

    WorkspaceFolder disabledWorkspace(&client, "Disabled bundled docs", *Uri::file(legacy).parent(), std::nullopt);
    configure(disabledWorkspace, 54, std::pair{54u, true}, false);
    CHECK_FALSE(disabledWorkspace.documentationForSymbol(event));

    WorkspaceFolder excludedWorkspace(&client, "Excluded API 58 docs", *Uri::file(modern).parent(), std::nullopt);
    configure(excludedWorkspace, 58, std::pair{58u, false});
    CHECK_FALSE(excludedWorkspace.documentationForSymbol(event));
    CHECK_FALSE(excludedWorkspace.documentationForSymbol(net));

    Luau::DenseHashMap<std::string, Luau::DocumentationSymbol> overloads;
    overloads["() -> ()"] = event;
    client.documentation["@custom/overloaded"] = Luau::OverloadedFunctionDocumentation{std::move(overloads)};
    const auto overload = oldWorkspace.printDocumentationForSymbol("@custom/overloaded");
    REQUIRE(overload);
    CHECK_FALSE(overload->empty());

    client.documentation[event] = Luau::BasicDocumentation{"User documentation"};
    client.documentationMetadata[event].deprecated = true;
    const auto custom = oldWorkspace.documentationForSymbol(event);
    REQUIRE(custom);
    CHECK_EQ(custom->markdown, "User documentation");
    CHECK(custom->deprecated);
}

TEST_CASE("luduvo_global_definitions_policy_selects_definition_sources")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_global_policy");
    const std::string definitions = temp.write_child("custom.d.luau", "declare customDefinitionOnly: string\n");

    struct Case
    {
        LuduvoGlobalDefinitionsPolicy policy;
        bool hasLuduvo;
        bool hasDefinitionFiles;
    };
    const Case cases[] = {
        {LuduvoGlobalDefinitionsPolicy::LuduvoOnly, true, false},
        {LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly, false, true},
        {LuduvoGlobalDefinitionsPolicy::PreferLuduvo, true, false},
        {LuduvoGlobalDefinitionsPolicy::PreferDefinitionFiles, false, true},
        {LuduvoGlobalDefinitionsPolicy::Combine, true, true},
    };

    size_t index = 0;
    for (const auto& testCase : cases)
    {
        CAPTURE(index);
        TestClient client;
        auto config = defaultTestClientConfiguration();
        config.platform.type = LSPPlatformConfig::Luduvo;
        config.platform.luduvo.dataDirectory = temp.path();
        config.platform.luduvo.definitions.globalPolicy = testCase.policy;
        client.globalConfig = config;
        client.definitionsFiles["@custom"] = definitions;
        WorkspaceFolder workspace(
            &client, "$LUDUVO_POLICY_" + std::to_string(index++), Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
        workspace.setupWithConfiguration(config);
        workspace.isReady = true;

        auto luduvoDocument = newDocument(workspace, "policy.server.luau", "local physics = Physics");
        auto customDocument = newDocument(workspace, "policy-custom.server.luau", "local value: string = customDefinitionOnly");
        CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(luduvoDocument)).errors.empty() == testCase.hasLuduvo);
        CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(customDocument)).errors.empty() == testCase.hasDefinitionFiles);
    }
}

TEST_CASE("luduvo_definition_conflict_winner_controls_colliding_globals")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, true};
    TempDir temp("luduvo_conflict_winner");
    const std::string definitions = temp.write_child("custom.d.luau", "declare Physics: { FromDefinitionFiles: string }\n");

    for (auto winner : {LuduvoDefinitionConflictWinner::Luduvo, LuduvoDefinitionConflictWinner::DefinitionFiles})
    {
        CAPTURE(static_cast<int>(winner));
        TestClient client;
        auto config = defaultTestClientConfiguration();
        config.platform.type = LSPPlatformConfig::Luduvo;
        config.platform.luduvo.dataDirectory = temp.path();
        config.platform.luduvo.definitions.scriptApiLevel = 58;
        config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::Combine;
        config.platform.luduvo.definitions.conflictWinner = winner;
        client.globalConfig = config;
        client.definitionsFiles["@custom"] = definitions;
        WorkspaceFolder workspace(&client, "$LUDUVO_CONFLICT_" + std::to_string(static_cast<int>(winner)),
            Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
        workspace.setupWithConfiguration(config);
        workspace.isReady = true;

        const auto environmentScope = workspace.frontend.getEnvironmentScope("LuduvoServer");
        REQUIRE(environmentScope);
        const auto physics = environmentScope->linearSearchForBinding("Physics", false);
        REQUIRE(physics);
        const std::string physicsType = Luau::toString(physics->typeId);
        const bool luduvoWins = winner == LuduvoDefinitionConflictWinner::Luduvo;
        CHECK((physicsType.find("Raycast") != std::string::npos) == luduvoWins);
        CHECK((physicsType.find("FromDefinitionFiles") != std::string::npos) != luduvoWins);
    }
}

TEST_CASE("luduvo_official_definitions_report_an_unmet_solver_requirement")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, false};
    TempDir temp("luduvo_solver_requirement");
    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::LuduvoOnly;
    client.globalConfig = config;
    WorkspaceFolder workspace(&client, "$LUDUVO_SOLVER_REQUIREMENT", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto request = std::find_if(client.requestQueue.begin(), client.requestQueue.end(),
        [](const auto& item)
        {
            return item.first == "window/showMessageRequest" && item.second &&
                   (*item.second)["message"].template get<std::string>().find("SolverV2") != std::string::npos;
        });
    REQUIRE(request != client.requestQueue.end());
    CHECK((*request->second)["type"] == lsp::MessageType::Error);
    CHECK((*request->second)["actions"][0]["title"] == "Open Settings");
    CHECK((*request->second)["actions"][1]["title"] == "Use Definition Files Only");

    auto document = newDocument(workspace, "missing.server.luau", "local physics = game.Physics");
    CHECK_FALSE(workspace.frontend.check(workspace.fileResolver.getModuleName(document)).errors.empty());
    CHECK_FALSE(workspace.fileResolver.getEnvironmentForModule(workspace.fileResolver.getModuleName(document)).has_value());
}

TEST_CASE("definition_files_only_does_not_require_solver_v2")
{
    ScopedFastFlag solverFlag{FFlag::LuauSolverV2, false};
    TempDir temp("luduvo_old_solver_definitions");
    const std::string definitions = temp.write_child("custom.d.luau", "declare oldSolverDefinition: string\n");
    TestClient client;
    auto config = defaultTestClientConfiguration();
    config.platform.type = LSPPlatformConfig::Luduvo;
    config.platform.luduvo.dataDirectory = temp.path();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    client.globalConfig = config;
    client.definitionsFiles["@custom"] = definitions;
    WorkspaceFolder workspace(&client, "$LUDUVO_OLD_SOLVER", Uri::file(*Luau::FileUtils::getCurrentWorkingDirectory()), std::nullopt);
    workspace.setupWithConfiguration(config);
    workspace.isReady = true;

    auto document = newDocument(workspace, "custom.server.luau", "local value: string = oldSolverDefinition");
    CHECK(workspace.frontend.check(workspace.fileResolver.getModuleName(document)).errors.empty());
    CHECK(client.requestQueue.empty());
}

TEST_SUITE_END();
