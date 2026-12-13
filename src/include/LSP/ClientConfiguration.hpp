#pragma once
#include "LSP/Logs.hpp"
#include "LSP/HierarchicalSettings.hpp"
#include <optional>
#include <utility>
#include <vector>
#include "Protocol/Base.hpp"
#include "nlohmann/json.hpp"

struct ClientDiagnosticsConfiguration
{
    /// Whether to also compute diagnostics for dependents when a file changes
    bool includeDependents = true;
    /// Whether to compute diagnostics for a whole workspace
    bool workspace = false;
    /// Whether to use expressive DM types in the diagnostics typechecker
    bool strictDatamodelTypes = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientDiagnosticsConfiguration, includeDependents, workspace, strictDatamodelTypes)

struct ClientRobloxSourcemapConfiguration
{
    /// Whether Rojo sourcemap-related features are enabled
    bool enabled = true;
    /// Whether we should autogenerate the Rojo sourcemap by calling `rojo sourcemap`
    bool autogenerate = true;
    /// The project file to generate a sourcemap for
    std::string rojoProjectFile = "default.project.json";
    /// Whether non script instances should be included in the generated sourcemap
    bool includeNonScripts = true;
    // The sourcemap file name
    std::string sourcemapFile = "sourcemap.json";
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    ClientRobloxSourcemapConfiguration, enabled, autogenerate, rojoProjectFile, includeNonScripts, sourcemapFile);

struct ClientTypesConfiguration
{
    /// Whether Roblox-related definitions should be supported
    /// DEPRECATED: USE `platform.type` INSTEAD
    bool roblox = true;
    /// Any definition files to load globally
    std::unordered_map<std::string, std::string> definitionFiles{};
    /// A list of globals to remove from the global scope. Accepts full libraries or particular functions (e.g., `table` or `table.clone`)
    std::vector<std::string> disabledGlobals{};
};

// TODO: ser/de defined manually to retain backwards compatibility of 'definitionsFiles' being an array
inline void to_json(nlohmann::json& nlohmann_json_j, const ClientTypesConfiguration& nlohmann_json_t)
{
    NLOHMANN_JSON_EXPAND(NLOHMANN_JSON_PASTE(NLOHMANN_JSON_TO, roblox, definitionFiles, disabledGlobals))
}
inline void from_json(const nlohmann::json& json, ClientTypesConfiguration& object)
{
    if (json.contains("roblox"))
        json["roblox"].get_to(object.roblox);
    if (json.contains("disabledGlobals"))
        json["disabledGlobals"].get_to(object.disabledGlobals);
    if (json.contains("definitionFiles"))
    {
        if (json["definitionFiles"].is_object())
            json["definitionFiles"].get_to(object.definitionFiles);
        else
        {
            // Backwards compatibility, randomise the packageName of the definitionFiles
            size_t backwardsCompatibilityNameSuffix = 1;
            for (const auto& definition : json["definitionFiles"].get<std::vector<std::string>>())
            {
                std::string packageName = "@roblox" + std::to_string(backwardsCompatibilityNameSuffix);
                object.definitionFiles.emplace(packageName, definition);
                backwardsCompatibilityNameSuffix += 1;
            }
        }
    }
}

enum struct InlayHintsParameterNamesConfig
{
    None,
    Literals,
    All
};
NLOHMANN_JSON_SERIALIZE_ENUM(InlayHintsParameterNamesConfig, {
                                                                 {InlayHintsParameterNamesConfig::None, "none"},
                                                                 {InlayHintsParameterNamesConfig::Literals, "literals"},
                                                                 {InlayHintsParameterNamesConfig::All, "all"},
                                                             })

struct ClientInlayHintsConfiguration
{
    InlayHintsParameterNamesConfig parameterNames = InlayHintsParameterNamesConfig::None;
    bool variableTypes = false;
    bool parameterTypes = false;
    bool functionReturnTypes = false;
    bool hideHintsForErrorTypes = false;
    bool hideHintsForMatchingParameterNames = true;
    size_t typeHintMaxLength = 50;
    /// Whether type inlay hints should be made insertable
    bool makeInsertable = true;

