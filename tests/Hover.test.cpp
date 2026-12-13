#include "doctest.h"
#include "Fixture.h"
#include "LSP/DocumentationParser.hpp"
#include "LuauFileUtils.hpp"
#include "Luau/Parser.h"
#include "Luau/TypeArena.h"
#include "Platform/luduvo/hover/LuduvoHoverAnalysis.hpp"
#include "Platform/luduvo/hover/LuduvoHoverRenderer.hpp"

static std::string hoverWithDocumentation(std::string documentation, std::string type)
{
    return documentation + kDocumentationBreaker + type;
}

TEST_CASE("luduvo_named_method_hover_formats_recursive_signatures")
{
    Luau::TypeArena arena;
    const auto frame = arena.addType(Luau::TableType{});
    auto* table = Luau::getMutable<Luau::TableType>(frame);
    table->name = "Frame";
    const auto parameters = arena.addTypePack({frame});
    const auto returns = arena.addTypePack({frame});
    const auto inverse = arena.addType(Luau::FunctionType{parameters, returns});
    Luau::getMutable<Luau::FunctionType>(inverse)->argNames.emplace_back(Luau::FunctionArgument{"self", {}});
    table->props["Inverse"] = Luau::Property::readonly(inverse);

    Luau::ToStringOptions options;
    options.exhaustive = true;
    options.functionTypeArguments = true;
    const auto renderedType = luduvo::hover::normalizeRichHoverType(inverse, options);
    const auto declaration = luduvo::hover::makeDeclaration(inverse, renderedType, renderedType, {HoverDeclarationKind::Member, "Inverse"}, options);
    CHECK_EQ(declaration, "function Inverse(self: Frame): Frame");

    table->name.reset();
    const auto receiver = arena.addType(Luau::MetatableType{frame, arena.addType(Luau::TableType{})});
    const auto receiverPack = arena.addTypePack({receiver});
    const auto recursiveMethod = arena.addType(Luau::FunctionType{receiverPack, receiverPack});
    table->props["Inverse"] = Luau::Property::readonly(recursiveMethod);
    const auto recursiveDeclaration =
        luduvo::hover::makeDeclaration(recursiveMethod, "", "", {HoverDeclarationKind::Member, "Inverse"}, options);
    CHECK(recursiveDeclaration.find("Inverse: ") == 0);
    CHECK(recursiveDeclaration.find(" where ") != std::string::npos);
    CHECK(recursiveDeclaration.find("*CYCLE") == std::string::npos);

    ClientLuduvoHoverConfiguration config;
    config.sections = {"type"};
    config.maxTypeDefinitionLength = 20;
    luduvo::hover::RichHoverRenderModel model;
    model.typeDefinition = recursiveDeclaration;
    CHECK_EQ(luduvo::hover::renderRichHover(config, model), codeBlock("luau", recursiveDeclaration));
}

static std::string extractLuauCodeBlock(const std::string& markdown)
{
    const std::string opening = "```luau\n";
    const size_t start = markdown.find(opening);
    REQUIRE(start != std::string::npos);
    const size_t contentStart = start + opening.size();
    const size_t end = markdown.find("\n```", contentStart);
    REQUIRE(end != std::string::npos);
    return markdown.substr(contentStart, end - contentStart);
}

static void requireValidLuauCodeBlock(const std::string& markdown)
{
    const std::string source = extractLuauCodeBlock(markdown);
    Luau::Allocator allocator;
    Luau::AstNameTable names(allocator);
    Luau::ParseOptions options;
    options.allowDeclarationSyntax = true;
    const Luau::ParseResult result = Luau::Parser::parse(source.data(), source.size(), names, allocator, options);
    CAPTURE(source);
    for (const auto& error : result.errors)
        CAPTURE(error.getMessage());
    CHECK(result.errors.empty());
}

TEST_SUITE_BEGIN("Hover");

TEST_CASE("luduvo_rich_hover_renderer_formats_analyzed_input_without_a_workspace")
{
    ClientLuduvoHoverConfiguration config;
    luduvo::hover::RichHoverRenderModel model;
    model.title = "game.World";
    model.hasDocumentationIdentity = true;
    model.tags = {"read-only"};
    model.documentation = "The entity world";
    model.typeDefinition = "declare game: { World: {} }";

    CHECK_EQ(luduvo::hover::renderRichHover(config, model), "### game.World\n\n"
                                                            "`read-only`\n\n___\n\n"
                                                            "The entity world\n\n___\n\n"
                                                            "```luau\n"
                                                            "declare game: { World: {} }\n"
                                                            "```");
}

TEST_CASE("luduvo_rich_hover_caps_recursive_global_declarations")
{
    ClientLuduvoHoverConfiguration config;
    config.sections = {"title", "summary", "type"};
    config.maxTypeDefinitionLength = 100;
    luduvo::hover::RichHoverRenderModel model;
    model.title = "World";
    model.documentation = "The root of the place.";
    model.hasDocumentationIdentity = true;
    model.typeDefinition = "declare World: t1 where t1 = { Children: {" + std::string(1000, 'x') + "}, Parent: t1 }";

    const auto rendered = luduvo::hover::renderRichHover(config, model);
    CHECK(rendered.find("The root of the place.") != std::string::npos);
    CHECK(extractLuauCodeBlock(rendered).size() < *config.maxTypeDefinitionLength);
    requireValidLuauCodeBlock(rendered);

    model.typeDefinition = "declare World: WorldType & {\n    Child: t1\n} where t1 = {" + std::string(1000, 'x') + "}";
    const auto preview = luduvo::hover::renderRichHover(config, model);
    CHECK_EQ(extractLuauCodeBlock(preview), "declare World: WorldType & {\n    -- ...\n}");
    requireValidLuauCodeBlock(preview);

    config.maxTypeDefinitionLength.reset();
    CHECK_EQ(extractLuauCodeBlock(luduvo::hover::renderRichHover(config, model)), model.typeDefinition);
}

TEST_CASE("luduvo_rich_hover_sections_are_optional_and_ordered")
{
    ClientLuduvoHoverConfiguration config;
    luduvo::hover::RichHoverRenderModel model;
    model.title = "NightSky";
    model.tags = {"deprecated"};
    model.deprecated = true;
    model.deprecation = "Use Panorama.";
    model.documentation = "The old sky.";
    model.documentedDefault = "`0`";
    model.notes = {"Writes have no effect."};
    model.example = "print(sky.NightSky)";
    config.sections = {"divider", "example", "title", "tags", "divider", "deprecation", "notes", "default", "divider", "default", "divider"};
    const std::string expected = codeBlock("luau", model.example) +
                                 "\n\n### NightSky\n\n`deprecated`\n\n___\n\n**Deprecated** Use Panorama."
                                 "\n\n**Notes**\n- Writes have no effect.\n\n> Default: `0`\n\n___\n\n> Default: `0`";
    CHECK_EQ(luduvo::hover::renderRichHover(config, model), expected);
    config.sections.clear();
    CHECK(luduvo::hover::renderRichHover(config, model).empty());
}

TEST_CASE("hovering World.Query on a component system call bounds overload rendering")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.scriptApiLevel = 58;
    config.platform.luduvo.hover.maxTypeDefinitionLength.reset();
    LuduvoFixture fixture("luduvo_query_system_hover", config);
    fixture.tempDir.write_child("Window.luau", R"(
        return { WindowComponent = World.DefineComponent("Window", { Open = false }) }
    )");
    const auto uri = fixture.newDocument("systems.server.luau", R"(--!strict
local module = require("./Window")
World.Query(module.WindowComponent).System()
local queryFactory = World.Query
)");
    lsp::HoverParams params;
    params.textDocument = {uri};

    params.position = {2, 8};
    const auto query = fixture.workspace.hover(params, nullptr);
    REQUIRE(query);
    const auto queryCode = extractLuauCodeBlock(query->contents.value);
    const auto signature = queryCode.find("function Query");
    REQUIRE(signature != std::string::npos);
    CHECK(queryCode.find("function Query", signature + 1) == std::string::npos);
    CHECK(query->contents.value.size() < 32768);

    params.position = {3, 29};
    const auto queryFactory = fixture.workspace.hover(params, nullptr);
    REQUIRE(queryFactory);
    CHECK(queryFactory->contents.value.find("QueryPair") != std::string::npos);
    CHECK(queryFactory->contents.value.size() < 32768);

    params.position = {2, 39};
    const auto system = fixture.workspace.hover(params, nullptr);
    REQUIRE(system);
    CHECK(system->contents.value.find("function System") != std::string::npos);
}

TEST_CASE("luduvo_hover_preserves_documentation_with_only_notes_and_a_default")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.sections = {"title", "notes", "default"};
    const std::string definitions = R"(
        declare extern type Example with
            Value: number
        end
        declare example: Example
    )";
    LuduvoFixture fixture("hover_metadata_only", config, definitions, definitions);
    parseDocumentationContents(R"({"@luduvo/server/globaltype/Example.Value":{"notes":["Changes once per tick."],"default":"0"}})",
        "test documentation", fixture.client.documentation, &fixture.client, true);
    const auto uri = fixture.newDocument("notes.server.luau", "local value = example.Value");
    lsp::HoverParams params;
    params.textDocument = {uri};
    params.position = {0, 23};
    const auto hover = fixture.workspace.hover(params, nullptr);
    REQUIRE(hover);
    CHECK(hover->contents.value.find("**Notes**\n- Changes once per tick.") != std::string::npos);
    CHECK(hover->contents.value.find("> Default: 0") != std::string::npos);
}

TEST_CASE("luduvo hover shows documentation provenance when UI reporting is enabled")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    const auto settings = nlohmann::json::parse(R"({"categories":{"documentation.sources":{"ui":true}}})");
    config.reporting = settings.get<logging::Configuration>();
    const std::string definitions = R"(
        declare extern type Example with
            Value: number
        end
        declare example: Example
    )";
    LuduvoFixture fixture("hover_documentation_sources", config, definitions, definitions);
    parseDocumentationContents(R"JSON({
        "@luduvo/server/globaltype/Example.Value": {
            "documentation": "An example value.",
            "code_sample": "print(example.Value)",
            "documentation_sources": {"documentation": "website", "code_sample": "mcp"}
        }
    })JSON", "test documentation", fixture.client.documentation, &fixture.client, true);
    const auto uri = fixture.newDocument("sources.server.luau", "local value = example.Value");
    lsp::HoverParams params;
    params.textDocument = {uri};
    params.position = {0, 23};
    auto hover = fixture.workspace.hover(params, nullptr);
    REQUIRE(hover);
    CHECK(hover->contents.value.find("**Documentation sources**") != std::string::npos);
    CHECK(hover->contents.value.find("Luduvo website") != std::string::npos);
    CHECK(hover->contents.value.find("Studio MCP docs archive") != std::string::npos);

    fixture.client.globalConfig.reporting.uiCategories.clear();
    hover = fixture.workspace.hover(params, nullptr);
    REQUIRE(hover);
    CHECK(hover->contents.value.find("**Documentation sources**") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_truncates_between_complete_overloads")
{
    ClientLuduvoHoverConfiguration config;
    config.maxTypeDefinitionLength = 80;
    luduvo::hover::RichHoverRenderModel model;
    model.title = "Parse";
    model.overloads = {
        {"function Parse(value: string): Result\nend"},
        {"function Parse(value: Buffer): Result\nend"},
        {"function Parse(value: Instance): Result\nend"},
    };

    const std::string rendered = luduvo::hover::renderRichHover(config, model);
    CHECK_EQ(rendered, "```luau\n"
                       "function Parse(value: string): Result\n"
                       "end\n\n"
                       "-- +2 overloads\n"
                       "```");
    requireValidLuauCodeBlock(rendered);
}

TEST_CASE_FIXTURE(Fixture, "show_string_length_on_hover")
{
    auto source = R"(
        local x = "this is a string"
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "string (16 bytes)"));
}

TEST_CASE_FIXTURE(Fixture, "workspace feature flags independently suppress hover and reported type errors")
{
    const auto uri = newDocument("features.luau", "--!strict\nlocal value: number = \"wrong\"\nprint(value)");
    lsp::HoverParams hover;
    hover.textDocument = {uri};
    hover.position = {2, 7};
    lsp::DocumentDiagnosticParams diagnostics;
    diagnostics.textDocument = {uri};
    REQUIRE(workspace.hover(hover, nullptr));
    REQUIRE_FALSE(workspace.documentDiagnostics(diagnostics, nullptr).items.empty());

    auto& flags = client->globalConfig.platform.features;
    flags.categories["hover"] = false;
    CHECK_FALSE(workspace.hover(hover, nullptr));
    CHECK_FALSE(workspace.documentDiagnostics(diagnostics, nullptr).items.empty());

    flags.categories["hover"] = true;
    flags.categories["hover.standard"] = false;
    CHECK_FALSE(workspace.hover(hover, nullptr));
    flags.categories["hover.standard"] = true;
    flags.categories["diagnostics.types"] = false;
    CHECK(workspace.hover(hover, nullptr));
    CHECK(workspace.documentDiagnostics(diagnostics, nullptr).items.empty());

    diagnostics.textDocument = {newDocument("syntax.luau", "local value =")};
    CHECK_FALSE(workspace.documentDiagnostics(diagnostics, nullptr).items.empty());
    flags.categories["diagnostics.syntax"] = false;
    flags.categories["diagnostics.lint"] = false;
    CHECK(workspace.documentDiagnostics(diagnostics, nullptr).items.empty());
}

TEST_CASE_FIXTURE(Fixture, "documentation_links_do_not_form_setext_headings")
{
    loadDefinition("@test", "declare documentedValue: string");
    client->documentation["@test/global/documentedValue"] =
        Luau::BasicDocumentation{"Value documentation", "https://example.com/documented-value", ""};

    auto uri = newDocument("foo.luau", "local value = documentedValue");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 15};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value,
        "Value documentation\n\n[Learn More](https://example.com/documented-value)\n\n___\n\n" + codeBlock("luau", "type documentedValue = string"));
}

TEST_CASE("luduvo_hover_preserves_named_extern_type_documentation_symbols")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Name: string
        end
        declare game: {
            read Selected: Instance,
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_hover_extern_documentation", config, definitions, definitions);
    fixture.client.documentation["@luduvo/server/globaltype/Instance"] = Luau::BasicDocumentation{"Instance documentation"};
    fixture.client.documentation["@luduvo/server/globaltype/Instance.Name"] = Luau::BasicDocumentation{"Name documentation"};

    auto uri = fixture.newDocument("extern.server.luau", "local selected: Instance = game.Selected\nprint(selected.Name)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};

    params.position = lsp::Position{0, 17};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("Instance documentation") != std::string::npos);

    params.position = lsp::Position{1, 16};
    result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("Name documentation") != std::string::npos);
}

TEST_CASE("luduvo_rich_hover_does_not_inherit_uncheckable_named_members")
{
    const std::string definitions = R"(
        declare game: {
            read World: {
                Camera: any,
            },
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_member", config, definitions, definitions);
    fixture.client.documentation["@luduvo/server/global/game.World"] =
        Luau::BasicDocumentation{"The entity world", "https://docs.luduvo.com/reference/World", ""};

    auto uri = fixture.newDocument("member.server.luau", "local world = game.World");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 20};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### [game.World ](https://docs.luduvo.com/reference/World)↗\n\n"
                                     "`read-only`\n\n___\n\n"
                                     "The entity world\n\n___\n\n" +
                                         codeBlock("luau", "World: {\n    Camera: any\n}"));
}

TEST_CASE("luduvo_rich_hover_preserves_direct_member_identity_for_uncheckable_locals")
{
    const std::string definitions = R"(
        declare game: {
            read World: {
                Camera: any,
            },
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_uncheckable_local", config, definitions, definitions);
    fixture.client.documentation["@luduvo/client/global/game.World.Camera"] =
        Luau::BasicDocumentation{"The active camera", "https://docs.luduvo.com/reference/Camera", ""};

    auto uri = fixture.newDocument("camera.client.luau", "local camera = game.World.Camera\nprint(camera)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### [Camera ](https://docs.luduvo.com/reference/Camera)↗\n\n"
                                     "`uncheckable`\n\n___\n\n"
                                     "The active camera\n\n___\n\n" +
                                         codeBlock("luau", "local camera: any"));
}

TEST_CASE("luduvo_rich_hover_uses_the_named_type_for_optional_locals")
{
    const std::string definitions = R"(
        declare extern type RaycastResult with
            Position: vector
        end
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_optional_local", config, definitions, definitions);
    fixture.client.documentation["@luduvo/client/globaltype/RaycastResult"] =
        Luau::BasicDocumentation{"The result of a raycast", "https://docs.luduvo.com/reference/RaycastResult", ""};

    auto uri = fixture.newDocument("optional.client.luau", "local hit: RaycastResult? = nil");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("### [RaycastResult ](https://docs.luduvo.com/reference/RaycastResult)↗") == 0);
    CHECK(result->contents.value.find("RaycastResult?\n\ndeclare extern type RaycastResult") != std::string::npos);
    CHECK(result->contents.value.find("Position: vector") != std::string::npos);
}