    inline bool operator==(const ClientInlayHintsConfiguration& rhs) const
    {
        return this->parameterNames == rhs.parameterNames && this->variableTypes == rhs.variableTypes && this->parameterTypes == rhs.parameterTypes &&
               this->functionReturnTypes == rhs.functionReturnTypes && this->hideHintsForErrorTypes == rhs.hideHintsForErrorTypes &&
               this->hideHintsForMatchingParameterNames == rhs.hideHintsForMatchingParameterNames && this->typeHintMaxLength == rhs.typeHintMaxLength;
    }

    inline bool operator!=(const ClientInlayHintsConfiguration& rhs) const
    {
        return !(*this == rhs);
    }
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientInlayHintsConfiguration, parameterNames, variableTypes, parameterTypes, functionReturnTypes,
    hideHintsForErrorTypes, hideHintsForMatchingParameterNames, typeHintMaxLength, makeInsertable);

struct ClientHoverConfiguration
{
    bool enabled = true;
    bool showTableKinds = false;
    bool multilineFunctionDefinitions = false;
    bool strictDatamodelTypes = true;
    bool includeStringLength = true;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    ClientHoverConfiguration, enabled, showTableKinds, multilineFunctionDefinitions, strictDatamodelTypes, includeStringLength);

enum struct ImportRequireStyle
{
    Auto,
    AlwaysRelative,
    AlwaysAbsolute,
    NearestAbsolute,
};
NLOHMANN_JSON_SERIALIZE_ENUM(ImportRequireStyle, {
                                                     {ImportRequireStyle::Auto, "auto"},
                                                     {ImportRequireStyle::AlwaysRelative, "alwaysRelative"},
                                                     {ImportRequireStyle::AlwaysAbsolute, "alwaysAbsolute"},
                                                     {ImportRequireStyle::NearestAbsolute, "nearestAbsolute"},
                                                 })

struct ClientCompletionImportsStringRequiresConfiguration
{
    // Whether to use string requires when auto-importing requires (roblox platform only)
    bool enabled = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientCompletionImportsStringRequiresConfiguration, enabled);

struct ClientCompletionImportsConfiguration
{
    /// Whether we should suggest automatic imports in completions
    bool enabled = true;
    /// Whether services should be suggested in auto-import
    bool suggestServices = true;
    /// When non-empty, only show the services listed when auto-importing
    std::vector<std::string> includedServices{};
    /// Do not show any of the listed services when auto-importing
    std::vector<std::string> excludedServices{};
    /// Whether requires should be suggested in auto-import
    bool suggestRequires = true;
    /// The style of the auto-imported require
    ImportRequireStyle requireStyle = ImportRequireStyle::Auto;
    ClientCompletionImportsStringRequiresConfiguration stringRequires;
    /// Whether services and requires should be separated by an empty line
    bool separateGroupsWithLine = false;
    /// Files that match these globs will not be shown during auto-import
    std::vector<std::string> ignoreGlobs{"**/_Index/**"};
    /// Whether to use `const` instead of `local` for auto-imported declarations
    bool useConst = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientCompletionImportsConfiguration, enabled, suggestServices, includedServices, excludedServices,
    suggestRequires, requireStyle, stringRequires, separateGroupsWithLine, ignoreGlobs, useConst);

struct ClientCompletionAnonymousAutofillConfiguration
{
    /// Whether to show the "function (anonymous autofilled)" generated function completion entry
    bool enabled = true;
    /// Whether to include type annotations in the generated function snippet
    bool addTypeAnnotations = true;
    /// Whether to add snippet tabstops on each parameter name for quick editing
    bool addTabstopForParameters = true;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientCompletionAnonymousAutofillConfiguration, enabled, addTypeAnnotations, addTabstopForParameters);