TEST_CASE("luduvo_rich_hover_renders_expanded_member_types_as_valid_declarations")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Name: string
        end
        declare game: {
            read Child: Instance?,
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_expanded_member_declaration", config, definitions, definitions);

    auto uri = fixture.newDocument("member.server.luau", "local child = game.Child");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 20};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("declare Child: Instance?\n\ndeclare extern type Instance") != std::string::npos);
    CHECK(result->contents.value.find("\n    Name: string\nend\n```") != std::string::npos);
}

TEST_CASE("luduvo_standard_hover_keeps_documentation_above_the_type_definition")
{
    const std::string definitions = "declare documentedValue: string";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.presentation = LuduvoHoverPresentation::Standard;
    LuduvoFixture fixture("luduvo_standard_hover", config, definitions, definitions);
    fixture.client.documentation["@luduvo/server/global/documentedValue"] =
        Luau::BasicDocumentation{"Value documentation", "https://docs.luduvo.com/reference/Value", ""};

    auto uri = fixture.newDocument("standard.server.luau", "local value = documentedValue");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 15};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "Value documentation\n\n[Learn More](https://docs.luduvo.com/reference/Value)\n\n___\n\n" +
                                         codeBlock("luau", "type documentedValue = string"));
}

TEST_CASE("luduvo_rich_hover_does_not_decorate_literals")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    LuduvoFixture fixture("luduvo_literal_hover", config);

    auto uri = fixture.newDocument("literal.server.luau", "local value = 42\nprint(value)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 15};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "number"));

    params.position = lsp::Position{1, 7};
    result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "local value: number"));
}

TEST_CASE("hover_documentation_belongs_to_declarations_not_shared_primitive_types")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Action: string
            Anchored: boolean
            Loose: any
        end
        declare instance: Instance
        declare documentedString: string
        export type FirstLabel = string
        export type SecondLabel = string
    )";
    for (auto presentation : {LuduvoHoverPresentation::Standard, LuduvoHoverPresentation::Rich})
    {
        auto config = Luau::LanguageServer::defaultTestClientConfiguration();
        config.platform.luduvo.hover.presentation = presentation;
        LuduvoFixture fixture("hover_documentation_ownership", config, definitions, definitions);
        for (const std::string side : {"server", "client"})
        {
            const std::string prefix = "@luduvo/" + side;
            fixture.client.documentation[prefix + "/globaltype/Instance.Action"] = Luau::BasicDocumentation{"Action documentation"};
            fixture.client.documentation[prefix + "/globaltype/Instance.Anchored"] = Luau::BasicDocumentation{"Anchored documentation"};
            fixture.client.documentation[prefix + "/globaltype/Instance.Loose"] = Luau::BasicDocumentation{"Loose documentation"};
            fixture.client.documentation[prefix + "/global/documentedString"] = Luau::BasicDocumentation{"Declared string documentation"};
            fixture.client.documentation[prefix + "/globaltype/FirstLabel"] = Luau::BasicDocumentation{"First label documentation"};
            fixture.client.documentation[prefix + "/globaltype/SecondLabel"] = Luau::BasicDocumentation{"Second label documentation"};
            size_t index = 0;
            const auto hover = [&](const std::string& markedSource)
            {
                auto [source, position] = sourceWithMarker(markedSource);
                const Uri uri = fixture.newDocument("ownership" + std::to_string(index++) + "." + side + ".luau", source);
                lsp::HoverParams params;
                params.textDocument = lsp::TextDocumentIdentifier{uri};
                params.position = position;
                const auto result = fixture.workspace.hover(params, nullptr);
                REQUIRE(result);
                return result->contents.value;
            };
            for (const std::string source : {"local value = \"he|llo\"", "local value = tr|ue", "local value = \"hello\"\nprint(val|ue)",
                     "local value = true\nprint(val|ue)", "assigned = \"hello\"\nprint(ass|igned)", "local value: str|ing = \"hello\""})
            {
                CAPTURE(source);
                CAPTURE(side);
                CAPTURE(presentation);
                const std::string result = hover(source);
                CHECK(result.find("documentation") == std::string::npos);
                CHECK(result.find("Instance.Action") == std::string::npos);
                CHECK(result.find("Instance.Anchored") == std::string::npos);
            }
            CHECK(hover("instance.Act|ion").find("Action documentation") != std::string::npos);
            CHECK(hover("instance.Anch|ored").find("Anchored documentation") != std::string::npos);
            CHECK(hover("documentedStr|ing").find("Declared string documentation") != std::string::npos);
            const std::string firstAlias = hover("local value: FirstLa|bel");
            CHECK(firstAlias.find("First label documentation") != std::string::npos);
            CHECK(firstAlias.find("Second label documentation") == std::string::npos);
            const std::string secondAlias = hover("local value: SecondLa|bel");
            CHECK(secondAlias.find("Second label documentation") != std::string::npos);
            CHECK(secondAlias.find("First label documentation") == std::string::npos);
            CHECK(hover("type FirstLabel = number\nlocal value: FirstLa|bel").find("First label documentation") == std::string::npos);
            CHECK(hover("local alias = instance.Loose\nprint(al|ias)").find("Loose documentation") != std::string::npos);
            CHECK(hover("local alias = instance.Loose\nalias = \"hello\"\nprint(al|ias)").find("Loose documentation") == std::string::npos);
            CHECK(hover("local alias = instance.Loose\nlocal function replace() alias = \"hello\" end\nprint(al|ias)").find("Loose documentation") ==
                  std::string::npos);
        }
    }
}

TEST_CASE("hover_documentation_preserves_callback_parameter_owners")
{
    const std::string definitions = "declare consume: (callback: (label: string) -> ()) -> ()";
    for (auto presentation : {LuduvoHoverPresentation::Standard, LuduvoHoverPresentation::Rich})
    {
        auto config = Luau::LanguageServer::defaultTestClientConfiguration();
        config.platform.luduvo.hover.presentation = presentation;
        LuduvoFixture fixture("hover_callback_owner", config, definitions, definitions);
        fixture.client.documentation["@luduvo/server/global/consume/param/0/param/0"] = Luau::BasicDocumentation{"The supplied label"};
        auto [source, position] = sourceWithMarker("consume(function(lab|el) end)");
        const Uri uri = fixture.newDocument("callback.server.luau", source);
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        const auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        CHECK(result->contents.value.find("The supplied label") != std::string::npos);
        CHECK(result->contents.value.find("/param/") == std::string::npos);
    }
}

TEST_CASE("documentation_type_identity_ignores_shared_leaf_metadata")
{
    Luau::TypeArena arena;
    const auto primitive = arena.addType(Luau::PrimitiveType{Luau::PrimitiveType::String});
    Luau::asMutable(primitive)->documentationSymbol = "@test/globaltype/Instance.Action";
    CHECK_FALSE(getTypeDocumentationSymbol(primitive));
    const auto optional = arena.addType(Luau::UnionType{{primitive, arena.addType(Luau::PrimitiveType{Luau::PrimitiveType::NilType})}});
    CHECK_FALSE(getTypeDocumentationSymbol(optional));
}