struct ClientCompletionConfiguration
{
    bool enabled = true;
    /// Whether to automatically autocomplete end
    bool autocompleteEnd = false;
    /// Whether we should suggest automatic imports in completions
    /// DEPRECATED: USE `completion.imports.enabled` INSTEAD
    bool suggestImports = false;
    /// Automatic imports configuration
    ClientCompletionImportsConfiguration imports{};
    /// Automatically add parentheses to a function call
    bool addParentheses = true;
    /// If parentheses are added, include a $0 tabstop after the parentheses
    bool addTabstopAfterParentheses = true;
    /// If parentheses are added, fill call arguments with parameter names
    bool fillCallArguments = true;
    /// Whether to show non-function properties when performing a method call with a colon
    bool showPropertiesOnMethodCall = false;
    /// Whether to show keywords (`if` / `then` / `and` / etc.) during autocomplete
    bool showKeywords = true;
    /// Whether to show the "function (anonymous autofilled)" generated function entry
    /// DEPRECATED: USE `completion.anonymousAutofilledFunction.enabled` INSTEAD
    bool showAnonymousAutofilledFunction = true;
    /// Configuration for the anonymous autofilled function completion entry
    ClientCompletionAnonymousAutofillConfiguration anonymousAutofilledFunction{};
    /// Whether to show deprecated items in autocomplete suggestions
    bool showDeprecatedItems = true;
    /// Enables the fragment autocomplete system for performance improvements
    bool enableFragmentAutocomplete = true;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientCompletionConfiguration, enabled, autocompleteEnd, suggestImports, imports, addParentheses,
    addTabstopAfterParentheses, fillCallArguments, showPropertiesOnMethodCall, showKeywords, showAnonymousAutofilledFunction,
    anonymousAutofilledFunction, showDeprecatedItems, enableFragmentAutocomplete);

struct ClientSignatureHelpConfiguration
{
    bool enabled = true;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientSignatureHelpConfiguration, enabled);

struct ClientRequireConfiguration
{
    // DEPRECATED: USE NEW REQUIRE-BY-STRING SEMANTICS INSTEAD.
    bool useOriginalRequireByStringSemantics = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientRequireConfiguration, useOriginalRequireByStringSemantics);

struct ClientIndexConfiguration
{
    /// Whether the whole workspace should be indexed. If disabled, only limited support is
    // available for features such as "Find All References" and "Rename"
    bool enabled = true;
    /// The maximum amount of files that can be indexed
    size_t maxFiles = 10000;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientIndexConfiguration, enabled, maxFiles);

struct ClientFFlagsConfiguration
{
    // NOTE: THE ENABLEBYDEFAULT AND SYNC FLAGS ARE INVERTED IN THE VSCODE DEFAULTS
    // WE USE THIS SO THAT THE DEFAULTS ARE REASONABLE FOR THE CLI

    /// Enable all (boolean) Luau FFlags by default. These flags can later be overriden by `#luau-lsp.fflags.override#` and `#luau-lsp.fflags.sync#`
    bool enableByDefault = true;
    /// Enables the flags required for Luau's new type solver. These flags can be overriden by `#luau-lsp.fflags.override#`
    bool enableNewSolver = false;
    // Sync currently enabled FFlags with Roblox's published FFlags.\nThis currently only syncs FFlags which begin with 'Luau'
    bool sync = false;
    // Override FFlags passed to Luau
    std::unordered_map<std::string, std::string> override;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientFFlagsConfiguration, enableByDefault, enableNewSolver, sync, override);

struct ClientBytecodeConfiguration
{
    int debugLevel = 1;
    int typeInfoLevel = 1;
    std::string vectorLib = "Vector3";
    std::string vectorCtor = "new";
    std::string vectorType = "Vector3";
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientBytecodeConfiguration, debugLevel, typeInfoLevel, vectorLib, vectorCtor, vectorType)

struct ClientFormatConfiguration
{
    /// Whether to convert single/double quotes to backticks when typing `{` inside strings
    bool convertQuotes = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientFormatConfiguration, convertQuotes);

struct ClientPluginFileSystemConfiguration
{
    /// Whether filesystem access is enabled for plugins
    bool enabled = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientPluginFileSystemConfiguration, enabled)

struct ClientPluginConfiguration
{
    /// Whether plugins are enabled
    bool enabled = false;
    /// Paths to plugin Luau scripts
    std::vector<std::string> paths{};
    /// Timeout for plugin execution in milliseconds
    size_t timeoutMs = 5000;
    /// Configuration for plugin filesystem access
    ClientPluginFileSystemConfiguration fileSystem{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientPluginConfiguration, enabled, paths, timeoutMs, fileSystem)

enum struct LSPPlatformConfig
{
    Standard,
    Luduvo,
    Roblox
};
NLOHMANN_JSON_SERIALIZE_ENUM(LSPPlatformConfig, {
                                                    {LSPPlatformConfig::Standard, "standard"},
                                                    {LSPPlatformConfig::Luduvo, "luduvo"},
                                                    {LSPPlatformConfig::Roblox, "roblox"},
                                                })

enum struct LuduvoScriptSide
{
    Server,
    Client,
};
NLOHMANN_JSON_SERIALIZE_ENUM(LuduvoScriptSide, {
                                                   {LuduvoScriptSide::Server, "server"},
                                                   {LuduvoScriptSide::Client, "client"},
                                               })

enum struct LuduvoGlobalDefinitionsPolicy
{
    LuduvoOnly,
    DefinitionFilesOnly,
    PreferLuduvo,
    PreferDefinitionFiles,
    Combine,
};
NLOHMANN_JSON_SERIALIZE_ENUM(LuduvoGlobalDefinitionsPolicy, {
                                                                {LuduvoGlobalDefinitionsPolicy::LuduvoOnly, "luduvoOnly"},
                                                                {LuduvoGlobalDefinitionsPolicy::DefinitionFilesOnly, "definitionFilesOnly"},
                                                                {LuduvoGlobalDefinitionsPolicy::PreferLuduvo, "preferLuduvo"},
                                                                {LuduvoGlobalDefinitionsPolicy::PreferDefinitionFiles, "preferDefinitionFiles"},
                                                                {LuduvoGlobalDefinitionsPolicy::Combine, "combine"},
                                                            })

enum struct LuduvoDefinitionConflictWinner
{
    Luduvo,
    DefinitionFiles,
};
NLOHMANN_JSON_SERIALIZE_ENUM(LuduvoDefinitionConflictWinner, {
                                                                 {LuduvoDefinitionConflictWinner::Luduvo, "luduvo"},
                                                                 {LuduvoDefinitionConflictWinner::DefinitionFiles, "definitionFiles"},
                                                             })

struct ClientLuduvoDefinitionEnvironment
{
    std::optional<std::vector<std::string>> suffixes;
    std::string file;
    LuduvoScriptSide base = LuduvoScriptSide::Server;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoDefinitionEnvironment, suffixes, file, base)

struct ClientLuduvoDefinitionsConfiguration
{
    /// Zero selects the saved script API level when it is known.
    uint32_t scriptApiLevel = 0;
    std::map<std::string, ClientLuduvoDefinitionEnvironment> environments{
        {"server", {std::vector<std::string>{".server.lua", ".server.luau"}, {}, LuduvoScriptSide::Server}},
        {"client", {std::vector<std::string>{".client.lua", ".client.luau"}, {}, LuduvoScriptSide::Client}},
        {"plugin", {std::vector<std::string>{".plugin.lua", ".plugin.luau", ".plugins.lua", ".plugins.luau"}, {}, LuduvoScriptSide::Server}},
    };
    /// Compatibility alias for environments.server.file.
    std::string serverOverride{};
    /// Compatibility alias for environments.client.file.
    std::string clientOverride{};
    /// Environment used when no suffix or Studio plugin entrypoint matches.
    std::optional<std::string> defaultEnvironment;
    /// Compatibility alias used when defaultEnvironment is unset.
    LuduvoScriptSide defaultScriptSide = LuduvoScriptSide::Server;
    /// Controls whether Luduvo definitions and types.definitionFiles load together, exclusively, or as fallbacks.
    LuduvoGlobalDefinitionsPolicy globalPolicy = LuduvoGlobalDefinitionsPolicy::Combine;
    /// Selects which source wins collisions when globalPolicy is combine.
    LuduvoDefinitionConflictWinner conflictWinner = LuduvoDefinitionConflictWinner::Luduvo;
    /// Exposes plain top-level `type` aliases from Luduvo definition files as global types.
    bool exposePrivateTypes = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    ClientLuduvoDefinitionsConfiguration, scriptApiLevel, environments, serverOverride, clientOverride, defaultEnvironment, defaultScriptSide, globalPolicy, conflictWinner,
    exposePrivateTypes)

enum struct LuduvoHoverPresentation
{
    Standard,
    Rich,
};
NLOHMANN_JSON_SERIALIZE_ENUM(LuduvoHoverPresentation, {
                                                          {LuduvoHoverPresentation::Rich, "rich"},
                                                          {LuduvoHoverPresentation::Standard, "standard"},
                                                      })

struct ClientLuduvoHoverConfiguration
{
    /// Selects between upstream-compatible hovers and Luduvo's richer API hovers.
    LuduvoHoverPresentation presentation = LuduvoHoverPresentation::Rich;
    /// Maximum visible heading length. A null value disables title truncation.
    std::optional<size_t> maxTitleLength = 96;
    /// Maximum type-definition length. A null value disables definition truncation.
    std::optional<size_t> maxTypeDefinitionLength = 2000;
    std::vector<std::string> sections = {"title", "tags", "divider", "default", "deprecation", "summary", "notes", "resources", "divider", "type"};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoHoverConfiguration, presentation, maxTitleLength, maxTypeDefinitionLength, sections)

using ClientLuduvoNotificationConfiguration = settings::CategoryConfiguration<bool>;
using ClientLuduvoDiagnosticsConfiguration = settings::CategoryConfiguration<std::string>;

struct ClientLuduvoResourceBindingConfiguration
{
    /// Canonical function symbol, such as game.World.Query or MyLibrary.Spawn.
    std::string symbol{};
    /// Name of the string parameter constrained to a resource kind.
    std::string parameter{};
    /// Singular resource kind identifier, such as component or prefab.
    std::string kind{};
    /// Whether the binding targets the function's variadic argument tail.
    bool variadic = false;
    /// Whether hover and signature documentation should describe multiple resource names.
    bool pluralResourceNoun = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoResourceBindingConfiguration, symbol, parameter, kind, variadic, pluralResourceNoun)

struct ClientLuduvoBindingConfiguration
{
    struct Target
    {
        /// One named callable parameter targeted by the binding.
        std::string parameter{};
        /// Multiple named callable parameters targeted as one semantic value.
        std::vector<std::string> parameters{};
        /// Whether parameter identifies the callable's variadic tail.
        bool variadic = false;
        std::string kind = "callParameter";
        /// One-based type argument index; converted to zero-based inside the binding registry.
        size_t index = 1;
    };