TEST_CASE("luduvo_rich_hover_expands_named_extern_types_in_the_type_block")
{
    const std::string definitions = R"(
        declare extern type HoverTestContentRequest with
            Pending: boolean
            Cancel: (self: HoverTestContentRequest) -> ()
        end

        declare contentRequest: HoverTestContentRequest
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_named_extern_type", config, definitions, definitions);

    auto uri = fixture.newDocument("content.server.luau", "local request: HoverTestContentRequest = contentRequest\nprint(request)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("Pending: boolean") != std::string::npos);
    CHECK(result->contents.value.find("Cancel: (self: HoverTestContentRequest) -> ()") != std::string::npos);
    CHECK(result->contents.value.find("### HoverTestContentRequest") == 0);
}

TEST_CASE("luduvo_rich_hover_uses_only_the_type_block_for_unadorned_local_values")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    LuduvoFixture fixture("luduvo_rich_hover_compact_local", config);

    auto uri = fixture.newDocument("compact.server.luau", "local value: { Name: string } = { Name = \"example\" }\nprint(value)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "local value: {\n    Name: string\n}"));
}

TEST_CASE("luduvo_rich_hover_does_not_mark_inferred_local_functions_as_having_uncheckable_arguments")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    LuduvoFixture fixture("luduvo_rich_hover_inferred_local_function", config);

    auto uri = fixture.newDocument("function.server.luau", R"(--!strict
local function test(a)
    return a
end

local newFunc = test
)");

    auto hover = [&](lsp::Position position)
    {
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    const std::string declarationHover = hover({1, 16});
    CHECK(declarationHover.find("uncheckable arguments") == std::string::npos);
    const std::string newFuncHover = hover({5, 8});
    CHECK(newFuncHover.find("uncheckable arguments") == std::string::npos);
    CHECK(newFuncHover.find("### newFunc") == std::string::npos);
    CHECK(newFuncHover.find("\n___\n") == std::string::npos);
    CHECK(newFuncHover.find("```luau\n") == 0);
    CHECK(hover({5, 17}).find("uncheckable arguments") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_uses_declaration_comments_when_website_docs_are_missing")
{
    const std::string definitions = R"(
        --- A value documented by the declaration file.
        declare fallbackValue: {}
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_fallback_docs", config, definitions, definitions);

    auto uri = fixture.newDocument("fallback.server.luau", "local value = fallbackValue");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 16};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### fallbackValue\n\n___\n\n"
                                     "A value documented by the declaration file.\n\n___\n\n" +
                                         codeBlock("luau", "declare fallbackValue: {  }"));
}

TEST_CASE("luduvo_rich_hover_truncates_titles")
{
    const std::string definitions = "declare extremelyLongGlobalName: number";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.maxTitleLength = 22;
    LuduvoFixture fixture("luduvo_rich_hover_title_limit", config, definitions, definitions);

    auto uri = fixture.newDocument("limit.server.luau", "local value = extremelyLongGlobalName");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 20};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### extremelyLongGlobal...\n\n___\n\n" + codeBlock("luau", "declare extremelyLongGlobalName: number"));
}

TEST_CASE("luduvo_rich_hover_truncates_type_definitions_independently")
{
    const std::string definitions = R"(
        declare shape: {
            Alpha: number,
            Beta: string,
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.maxTypeDefinitionLength = 12;
    LuduvoFixture fixture("luduvo_rich_hover_definition_limit", config, definitions, definitions);

    auto uri = fixture.newDocument("limit.server.luau", "local value = shape");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 15};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### shape\n\n___\n\n" + codeBlock("luau", "declare shape: {\n    -- ...\n}"));
}

TEST_CASE("luduvo_rich_hover_keeps_short_union_titles_and_aggregates_their_side")
{
    const std::string definitions = R"(
        declare extern type Camera with end
        declare extern type RaycastResult with end
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_union", config, definitions, definitions);

    auto uri = fixture.newDocument("union.client.luau", "local result: Camera | RaycastResult = nil :: any");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(
        result->contents.value, "### Camera | RaycastResult\n\n___\n\n" + codeBlock("luau", "local result: Camera | RaycastResult"));
}

TEST_CASE("luduvo_rich_hover_summarizes_long_union_titles")
{
    const std::string definitions = R"(
        declare extern type Camera with end
        declare extern type RaycastResult with end
        declare extern type ExtremelyVerbosePhysicsQueryResponse with end
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.maxTitleLength = 40;
    LuduvoFixture fixture("luduvo_rich_hover_long_union", config, definitions, definitions);

    auto uri = fixture.newDocument("union.client.luau", "local result: Camera | RaycastResult | ExtremelyVerbosePhysicsQueryResponse = nil :: any");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 7};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### Camera +2 union members\n\n___\n\n" +
                                         codeBlock("luau", "local result: Camera | ExtremelyVerbosePhysicsQueryResponse | RaycastResult"));
}

TEST_CASE("luduvo_rich_hover_tags_deprecated_members")
{
    const std::string definitions = R"(
        declare extern type Api with
            @deprecated
            function Secret(self): any
        end
        declare api: Api
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_rich_hover_deprecated", config, definitions, definitions);

    auto uri = fixture.newDocument("write.server.luau", "local secret = api.Secret");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 20};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("### Api.Secret\n\n`deprecated`") == 0);
}

TEST_CASE("luduvo_rich_hover_tags_write_only_members")
{
    const std::string definitions = "declare api: { write Secret: any }";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_write_only", config, definitions, definitions);

    auto uri = fixture.newDocument("write.server.luau", "api.Secret = 5");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 5};

    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, "### api.Secret\n\n"
                                     "`write-only` · `uncheckable`\n\n___\n\n" +
                                         codeBlock("luau", "Secret: any"));
}

TEST_CASE("luduvo_rich_hover_distinguishes_uncheckable_fields_from_unresolved_types")
{
    const std::string definitions = R"(
        declare directAny: any
        declare directUnknown: unknown
        declare dynamicBag: {[string]: any}
        declare safeBag: {[string]: unknown}
        declare nestedDynamicBag: { Known: {[string]: any} }

        declare extern type DynamicColumn with
            [number]: any
        end
        declare extern type DynamicTable with
            [string]: DynamicColumn
        end
        declare dynamicExtern: DynamicTable
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_rich_hover_checkability", config, definitions, definitions);

    size_t documentIndex = 0;
    auto hover = [&](const std::string& source, lsp::Position position)
    {
        auto uri = fixture.newDocument("checkability-" + std::to_string(documentIndex++) + ".server.luau", source);
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    CHECK(hover("local value = directAny", {0, 15}).find("`uncheckable`") != std::string::npos);

    const std::string unknownHover = hover("local value = directUnknown", {0, 15});
    CHECK(unknownHover.find("uncheckable") == std::string::npos);
    CHECK(unknownHover.find("unresolved") == std::string::npos);

    CHECK(hover("local value = dynamicBag", {0, 15}).find("`uncheckable fields`") != std::string::npos);
    CHECK(hover("local value = safeBag", {0, 15}).find("uncheckable") == std::string::npos);
    CHECK(hover("local value = nestedDynamicBag", {0, 15}).find("uncheckable") == std::string::npos);
    CHECK(hover("local value = dynamicExtern", {0, 15}).find("`uncheckable fields`") != std::string::npos);

    const std::string unresolvedHover = hover("local broken: MissingType = nil :: any\nprint(broken)", {1, 7});
    CHECK(unresolvedHover.find("`unresolved`") != std::string::npos);
}

TEST_CASE("luduvo_hover_keeps_variadic_bindings_on_selected_named_overloads")
{
    const std::string definitions = R"(
        declare extern type CameraLensComponent with
            fovY: number
        end
        declare extern type Instance with
            function AddComponent(self, name: "CameraLens"): CameraLensComponent
            function AddComponent(self, ...: string): Instance
        end
        declare instance: Instance
    )";
    LuduvoFixture fixture("luduvo_selected_variadic_binding", {}, definitions, definitions);
    const auto uri = fixture.newDocument("overload.server.luau", "local lens = instance:AddComponent(\"CameraLens\")");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = {0, 26};
    const auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("### ") == 0);
    CHECK(result->contents.value.find("resource-constrained") != std::string::npos);
    CHECK(result->contents.value.find("expects Luduvo component names") != std::string::npos);
    for (const auto& request : fixture.client.requestQueue)
        if (request.first == "window/showMessageRequest" && request.second)
            CHECK(request.second->at("message").get<std::string>().find("was not found") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_marks_runtime_constrained_resource_arguments")
{
    const std::string definitions = R"(
        declare extern type Pair with
        end
        declare extern type Instance with
            AddComponent: (self: Instance, ...string | Pair) -> ()
            function Rename(self, name: string): ()
        end
        declare instance: Instance
        declare game: {
            Prefabs: {
                Spawn: (prefab: string) -> Instance?,
                Echo: (text: string) -> string,
            },
        }
        declare MyLibrary: {
            Spawn: (asset: string) -> Instance?,
            QueryMany: (...string) -> (),
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    config.platform.luduvo.resources.bindings.push_back({"MyLibrary.Spawn", "asset", "prefab"});
    config.platform.luduvo.resources.bindings.push_back({"MyLibrary.QueryMany", "components", "component", true, true});
    config.platform.luduvo.resources.completion.enabled = false;
    LuduvoFixture fixture("luduvo_rich_hover_resource_arguments", config, definitions, definitions);

    size_t documentIndex = 0;
    auto hover = [&](const std::string& source, lsp::Position position)
    {
        auto uri = fixture.newDocument("resource-arguments-" + std::to_string(documentIndex++) + ".server.luau", source);
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    const std::string add = hover("local add = instance.AddComponent", {0, 23});
    CHECK(add.find("`resource-constrained`") != std::string::npos);
    CHECK(add.find("`name: string` expects Luduvo component names.") != std::string::npos);
    const std::string spawn = hover("local spawn = game.Prefabs.Spawn", {0, 28});
    CHECK(spawn.find("`resource-constrained`") != std::string::npos);
    CHECK(spawn.find("`prefab: string` expects a Luduvo prefab name.") != std::string::npos);
    const std::string custom = hover("local spawnCustom = MyLibrary.Spawn", {0, 31});
    CHECK(custom.find("`resource-constrained`") != std::string::npos);
    CHECK(custom.find("`asset: string` expects a Luduvo prefab name.") != std::string::npos);
    const std::string customVariadic = hover("local queryMany = MyLibrary.QueryMany", {0, 32});
    CHECK(customVariadic.find("`resource-constrained`") != std::string::npos);
    CHECK(customVariadic.find("`components: string` expects Luduvo component names.") != std::string::npos);
    CHECK(hover("local rename = instance.Rename", {0, 25}).find("resource-constrained") == std::string::npos);
    CHECK(hover("local echo = game.Prefabs.Echo", {0, 27}).find("resource-constrained") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_renders_overloaded_resource_members_without_expanding_the_owner")
{
    const std::string definitions = R"(
        declare extern type Pair with
        end
        declare extern type Query with
            count: number
            function Refresh(self): number
            function With(self, name: string | Pair): Query
        end
        type World = {
            Camera: number?,
            Pair: ((target: World) -> Pair) & ((self: World, target: World) -> Pair),
            Query: ((...string | Pair) -> Query) & ((self: World, ...string | Pair) -> Query),
        }
        declare game: { World: World }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.resources.completion.enabled = false;
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_rich_hover_overloaded_resource_member", config, definitions, definitions);
    const Uri document = fixture.newDocument("query.server.luau", "game.World.Query");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{document};
    params.position = {0, 13};
    const auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);

    const std::string& hover = result->contents.value;
    CHECK(hover.find("-- Dot call\nfunction World.Query(...: Pair | string): Query\nend\n\n"
                     "-- Method call\nfunction World:Query(...: Pair | string): Query\nend") != std::string::npos);
    CHECK(hover.find("Camera: number?") == std::string::npos);
    CHECK(hover.find(" where ") == std::string::npos);

    constexpr std::string_view resourceText = "`components: string` expects Luduvo component names.";
    const size_t firstResourceText = hover.find(resourceText);
    REQUIRE(firstResourceText != std::string::npos);
    CHECK(hover.find(resourceText, firstResourceText + resourceText.size()) == std::string::npos);
    requireValidLuauCodeBlock(hover);
}

TEST_CASE("luduvo_hover_uses_member_documentation_when_the_selected_overload_has_no_entry")
{
    const std::string definitions = R"(
        type World = {
            Pair: ((relation: "Tag", name: string) -> string) & ((self: World, relation: "Tag", name: string) -> string),
        }
        declare game: { World: World }
    )";
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_hover_nested_overload_docs", config, definitions, definitions);
    constexpr auto summary = "Builds a relationship pair.";
    constexpr auto link = "https://docs.luduvo.com/reference/World/#Pair";
    fixture.client.documentation["@luduvo/server/globaltype/World.Pair"] = Luau::BasicDocumentation{summary, link};

    const auto document = fixture.newDocument("pair.server.luau",
        "local member = game.World.Pair\nlocal dot = game.World.Pair('Tag', 'Example')\nlocal method = game.World:Pair('Tag', 'Example')");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{document};
    for (const auto position : {lsp::Position{0, 27}, lsp::Position{1, 24}, lsp::Position{2, 27}})
    {
        params.position = position;
        const auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        CHECK(result->contents.value.find(summary) != std::string::npos);
        CHECK(result->contents.value.find(link) != std::string::npos);
    }
}

TEST_CASE("luduvo_rich_hover_keeps_resource_constraints_with_their_overloads")
{
    const std::string definitions = R"(
        declare extern type Instance with
        end
        declare Library: {
            Load: ((name: string) -> Instance) & ((id: number) -> Instance),
        }
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.bindings.push_back({"Library.Load", "resource", "name", {}, "prefab"});
    config.platform.luduvo.resources.completion.enabled = false;
    LuduvoFixture fixture("luduvo_rich_hover_overload_resources", config, definitions, definitions);
    const Uri document = fixture.newDocument("load.server.luau", "Library.Load");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{document};
    params.position = {0, 9};
    const auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);

    const std::string& hover = result->contents.value;
    CHECK(hover.find("`name: string` expects a Luduvo prefab name.") == std::string::npos);
    const std::string code = extractLuauCodeBlock(hover);
    CHECK(code.find("-- name: string expects a Luduvo prefab name.\nfunction Load(name: string): Instance\nend") != std::string::npos);
    CHECK(code.find("function Load(id: number): Instance\nend") != std::string::npos);
    CHECK_EQ(code.find("name: string expects"), code.rfind("name: string expects"));
    requireValidLuauCodeBlock(hover);
}

TEST_CASE("luduvo_rich_hover_preserves_local_overload_aliases")
{
    const std::string definitions = R"(
        type World = {
            Query: ((value: string) -> number) & ((self: World, value: number) -> number),
        }
        declare game: { World: World }
    )";
    LuduvoFixture fixture("luduvo_rich_hover_local_overload_alias", {}, definitions, definitions);
    const Uri document = fixture.newDocument("alias.server.luau", "local query = game.World.Query\nquery");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{document};
    params.position = {1, 2};
    const auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    const std::string code = extractLuauCodeBlock(result->contents.value);
    CHECK(code.find("function query(value: string): number") != std::string::npos);
    CHECK(code.find("function query(self: World, value: number): number") != std::string::npos);
    CHECK(code.find("World.query") == std::string::npos);
    CHECK(code.find("World:query") == std::string::npos);
    requireValidLuauCodeBlock(result->contents.value);
}

TEST_CASE("luduvo_rich_hover_preserves_quoted_punctuation_in_overloads")
{
    const std::string definitions = R"LU(
        declare overloaded: ((mode: "close)") -> number) & ((mode: "comma,") -> string)
    )LU";
    LuduvoFixture fixture("luduvo_rich_hover_quoted_overload", {}, definitions, definitions);
    const Uri document = fixture.newDocument("quoted.server.luau", "overloaded");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{document};
    params.position = {0, 4};
    const auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    const std::string code = extractLuauCodeBlock(result->contents.value);
    CHECK(code.find("mode: \"close)\"") != std::string::npos);
    CHECK(code.find("mode: \"comma,\"") != std::string::npos);
    requireValidLuauCodeBlock(result->contents.value);
}