    /// Canonical API symbol, such as Color3.fromHex or MyLibrary.Spawn.
    std::string symbol{};
    /// Binding behavior. This release supports resource and color.
    std::string kind{};
    /// Parameter targeted by a single-argument resource or color binding.
    std::string parameter{};
    /// Ordered parameters targeted by a multi-argument color binding.
    std::vector<std::string> parameters{};
    /// Resource group used by resource bindings.
    std::string group{};
    /// Color representation: rgb, rgb255, hsv, or hex.
    std::string encoding{};
    /// Whether a resource binding targets the function's variadic argument tail.
    bool variadic = false;
    /// Whether resource documentation should describe multiple resource names.
    bool pluralResourceNoun = false;
    /// Structured target selection. Legacy flat parameter fields may be used instead, but not together with target.
    std::optional<Target> target{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoBindingConfiguration::Target, kind, index, parameter, parameters, variadic)

inline void to_json(nlohmann::json& json, const ClientLuduvoBindingConfiguration& binding)
{
    json = nlohmann::json{
        {"symbol", binding.symbol},
        {"kind", binding.kind},
        {"parameter", binding.parameter},
        {"parameters", binding.parameters},
        {"group", binding.group},
        {"encoding", binding.encoding},
        {"variadic", binding.variadic},
        {"pluralResourceNoun", binding.pluralResourceNoun},
    };
    if (binding.target)
        json["target"] = *binding.target;
}

inline void from_json(const nlohmann::json& json, ClientLuduvoBindingConfiguration& binding)
{
    binding.symbol = json.value("symbol", std::string{});
    binding.kind = json.value("kind", std::string{});
    binding.parameter = json.value("parameter", std::string{});
    binding.parameters = json.value("parameters", std::vector<std::string>{});
    binding.group = json.value("group", std::string{});
    binding.encoding = json.value("encoding", std::string{});
    binding.variadic = json.value("variadic", false);
    binding.pluralResourceNoun = json.value("pluralResourceNoun", false);
    binding.target.reset();
    if (auto target = json.find("target"); target != json.end() && !target->is_null())
        binding.target = target->get<ClientLuduvoBindingConfiguration::Target>();
}

struct ClientLuduvoResourceCompletionConfiguration
{
    /// Whether resource-name completions are offered.
    bool enabled = true;
    /// Resource kinds whose names should not be completed.
    std::vector<std::string> disabledKinds{};
    /// Canonical API symbols whose resource arguments should not be completed.
    std::vector<std::string> disabledApis{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoResourceCompletionConfiguration, enabled, disabledKinds, disabledApis)

struct ClientLuduvoResourcesConfiguration
{
    struct Group
    {
        /// Luau type accepted by this group. Only string is currently supported.
        std::string dataType = "string";
        /// Whether the active Luduvo built-in source for this group is included.
        bool includeBuiltins = false;
        /// Names of configured sources included in this group.
        std::vector<std::string> sources{};
    };