TEST_CASE("luduvo_rich_hover_marks_functions_with_uncheckable_arguments")
{
    const std::string definitions = R"(
        declare directAnyArgument: (value: any) -> ()
        declare variadicAnyArguments: (...any) -> ()
        declare dynamicTableArgument: (value: {[string]: any}) -> ()
        declare safeUnknownArgument: (value: unknown) -> ()
        declare anyReturnOnly: () -> any
        declare nestedAnyArgument: (value: { Known: any }) -> ()
        declare callbackArgument: (callback: (value: any) -> ()) -> ()
        declare overloadedArgument: ((value: string) -> ()) & ((value: any) -> ())

        declare extern type DynamicSelf with
            [string]: any
            function Safe(self, value: string): ()
        end
        declare dynamicSelf: DynamicSelf
        declare acceptsDynamicExtern: (value: DynamicSelf) -> ()
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_function_arguments", config, definitions, definitions);

    size_t documentIndex = 0;
    auto hover = [&](const std::string& symbol)
    {
        auto uri = fixture.newDocument("function-arguments-" + std::to_string(documentIndex++) + ".server.luau", "local value = " + symbol);
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = lsp::Position{0, 15};
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    CHECK(hover("directAnyArgument").find("`uncheckable arguments`") != std::string::npos);
    CHECK(hover("variadicAnyArguments").find("`uncheckable arguments`") != std::string::npos);
    CHECK(hover("dynamicTableArgument").find("`uncheckable arguments`") != std::string::npos);
    CHECK(hover("safeUnknownArgument").find("uncheckable arguments") == std::string::npos);
    CHECK(hover("anyReturnOnly").find("uncheckable arguments") == std::string::npos);
    CHECK(hover("nestedAnyArgument").find("uncheckable arguments") == std::string::npos);
    CHECK(hover("callbackArgument").find("`uncheckable arguments`") != std::string::npos);
    CHECK(hover("overloadedArgument").find("`uncheckable arguments`") != std::string::npos);
    CHECK(hover("acceptsDynamicExtern").find("uncheckable arguments") == std::string::npos);

    auto methodUri = fixture.newDocument("function-arguments-method.server.luau", "local safe = dynamicSelf.Safe");
    lsp::HoverParams methodParams;
    methodParams.textDocument = lsp::TextDocumentIdentifier{methodUri};
    methodParams.position = lsp::Position{0, 25};
    auto methodResult = fixture.workspace.hover(methodParams, nullptr);
    REQUIRE(methodResult);
    CHECK(methodResult->contents.value.find("uncheckable arguments") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_does_not_leak_member_metadata_into_inferred_values")
{
    const std::string definitions = R"(
        declare extern type Signal with
            Connect: (self: Signal, callback: (...any) -> ()) -> ()
        end
        declare extern type Instance with
            Anchored: boolean
            Mystery: unknown
            FindFirstChild: (self: Instance, name: string) -> Instance?
            -- read-only
            FocusLost: Signal
        end
        declare root: Instance
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.exposePrivateTypes = true;
    LuduvoFixture fixture("luduvo_rich_hover_metadata_leak", config, definitions, definitions);
    fixture.client.documentation["@luduvo/client/globaltype/Instance.FocusLost"] = Luau::BasicDocumentation{"Fires when focus is lost."};
    fixture.client.documentationMetadata["@luduvo/client/globaltype/Instance.FocusLost"].readOnly = true;

    auto uri = fixture.newDocument("chat.client.luau", R"(--!strict
local function push(message)
    local child = root:FindFirstChild("child")
    local generic = if message then "message" else message
    local focused = true
    local connect = root.FocusLost.Connect
    return child, generic, focused, connect
end
)");

    auto hover = [&](lsp::Position position)
    {
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    const std::string message = hover({1, 20});
    CHECK(message.find("Server Version") == std::string::npos);
    CHECK(message.find("read-only") == std::string::npos);
    CHECK(message.find("### ") == std::string::npos);

    const std::string child = hover({2, 10});
    CHECK(child.find("declare extern type Instance") != std::string::npos);

    const std::string generic = hover({3, 10});
    CHECK(generic.find("### ") == std::string::npos);

    const std::string focused = hover({4, 10});
    CHECK(focused.find("Anchored") == std::string::npos);
    CHECK_EQ(focused, codeBlock("luau", "local focused: boolean"));

    const std::string connect = hover({5, 36});
    CHECK(connect.find("`uncheckable arguments`") != std::string::npos);

    const std::string focusLost = hover({5, 30});
    CHECK(focusLost.find("`read-only`") != std::string::npos);
    CHECK(focusLost.find("Fires when focus is lost.") != std::string::npos);
    CHECK(focusLost.find("Read only at runtime.") == std::string::npos);
}

TEST_CASE_FIXTURE(Fixture, "hover_does_not_describe_operator_tokens")
{
    auto uri = newDocument("operators.luau", "local sum = 1 + 2\nlocal remainder = 5 % 2\nsum = remainder");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};

    params.position = lsp::Position{0, 14};
    CHECK_FALSE(workspace.hover(params, nullptr));
    params.position = lsp::Position{1, 20};
    CHECK_FALSE(workspace.hover(params, nullptr));
    params.position = lsp::Position{2, 4};
    CHECK_FALSE(workspace.hover(params, nullptr));
}

TEST_CASE("luduvo_rich_hover_omits_redundant_headings_and_internal_checked_attributes")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    LuduvoFixture fixture("luduvo_redundant_headings", config);
    auto uri = fixture.newDocument("headings.client.luau", R"(--!strict
local function filter(message)
    return string.sub(message, 1, 1)
end
local pending = {}
table.insert(pending, "message")
local impossible = nil
if impossible ~= nil then
    impossible:Missing()
end
)");

    auto hover = [&](lsp::Position position)
    {
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    const std::string sub = hover({2, 18});
    CHECK(sub.find("### ") == std::string::npos);
    CHECK(sub.find("@checked") == std::string::npos);
    CHECK_MESSAGE(sub.find("(self: string, _: number, _: number?): string") != std::string::npos, sub);

    const std::string insert = hover({5, 8});
    CHECK(insert.find("### ") == std::string::npos);

    const std::string missing = hover({8, 17});
    CHECK(missing.find("### ") == std::string::npos);
    CHECK(missing.find("```luau\n") == 0);
}

TEST_CASE("luduvo_hover_only_describes_real_source_tokens")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    LuduvoFixture fixture("luduvo_hover_tokens", config);
    auto uri = fixture.newDocument("keywords.client.luau", "local function run()\n    if true then\n        return\n    end\nend");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 5};
    CHECK_FALSE(fixture.workspace.hover(params, nullptr));
    params.position = lsp::Position{2, 9};
    CHECK_FALSE(fixture.workspace.hover(params, nullptr));
    params.position = lsp::Position{4, 1};
    CHECK_FALSE(fixture.workspace.hover(params, nullptr));
}

TEST_CASE("luduvo_rich_hover_emits_valid_indented_luau_for_optional_extern_types")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Nested: {
                Alpha: number,
                Beta: string,
            }
        end
        declare selected: Instance?
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_optional_syntax", config, definitions, definitions);
    auto uri = fixture.newDocument("optional.client.luau", "local value = selected");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 7};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    requireValidLuauCodeBlock(result->contents.value);
    CHECK(result->contents.value.find("local value: Instance?") != std::string::npos);
    CHECK(result->contents.value.find("\n    Nested: {\n        Alpha: number") != std::string::npos);
    CHECK(result->contents.value.find("```luau\nInstance?\n") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_renders_named_declarations_without_annotation_metadata_leaks")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Anchored: boolean
        end
        declare root: Instance
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_named_declarations", config, definitions, definitions);
    auto uri = fixture.newDocument("declarations.client.luau", R"(--!strict
local thing: boolean = true
local function SanitizeInput(input: string): string
    return input
end
local anchored = root.Anchored
)");

    auto hover = [&](lsp::Position position)
    {
        lsp::HoverParams params;
        params.textDocument = lsp::TextDocumentIdentifier{uri};
        params.position = position;
        auto result = fixture.workspace.hover(params, nullptr);
        REQUIRE(result);
        return result->contents.value;
    };

    const std::string annotation = hover({1, 14});
    CHECK_EQ(annotation, codeBlock("luau", "local thing: boolean"));
    CHECK(annotation.find("Anchored") == std::string::npos);

    const std::string function = hover({2, 16});
    CHECK(function.find("function SanitizeInput(input: string): string") != std::string::npos);

    const std::string member = hover({5, 28});
    CHECK(member.find("Anchored: boolean") != std::string::npos);
    CHECK(member.find("root.Anchored") == std::string::npos);
}

TEST_CASE("luduvo_rich_hover_preserves_balanced_declarations_when_truncated")
{
    const std::string definitions = R"(
        declare extern type LongInstance with
            First: {
                Alpha: number,
                Beta: string,
            }
            Second: boolean
            Third: string
        end
        declare selected: LongInstance
    )";

    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.hover.maxTypeDefinitionLength = 90;
    LuduvoFixture fixture("luduvo_rich_hover_balanced_truncation", config, definitions, definitions);
    auto uri = fixture.newDocument("truncation.server.luau", "local selectedValue = selected");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 8};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    requireValidLuauCodeBlock(result->contents.value);
    CHECK(result->contents.value.find("declare extern type LongInstance") != std::string::npos);
    CHECK(result->contents.value.find("\n    -- ...\nend\n```") != std::string::npos);
}

TEST_CASE("luduvo_rich_hover_collapses_duplicate_inferred_union_members")
{
    const std::string definitions = "declare game: { Version: string }";
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_duplicate_union", config, definitions, definitions);
    auto uri = fixture.newDocument("sanitize.client.luau", R"(--!strict
local function SanitizeInput(input)
    local _, _, capture = string.find(input, "^%s*(.-)%s*$")
    return capture or ""
end
)");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("string | string") == std::string::npos);
    CHECK(result->contents.value.find("function SanitizeInput") != std::string::npos);
}