    struct Source
    {
        struct Value
        {
            /// Resource name offered by completion.
            std::string name{};
            /// Optional Markdown documentation shown with the completion item.
            std::optional<std::string> documentation{};
            std::vector<std::string> notes{};
            std::string example{};
            bool deprecated = false;
            std::string deprecation{};
            Value() = default;
            Value(const char* name)
                : name(name)
            {
            }
            Value(std::string name)
                : name(std::move(name))
            {
            }
            Value(std::string name, std::optional<std::string> documentation)
                : name(std::move(name))
                , documentation(std::move(documentation))
            {
            }
        };

        /// Static values or names obtained from the selected project schema index.
        std::string provider = "static";
        std::string kind;
        /// Values supplied by the static provider. Strings are shorthand for entries without documentation.
        std::vector<Value> values{};
    };

    /// Resource groups keyed by kind. Missing built-in groups implicitly contain their active built-ins.
    std::unordered_map<std::string, Group> groups{};
    /// Reusable value sources referenced by groups.
    std::unordered_map<std::string, Source> sources{};
    /// Legacy function-parameter resource bindings. Prefer platform.luduvo.bindings.
    std::vector<ClientLuduvoResourceBindingConfiguration> bindings{};
    ClientLuduvoResourceCompletionConfiguration completion{};
};

inline void to_json(nlohmann::json& json, const ClientLuduvoResourcesConfiguration::Source::Value& value)
{
    if (!value.documentation && value.notes.empty() && value.example.empty() && !value.deprecated && value.deprecation.empty())
        json = value.name;
    else
    {
        json = nlohmann::json{{"name", value.name}};
        if (value.documentation)
            json["documentation"] = *value.documentation;
        if (!value.notes.empty())
            json["notes"] = value.notes;
        if (!value.example.empty())
            json["example"] = value.example;
        if (value.deprecated)
            json["deprecated"] = true;
        if (!value.deprecation.empty())
            json["deprecation"] = value.deprecation;
    }
}

inline void from_json(const nlohmann::json& json, ClientLuduvoResourcesConfiguration::Source::Value& value)
{
    value = {};
    if (json.is_string())
    {
        value.name = json.get<std::string>();
        return;
    }

    json.at("name").get_to(value.name);
    if (json.contains("documentation"))
        value.documentation = json.at("documentation").get<std::string>();
    value.notes = json.value("notes", std::vector<std::string>{});
    value.example = json.value("example", std::string{});
    value.deprecated = json.value("deprecated", false);
    value.deprecation = json.value("deprecation", std::string{});
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoResourcesConfiguration::Group, dataType, includeBuiltins, sources)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoResourcesConfiguration::Source, provider, kind, values)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoResourcesConfiguration, groups, sources, bindings, completion)

struct ClientLuduvoDirectoriesConfiguration
{
    /// Root of Luduvo's roaming per-user data. The Client content store lives below this directory.
    std::string roaming{};
    /// Root of Luduvo's local per-user data.
    std::string local{};
    /// Root of Luduvo LSP's project-context database. Files are derived below this directory.
    std::string context{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoDirectoriesConfiguration, roaming, local, context)

struct ClientLuduvoContextConfiguration
{
    /// Whether the experimental Luduvo context integration is enabled.
    bool enabled = false;
    /// Whether stale project context should be refreshed through a disposable Luduvo Editor process.
    bool autoDump = true;
    /// Refresh on demand when true; refresh tracked projects as soon as they become stale when false.
    bool lazyRefresh = false;
    std::string dumpMethod = "auto";
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientLuduvoContextConfiguration, enabled, autoDump, lazyRefresh, dumpMethod)

struct ClientLuduvoConfiguration
{
    /// Luduvo's per-user Client directory. The content store lives below this directory.
    std::string dataDirectory{};
    ClientLuduvoDirectoriesConfiguration directories{};
    /// Destination directory for the startup export of the installed Slang shader sources.
    std::string slangExportPath{};
    ClientLuduvoContextConfiguration context{};
    /// Per-notification enablement overrides, keyed by stable Luduvo notification identifier.
    ClientLuduvoNotificationConfiguration notifications{};
    ClientLuduvoDefinitionsConfiguration definitions{};
    ClientLuduvoDiagnosticsConfiguration diagnostics{};
    ClientLuduvoHoverConfiguration hover{};
    ClientLuduvoResourcesConfiguration resources{};
    /// Semantic bindings shared by completion, hover, and editor providers.
    std::vector<ClientLuduvoBindingConfiguration> bindings{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    ClientLuduvoConfiguration, dataDirectory, directories, slangExportPath, context, notifications, definitions, diagnostics, hover, resources, bindings)

struct ClientPlatformConfiguration
{
    LSPPlatformConfig type = LSPPlatformConfig::Luduvo;
    ClientLuduvoConfiguration luduvo{};
    settings::CategoryConfiguration<bool> features{};