TEST_CASE("luduvo_rich_hover_does_not_inherit_global_member_documentation_for_callback_parameters")
{
    const std::string definitions = R"(
        declare extern type Data with
            function fetch(self, key: number | string, callback: (any, number, string?) -> ()): ()
        end
        declare extern type Instance with
            Action: string
        end
        declare data: Data
    )";
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_callback_documentation", config, definitions, definitions);
    fixture.client.documentation["@luduvo/server/globaltype/Instance.Action"] = Luau::BasicDocumentation{"Action documentation"};
    auto uri = fixture.newDocument("callback.server.luau", "data:fetch(\"yolo\", function(value, version, err)\n    print(err)\nend)");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 44};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "local err: string?"));
}

TEST_CASE("luduvo_rich_hover_does_not_inherit_global_member_identity_for_assigned_globals")
{
    const std::string definitions = R"(
        declare extern type Instance with
            Action: string
        end
        declare game: any
    )";
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    LuduvoFixture fixture("luduvo_rich_hover_assigned_global_identity", config, definitions, definitions);
    fixture.client.documentation["@luduvo/server/globaltype/Instance.Action"] = Luau::BasicDocumentation{"Action documentation"};
    auto uri = fixture.newDocument("assigned-global.server.luau", "local finishMe = game\nhi = \"hello\"");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 0};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "declare hi: string"));
}

TEST_CASE("luduvo_rich_hover_structurally_truncates_normal_table_declarations")
{
    auto config = Luau::LanguageServer::defaultTestClientConfiguration();
    config.platform.luduvo.definitions.globalPolicy = LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly;
    config.platform.luduvo.hover.maxTypeDefinitionLength = 200;
    LuduvoFixture fixture("luduvo_normal_table_truncation", config);
    auto uri = fixture.newDocument("math.client.luau", "local library = math");
    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{0, 17};
    auto result = fixture.workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("*TRUNCATED*") == std::string::npos);
    CHECK(result->contents.value.find("declare math: {\n    -- ...\n}\n```") != std::string::npos);
}




TEST_CASE_FIXTURE(Fixture, "hover_shows_const_for_a_const_local")
{
    auto source = R"(
        const x = 5
        local y = x
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};

    // The declaration
    params.position = lsp::Position{1, 14};
    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "const x: number"));

    // A use of the binding
    params.position = lsp::Position{2, 18};
    result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "const x: number"));
}

TEST_CASE_FIXTURE(Fixture, "hover_shows_local_for_a_non_const_local")
{
    auto source = R"(
        local x = 5
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 14};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "local x: number"));
}

TEST_CASE_FIXTURE(Fixture, "show_string_utf8_characters_on_hover")
{
    auto source = R"(
        local x = "this is an emoji: 😁"
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "string (22 bytes, 19 characters)"));
}

TEST_CASE_FIXTURE(Fixture, "basic_type_alias_declaration")
{
    auto source = R"(
        type Identity = string
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity = string"));
}

TEST_CASE_FIXTURE(Fixture, "type_alias_declaration_with_single_generic")
{
    auto source = R"(
        type Identity<T> = T
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T> = T"));
}

TEST_CASE_FIXTURE(Fixture, "type_alias_declaration_with_generic_default_value")
{
    auto source = R"(
        type Identity<T = string> = T
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T = string> = T"));
}

TEST_CASE_FIXTURE(Fixture, "type_alias_declaration_with_multiple_generics")
{
    auto source = R"(
        type Identity<T, U = string> = T
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T, U = string> = T"));
}

TEST_CASE_FIXTURE(Fixture, "type_alias_declaration_generic_type_pack")
{
    auto source = R"(
        type Identity<T...> = (any) -> T...
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T...> = (any) -> (T...)"));
}

TEST_CASE_FIXTURE(Fixture, "type_alias_declaration_generic_type_pack_with_default")
{
    auto source = R"(
        type Identity<T... = ...string> = (any) -> T...
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T... = ...string> = (any) -> (T...)"));
}

TEST_CASE_FIXTURE(Fixture, "complex_type_alias_declaration_with_generics")
{
    auto source = R"(
        type Identity<T, U = number, V... = ...string> = (T, U) -> V...
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type Identity<T, U = number, V... = ...string> = (T, U) -> (V...)"));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_type_table")
{
    auto source = R"(
        --- This is documentation for Foo
        type Foo = {
        }
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{2, 14};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is documentation for Foo\n", codeBlock("luau", "type Foo = {  }")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_type_table_when_hovering_over_variable_with_type")
{
    auto source = R"(
        --- This is documentation for Foo
        type Foo = {
        }
        local x: Foo = nil
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{4, 14};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is documentation for Foo\n", codeBlock("luau", "local x: {  }")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_member_of_a_type_table")
{
    auto source = R"(
        --- This is documentation for Foo
        type Foo = {
            --- This is a member bar
            bar: string,
        }
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{4, 13};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a member bar\n", codeBlock("luau", "string")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_member_of_a_type_table_when_hovering_over_property")
{
    auto source = R"(
        --- This is documentation for Foo
        type Foo = {
            --- This is a member bar
            bar: string,
        }
        local x: Foo
        local y = x.bar
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{7, 21};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a member bar\n", codeBlock("luau", "string")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_member_of_an_intersected_type_table_when_hovering_over_property")
{
    auto source = R"(
        type A = {
            --- Example sick number
            Hello: number
        }

        type B = {
            --- Example sick string
            Heya: string
        } & A

        local item: B = nil
        print(item.Heya)
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{12, 21};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("Example sick string\n", codeBlock("luau", "string")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_function")
{
    auto source = R"(
        --- This is documentation for Foo
        function foo()
        end
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{2, 18};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is documentation for Foo\n", codeBlock("luau", "function foo(): ()")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_function_call")
{
    auto source = R"(
        --- This is documentation for Foo
        function foo()
        end
        foo()
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{4, 9};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is documentation for Foo\n", codeBlock("luau", "function foo(): ()")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_type_alias_declarations")
{
    auto source = R"(
        --- The metre (or meter in [US spelling]; symbol: m) is the [base unit] of [length]
        --- in the [International System of Units] (SI)
        export type Meters = number
    )";

    auto uri = newDocument("meters.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{3, 21};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("The metre (or meter in [US spelling]; symbol: m) is the [base unit] of [length]\n"
                                                            "in the [International System of Units] (SI)\n",
                                         codeBlock("luau", "type Meters = number")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_type_alias_declarations_of_intersected_tables")
{
    auto source = R"(
        type Foo = {
            foo: "Foo",
        }

        type Bar = {
            bar: "Bar",
        }

        --- The terms foobar (/ˈfuːbɑːr/), foo, bar, baz, qux, quux, and others are used as
        --- metasyntactic variables and placeholder names in computer programming or computer-related documentation
        export type Foobar = Foo & Bar
    )";

    auto uri = newDocument("meters.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{11, 21};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value,
        hoverWithDocumentation("The terms foobar (/ˈfuːbɑːr/), foo, bar, baz, qux, quux, and others are used as\n"
                               "metasyntactic variables and placeholder names in computer programming or computer-related documentation\n",
            codeBlock("luau", "type Foobar = {\n    bar: \"Bar\"\n} & {\n    foo: \"Foo\"\n}")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_type_references")
{
    auto source = R"(
        type Foo = {
            foo: "Foo",
        }

        type Bar = {
            bar: "Bar",
        }

        --- This is the intersection of two types
        export type Foobar = Foo & Bar

        function consumer(value: Foobar)
        end
    )";

    auto uri = newDocument("meters.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{12, 36};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is the intersection of two types\n",
                                         codeBlock("luau", "type Foobar = {\n    bar: \"Bar\"\n} & {\n    foo: \"Foo\"\n}")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_external_type_references")
{
    auto source = newDocument("types.luau", R"(
        --- This is a type
        export type Value = string
    )");

    auto uri = newDocument("source.luau", R"(
        local Types = require("types.luau")

        local x: Types.Value
    )");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{3, 25};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a type\n", codeBlock("luau", "type Types.Value = string")));
}

TEST_CASE_FIXTURE(Fixture, "show_type_of_global_variable")
{
    auto source = R"(
        print(DocumentedGlobalVariable)
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 23};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "type DocumentedGlobalVariable = number"));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_global_type_table_from_definitions_file")
{
    auto source = R"(
        local x: DocumentedTable = nil
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 24};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a documented table\n", codeBlock("luau", "type DocumentedTable = {\n"
                                                                                                              "    member1: string\n"
                                                                                                              "}")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_global_type_table_from_definitions_file_when_hovering_over_variable_with_type")
{
    auto source = R"(
        local x: DocumentedTable = nil
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 14};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a documented table\n", codeBlock("luau", "local x: {\n"
                                                                                                              "    member1: string\n"
                                                                                                              "}")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_global_type_table_from_definitions_file_when_hovering_over_property")
{
    auto source = R"(
        local x: DocumentedTable = nil
        local y = x.member1
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{2, 23};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is documented member1 of the table\n", codeBlock("luau", "string")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_a_global_function_call_from_definitions_file")
{
    auto source = R"(
        DocumentedGlobalFunction()
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 20};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value,
        hoverWithDocumentation("This is a documented global function\n", codeBlock("luau", "function DocumentedGlobalFunction(): number")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_hovering_over_class_type_from_definitions_file")
{
    auto source = R"(
        local x: DocumentedClass
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 23};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(
        result->contents.value, hoverWithDocumentation("This is a documented class\n", codeBlock("luau", "type DocumentedClass = DocumentedClass")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_hovering_over_variable_with_class_type")
{
    auto source = R"(
        local x: DocumentedClass
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{1, 14};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a documented class\n", codeBlock("luau", "local x: DocumentedClass")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_hovering_over_class_type_property")
{
    auto source = R"(
        local x: DocumentedClass
        local y = x.member1
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{2, 23};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a documented member1 of the class\n", codeBlock("luau", "string")));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_hovering_over_class_type_method_call")
{
    auto source = R"(
        local x: DocumentedClass
        local y = x:function1()
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{2, 23};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value,
        hoverWithDocumentation("This is a documented function1 of the class\n", codeBlock("luau", "function DocumentedClass:function1(): number")));
}

// TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_hovering_over_global_variable_from_definitions_file")
//{
//     auto source = R"(
//          print(DocumentedGlobalVariable)
//      )";
//
//     auto uri = newDocument("foo.luau", source);
//
//     lsp::HoverParams params;
//     params.textDocument = lsp::TextDocumentIdentifier{uri};
//     params.position = lsp::Position{1, 23};
//
//     auto result = workspace.hover(params, nullptr);
//     REQUIRE(result);
//     CHECK_EQ(result->contents.value,
//         hoverWithDocumentation("This is a documented global variable\n", codeBlock("luau", "type DocumentedGlobalVariable = number")));
// }

TEST_CASE_FIXTURE(Fixture, "includes_documentation_when_all_parts_of_union_point_to_same_location")
{
    auto uri = newDocument("foo.luau", R"(
        type BaseNode<HOS> = {
	        --[[
		        Indicates if the node has only a single supporter, this is purely internal
		        and only used by `object_tree.closest_empty_node`,
		        as an optimization for trees that have a taper type of "Flat" or "Slope".
	        ]]
	        has_one_supporter: HOS,
        }

        export type Node = BaseNode<true> | BaseNode<false>

        local x: Node = {} :: any

        x.has_one_supporter
    )");

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{14, 17}; // 'x.has_one_supporter'

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("Indicates if the node has only a single supporter, this is purely internal\n"
                                                            "and only used by `object_tree.closest_empty_node`,\n"
                                                            "as an optimization for trees that have a taper type of \"Flat\" or \"Slope\".\n",
                                         codeBlock("luau", FFlag::LuauSolverV2 ? "boolean" : "false | true")));
}

TEST_CASE_FIXTURE(Fixture, "handles_type_references_without_types_graph")
{
    auto source = newDocument("types.luau", R"(
        --- This is a type
        export type Value = string
    )");

    auto uri = newDocument("source.luau", R"(
        local Types = require("types.luau")

        local x: Types.Value
    )");

    // This test explicitly expects type graphs to not be retained (i.e., the required module scope was cleared)
    // We should still be able to find the type references.
    workspace.checkSimple(workspace.fileResolver.getModuleName(uri), /* cancellationToken= */ nullptr);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{3, 25};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, hoverWithDocumentation("This is a type\n", codeBlock("luau", "type Types.Value = string")));
}

TEST_CASE_FIXTURE(Fixture, "hover_respects_cancellation")
{
    auto cancellationToken = std::make_shared<Luau::FrontendCancellationToken>();
    cancellationToken->cancel();

    auto document = newDocument("a.luau", "local x = 1");
    CHECK_THROWS_AS(workspace.hover(lsp::HoverParams{{{document}}}, cancellationToken), RequestCancelledException);
}

TEST_CASE_FIXTURE(Fixture, "hovering_over_comment_inside_local_function_body_does_not_show_function_type")
{
    auto [source, marker] = sourceWithMarker(R"(
        local function add1(n: number): number
            -- hovering | over me should not show function type
            return n + 1
        end
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    CHECK_FALSE(result.has_value());
}

TEST_CASE_FIXTURE(Fixture, "hovering_over_comment_inside_global_function_body_does_not_show_function_type")
{
    auto [source, marker] = sourceWithMarker(R"(
        function add1(n: number): number
            -- hovering | over me should not show function type
            return n + 1
        end
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    CHECK_FALSE(result.has_value());
}

TEST_CASE_FIXTURE(Fixture, "hovering_over_comment_inside_anonymous_function_body_does_not_show_function_type")
{
    auto [source, marker] = sourceWithMarker(R"(
        local add1 = function(n: number): number
            -- hovering | over me should not show function type
            return n + 1
        end
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    CHECK_FALSE(result.has_value());
}

TEST_CASE_FIXTURE(Fixture, "method_call_hover_uses_resolved_generic_instantiation")
{
    if (workspace.frontend.getLuauSolverMode() != Luau::SolverMode::New)
        return;

    auto [source, marker] = sourceWithMarker(R"(
        local Class = {}
        Class.__index = Class

        type ClassData<T> = {
            value: T,
        }

        export type Class<T> = setmetatable<ClassData<T>, typeof(Class)>

        function Class.Get<T>(self: ClassData<T>): T
            return self.value
        end

        local object: Class<string> = nil :: any
        local value = object:G|et()
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "function ClassData:Get(self: ClassData<string>): string"));
}

TEST_CASE_FIXTURE(Fixture, "function_call_hover_uses_resolved_generic_instantiation")
{
    auto [source, marker] = sourceWithMarker(R"(
        local function identity<T>(value: T): T
            return value
        end

        local value = ident|ity("hello")
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "function identity(value: string): string"));
}

TEST_CASE_FIXTURE(Fixture, "function_call_hover_uses_resolved_overload")
{
    auto [source, marker] = sourceWithMarker(R"(
        local f: ((number) -> number) & ((string) -> string) = nil :: any
        local value = |f("hello")
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "function f(string): string"));
}

TEST_CASE_FIXTURE(Fixture, "hover_property_used_as_computed_table_key_shows_property_type")
{
    auto [source, marker] = sourceWithMarker(R"(
        local a = { b = "key" }
        local t = { [a.|b] = 5 }
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK_EQ(result->contents.value, codeBlock("luau", "string"));
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_base_table_member_of_setmetatable_type")
{
    auto source = R"(
        local meta = {
            __index = {
                --- Documentation for prop_b.
                prop_b = "hello",
            }
        }

        local obj = setmetatable({
            --- Documentation for prop_a.
            prop_a = "world",
        }, meta)

        local y = obj.prop_a
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{13, 22};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("Documentation for prop_a.") != std::string::npos);
}

TEST_CASE_FIXTURE(Fixture, "includes_documentation_for_index_member_of_setmetatable_type")
{
    auto source = R"(
        local meta = {
            __index = {
                --- Documentation for prop_b.
                prop_b = "hello",
            }
        }

        local obj = setmetatable({
            --- Documentation for prop_a.
            prop_a = "world",
        }, meta)

        local y = obj.prop_b
    )";

    auto uri = newDocument("foo.luau", source);

    lsp::HoverParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = lsp::Position{13, 22};

    auto result = workspace.hover(params, nullptr);
    REQUIRE(result);
    CHECK(result->contents.value.find("Documentation for prop_b.") != std::string::npos);
}

TEST_SUITE_END();