    bool featureEnabled(std::string_view name, bool fallback = true) const
    {
        return features.resolve(name, fallback);
    }
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientPlatformConfiguration, type, luduvo, features);

// These are the passed configuration options by the client, prefixed with `luau-lsp.`
// Here we also define the default settings
struct ClientConfiguration
{
    logging::Configuration reporting{};
    /// Whether to automatically autocomplete end
    /// DEPRECATED: Use completion.autocompleteEnd instead
    bool autocompleteEnd = false;
    std::vector<std::string> ignoreGlobs{"**/_Index/**"};
    ClientPlatformConfiguration platform{};
    ClientRobloxSourcemapConfiguration sourcemap{};
    ClientDiagnosticsConfiguration diagnostics{};
    ClientTypesConfiguration types{};
    ClientInlayHintsConfiguration inlayHints{};
    ClientHoverConfiguration hover{};
    ClientCompletionConfiguration completion{};
    ClientSignatureHelpConfiguration signatureHelp{};
    ClientRequireConfiguration require{};
    ClientIndexConfiguration index{};
    ClientFFlagsConfiguration fflags{};
    ClientBytecodeConfiguration bytecode{};
    ClientFormatConfiguration format{};
    ClientPluginConfiguration plugins{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ClientConfiguration, reporting, autocompleteEnd, ignoreGlobs, platform, sourcemap, diagnostics, types,
    inlayHints, hover, completion, signatureHelp, require, index, fflags, bytecode, format, plugins);
