# Configuration reference

[Back to the README](../README.md)

## Settings

Luduvo LSP introduces or otherwise changes plenty of config settings to customize its behavior. These include:

| Setting | Type | Default | Description |
|---|---|---:|---|
| `reporting.default` | reporting defaults | `{ "logs": "Info", "ui": false }` | Controls operational log verbosity. See [Logs](#logs). |
| `reporting.categories` | map of dotted categories to reporting overrides | `{}` | Overrides verbosity for individual categories and their children. |
| `platform.type` | `"standard"`, `"roblox"`, or `"luduvo"` | `"luduvo"` | Selects the platform integration. Luduvo LSP adds the `luduvo` option and makes it the default. |
| `platform.luduvo.dataDirectory` | string | `""` | Legacy override for Luduvo's per-user Client directory. For new configs, set `directories.roaming` to the parent of the Client folder. |
| `platform.luduvo.directories.roaming` | string | `""` | Overrides the root of Luduvo's roaming per-user data. An empty value uses the operating-system default. This takes precedence over the legacy `dataDirectory` setting. |
| `platform.luduvo.directories.local` | string | `""` | Overrides the root of Luduvo's local per-user data. An empty value uses the operating-system default. |
| `platform.luduvo.directories.context` | string | `""` | Overrides the directory containing Luduvo LSP's project-context database. An empty value derives it from the local data directory. |
| `platform.luduvo.slangExportPath` | string | `""` | Exports the active installation's Slang shader sources to this directory in the background at startup. An empty path disables the export. |
| `platform.luduvo.context.enabled` | boolean | `false` | Enables the experimental Luduvo context integration. The Release 1 preview remains opt-in. |
| `platform.luduvo.context.autoDump` | boolean | `true` | Refreshes stale context with the bundled scene dumper or a disposable Luduvo Editor process. If it is disabled or fails, the LSP provides the manual `world.dump` command instead. |
| `platform.luduvo.context.dumpMethod` | string | `auto` | `savedScene` uses Luduvo's world dumper. `studio` uses Studio. `ask` shows a method picker. `auto` tries the scene reader first and falls back to Studio. |
| `platform.luduvo.context.lazyRefresh` | boolean | `false` | Waits until context is needed before refreshing. Set to `false` with `context.autoDump: true` to refresh tracked projects as soon as they become stale. Reported by `context status`. |
| `platform.luduvo.notifications` | `{ default?, categories }` | `{}` | Overrides notification defaults. Set `categories["context.project.stale"]` to `false` to suppress its popup without disabling tracking or refresh. See [notification suppression](#notification-suppression). |
| `platform.luduvo.definitions.environments` | object | Server, client, and plugin suffixes | Configures built-in and custom declaration environments. See [Project declaration discovery](#project-declaration-discovery). |
| `platform.luduvo.definitions.serverOverride` | string | `""` | Compatibility alias for `definitions.environments.server.file`. |
| `platform.luduvo.definitions.clientOverride` | string | `""` | Compatibility alias for `definitions.environments.client.file`. |
| `platform.luduvo.definitions.defaultEnvironment` | string or `null` | `null` (uses `"server"` by default) | Selects a built-in or custom environment for files that match no suffix or plugin entrypoint. |
| `platform.luduvo.definitions.defaultScriptSide` | `"server"` or `"client"` | `"server"` | Compatibility alias used when `defaultEnvironment` is unset. |
| `platform.luduvo.definitions.scriptApiLevel` | integer | `0` | Overrides the API level used for checking. At zero, the server uses the cached level for a tracked place at the workspace root, when available. Reload after changing this setting or refreshing the cached level. |
| `platform.luduvo.definitions.globalPolicy` | `"luduvoOnly"`, `"definitionFilesOnly"`, `"preferLuduvo"`, `"preferDefinitionFiles"`, or `"combine"` | `"combine"` | Controls how official Luduvo declarations interact with `types.definitionFiles`. |
| `platform.luduvo.definitions.conflictWinner` | `"luduvo"` or `"definitionFiles"` | `"luduvo"` | Chooses which source owns a duplicate global when `globalPolicy` is `combine`. |
| `platform.luduvo.definitions.exposePrivateTypes` | boolean | `false` | For some reason, official Luduvo definition files purposely hides certain types. If you enable this, Luduvo LSP will force all top-level `type` aliases from Luduvo definition files into exported globals. May cause issues with type checking and Luduvo's own type checker likely won't like that you are using, so it's disabled by default. |
| `platform.luduvo.diagnostics.default` | severity | `"default"` | Default diagnostic severity; `default` preserves each rule's registered severity. |
| `platform.luduvo.diagnostics.categories` | map of dotted rule IDs/categories to severity | `{}` | Overrides individual Luduvo diagnostics with `default`, `error`, `warning`, `information`, `hint`, or `off`. |
| `platform.luduvo.hover.presentation` | `"rich"` or `"standard"` | `"rich"` | Selects Luduvo's API-aware hover layout or the upstream-compatible hover layout. Standard hovers keep documentation above the type definition. |
| `platform.luduvo.hover.maxTitleLength` | integer or `null` | `96` | Limits the visible title length. URLs do not count toward the limit. Use `null` to disable truncation. |
| `platform.luduvo.hover.maxTypeDefinitionLength` | integer or `null` | `2000` | Limits the Luau type definition shown in rich hovers. `null` disables truncation. |
| `platform.luduvo.hover.sections` | string array | `["title", "tags", "divider", "default", "deprecation", "summary", "notes", "resources", "divider", "type"]` | Controls the order of rich hover and completion documentation. Entries can repeat. The `notes` section includes documented effects. Add `example` to show code examples when available. Use `[]` to hide rich documentation. |

`notes` and `default` appear when the resolved symbol has that metadata. For example, `Instance.Velocity` has both, while `Instance.Transparency` has a documented default.

Deprecated Luduvo API members show a tag and any documented replacement guidance. Completion deprioritizes them and clients can display them with strikethrough. Luau's `DeprecatedApi` lint reports dot access and method calls. Quoted bracket access such as `obj["OldMember"]` can bypass that lint.
| `platform.luduvo.resources.groups` | map of resource-group names to group dictionaries | `{}` | Each group defines `dataType`, `includeBuiltins` (boolean that decides whether or not to auto-include LSP-maintained Luduvo built-in sources), and a list of source names. Missing built-in groups implicitly use their active Luduvo built-ins. Use `string` for string literals, `componentHandle` for typed component expressions, or `componentInitializer` for initializer keys in positional call bindings. |
| `platform.luduvo.resources.sources` | map of source names to source dictionaries | `{}` | Defines the resources that each resource group uses. Static `values` entries may be strings or dictionaries containing `name` and optional Markdown `documentation`; a source may be shared by multiple groups. |
| `platform.luduvo.bindings` | array of binding dictionaries | `[]` | Adds some constraint/feature for custom symbols |
| `platform.luduvo.resources.completion.enabled` | boolean | `true` | Enables resource-name suggestions in resource-constrained arguments. Disabling it does not hide resource metadata from hovers or signature highlighting. |
| `platform.luduvo.resources.completion.disabledKinds` | string array | `[]` | Disables resource-name completion for the listed resource kinds. |
| `platform.luduvo.resources.completion.disabledApis` | string array | `[]` | Disables resource-name completion for the listed canonical API symbols. |

### Project declaration discovery

In luduvo, different APIs become accessible to you depending on the context the file you make is in. Luduvo LSP automatically detect the context of your scripts, then finds and assigns Luduvo's `server`, `client`, or `plugin` declaration files for linting/autocomplete respectively. Currently,

- Server defaults to `.server.lua`/`.server.luau`
- Client defaults to `.client.lua`/`.client.luau`
- Plugin environment recognizes `.plugin.lua`/`.plugin.luau`/`.plugins.lua`/`.plugins.luau` for consitency reasons, but also recognizes specific filepath structures like `plugins/build/init.lua` or `plugins/build/init.luau`
  - Plugin declarations specifically compose on top of the `server` environment selected for the project
- Files with no matching suffix or plugin entrypoint use whatever is defined in `definitions.defaultEnvironment`. It accepts `server`, `client`, `plugin`, or any other environment name specified in `definitions.environment` (see the next paragraph for context on what this is). If it is unset, it defaults to `server`.

If you want to override the built-in `server`, `client`, and `plugin` environments or add your own, use `platform.luduvo.definitions.environments`. For every environment name you add, you can specify a custom list of affected file `suffixes`, the custom declaration `file` they should use, and a `base` environment if you want to inherit from an existing environment like the built-in `plugin` environment does. For example, if I wanted to override the `server` environment to use a custom declaration file and make a new `tools` environment that inherits from `client`, I would use this config:

```json
{
  "platform": {
    "luduvo": {
      "definitions": {
        "defaultEnvironment": "server",
        "environments": {
          "server": {
            "file": "types/server.d.luau"
          },
          "tools": {
            "suffixes": [".tool.lua", ".tool.luau"],
            "file": "types/tools.d.luau",
            "base": "client"
          }
        }
      }
    }
  }
}
```
In the case of conflicting suffixes, the longest matching suffix wins. Custom environments always win a same-length conflict against a built-in environment, and multiple same-length custom environments is just emits a config error.

Luduvo LSP uses the configured declaration file in `environments` when it can find it. Otherwise, it checks for any matching filenames in the workspace's declaration files, the active Luduvo installation, and finally uses the compatible declaration snapshot bundled in the LSP. For API 58 and later, an exact declaration level takes priority over an older compatible level.

#### Require aliases

Luduvo LSP registers require aliases for directories that exist on disk. `@scripts` points to `scripts/` under the detected project root, or under the workspace root if no project is detected. For the modern API, `@luduvo` points to `content/versions/<active>/stdlib/` in the Luduvo installation, with `<active>` being whatever is Luduvo's active content version (the value read from `content/current`).

Aliases explicitly defined in Luau configuration take precedence.

## Workspace feature flags

Luduvo 58 introduced a new [levels system](https://docs.luduvo.com/reference/pages/script-api/), which means that almost anything about Luduvo and its API can change at any moment at any time. To ensure that Luduvo LSP stays relevant and usful regardless of what API version of Luduvo is running, most of its features have been reorganized into versioned, levels-based feature flags that can be enabled, disabled, or changed based on the API level that your project is using.

To change the API level and feature flags, you have two options: use the CLI's config options when starting the LSP, or use the LSP settings.

For the CLI method, `luduvo-lsp lsp` now comes with `--feature` and `--script-api-level` so you can specify the active LSP fflags and fflag versions respectively. For every Luduvo LSP feature you want to override, specify as many `--feature NAME=true|false` as needed. For every Luau-specific fflag, `--flag:KEY=VALUE` is still the way to set it. Finally, note that the flags set via this method take precedence over any LSP settings that suggest otherwise.

For the LSP settings method, `platform.features` controls which language features run in a workspace. Set `categories` to a map of boolean overrides. For example, `{"categories":{"completion.requirePaths":false,"hover.platform":false}}` hides require path suggestions and uses standard hover. An optional `default` applies unless a matching category overrides it. Existing feature settings still apply.

Core categories include `completion`, `completion.imports`, `completion.requirePaths`, `completion.platform`, `hover`, `hover.platform`, `signatureHelp`, `signatureHelp.platform`, `diagnostics`, `navigation.definition`, `navigation.typeDefinition`, `navigation.references`, `navigation.documentLinks`, `navigation.callHierarchy`, `rename`, `symbols.document`, `symbols.workspace`, `codeActions`, `semanticTokens`, `inlayHints`, `colors`, `folding`, `formatting.onType`, `compiler.bytecode`, `compiler.remarks`, `compiler.codegen`, `require.graph`, `commands.platform`, `debug.internalSource`, and `indexing`.

The `diagnostics.syntax`, `diagnostics.types`, `diagnostics.lint`, and `diagnostics.platform` categories control which diagnostics the editor receives. Luduvo coalesces push diagnostics after edits unless `diagnostics.deferEdits` is disabled. The parent operation has to be enabled before its contributors can run. These settings do not disable checks requested via the standalone `analyze` command.

Luduvo also supports `completion.platform.lifecycle`, `completion.platform.projectContext`, `completion.platform.resources`, `completion.platform.documentation`, `context`, and `context.refresh.automatic`.

`luduvo.slang.export` controls whether the startup export runs when an export path is configured.

`definitions.loadOnDemand` loads SolverV2 platform definitions when a file needs their environment. Editors can receive syntax diagnostics during that initial load. `schema.background` uses the helper's published project schema index, and `schema.background.progress` controls progress for the initial project index.

Append a resource group name to `completion.platform.resources` to disable its resource suggestions, or append a project provider name to `completion.platform.projectContext` to disable that provider's resource suggestions.

Anything that operates under an ID system normally also works here. For example, `luduvo.diagnostics.<rule-id>` disables a specific Luduvo rule in the editor and `analyze`, `luduvo.notifications.<notification-id>` disables a specific notification id/category, and `luduvo.commands.platform.<LSP-command-id>` disables a specific VSCode command.

`hover.standard` controls the standard tooltip, and `hover.platform.rich` controls Luduvo's rich hover specifically.

Project context also has their own share of feature flags:
| Flag | Behavior |
| --- | --- |
| `context.providers.ldv-dump` | Enables saved-scene capture and use of cached `ldv-dump` snapshots. |
| `context.providers.world-dump` | Enables Studio `world.dump` capture and use of cached `world.dump` snapshots. |
| `context.providers.studio-lsp` | Enables live Studio polling and use of live captures. The helper polls a project if any attached workspace has this provider enabled. |
| `context.providers.studio-lsp.handles` | Captures handle slots from Studio and makes them available to the workspace. |
| `context.providers.studio-lsp.hierarchy` | Captures hierarchy names from Studio and makes them available to the workspace. |
| `commands.context.<command>`, `commands.context.<command>.<kind>` | Controls helper commands when the CLI is invoked with `--settings`. Equivalent editor operations respect the same flags. For an omitted kind, use `overview`. |
| `codeActions.platform.luduvo.resolveProjectContext`, `codeActions.platform.luduvo.removeGeneratedTypes` | Controls the context quick fix and the generated-type removal refactors independently. |

On API 58+, the Studio provider contributes confirmed live child names to `Find`, `WaitFor`, and `FindDescendant`. Saved world context fills in other names and supplies attachment data. The live overlay cannot establish deletions or disambiguate children named like API members.

When the active declarations expose script handles, `schema.handles` enables project-backed typing and completion for `handles` plus slot suggestions for `GetHandle` on known receivers. Use `schema.handles.typing` to toggle typing independently, or `completion.platform.projectContext.handle` to toggle project-backed suggestions. Empty Studio replies can mean the script was unrecognized, so a missing slot does not produce a diagnostic.

For example, disable `commands.context.forget` to block forgetting context in both the configured CLI and the editor, or disable `commands.context.inspect.instance` for instance inspection alone. The capture flags leave saved history available to inspection. When only one offline capture provider is enabled, automatic refresh uses that provider directly.

The LSP selects the newest bundled hover catalog in the project's API family at or
below its script API level. Legacy projects earlier than API 54 can use the API 54 catalog. When the
level is unknown, the LSP uses the newest bundled catalog.

Use `platform.features.categories` to override selection. For example,
`"documentation.luduvo.54": true` forces the API 54 catalog. Set a catalog's flag to
`false` to exclude it. If several catalog flags are explicitly enabled, the highest
API level wins. Set `documentation.luduvo` to `false` to disable all bundled
documentation. For a launch override, use `--feature documentation.luduvo.54=true`.
Restart the language server after changing these flags. Documentation files supplied
by the client take precedence in each workspace.

## Slang shader API export

As of somewhat recently, Luduvo supports people writing custom material shaders in [Slang](https://slang-lang.org/)! While Luduvo LSP doesn't bundle a Slang language server with it, Luduvo LSP instead supports auto-exporting/updating Luduvo's shader library to a directory for use with a Slang language server. To set this up, set `platform.luduvo.slangExportPath` to a directory such as `./.luduvo/slang` and add that directory to your Slang language server's search paths. If there are any relative paths, they resolve from the workspace's starting folder.

Please note that dumping only happens at LSP startup, so restart Luduvo LSP after updating Luduvo to copy the active content version's `shaders/src`.

## Bindings

Bindings are a way to associate special LSP behavior with specific methods and functions. For now its usecases are somewhat limited but they'll expand in the future. While the exact binding fields will vary depending on the kind of binding you define, they all share the same 3 required fields:

1. `symbol` is the name of the thing to bind, like `MyLibrary.Spawn`, `Color3.new`, etc. It's a bit unintuitive, but this also supports bindings to functions in types like `Instance`, `World`, etc. So if you wanted `self:AddAccessory` to get a custom type, you would use `Instance.AddAccessory` as the symbol name.
  - Currently, (most) bindings will NOT work with normal functions because they are too vague and can pop up in multiple places defined differently thanks to scope-related issues. If you want to bind a local function, you must declare it in a `.d.luau` file, add it to your config via `types.definitionFiles`, then change `luduvo.definitions.globalPolicy` to `combine`. If the Luduvo declarations and your custom declarations conflict with each other, also change `luduvo.definitions.conflictWinner` to `definitionFiles`. Future releases will make this process easier, I promise.
2. `kind` is the type of binding to apply to the symbol. Right now the only bindings I made are `resource`s and `color`, but more will be added in the future.
3. `target` is the name of the parameter(s) that get affects or gets affected by your chosen binding alongside additional information that might be needed to better resolve the binding for said parameter(s). It's hard to explain what this does in words since every binding kind could use `target` in different ways. Depending on the kind of binding, this can be a single parameter name or a list of parameter names.

For example, to bind `MyLibrary.Spawn` to `coolBinding` that affects its `cool` parameter I'd write:

```json
{
    "bindings": [
      {
        "symbol": "MyLibrary.Spawn", // note that the symbol is literally just the function's name. Do not include the rest of the API path like `@luduvo/client/globaltype/MyLibrary.Spawn`
        "kind": "coolBinding",
        "target": {
          "parameter": "cool"
        }
      }
    ]
}
```

### Color bindings

Colors are a type of binding that provides LSP color picker for previewing and argument autofill for the functions and parameters that are binded to it. Since colors can be filled in a variety of ways, the color binding supports a special `encoding` field that allows you to specify a custom color palette to use for the color picker.

For example, an RGB-autofiller color picker is specified like this:

```json
{
  "bindings": [
    {
      "symbol": "MyLibrary.Color",
      "kind": "color",
      "target": {
        "parameters": ["r", "g", "b"]
      },
      "encoding": "rgb"
    }
  ]
}
```

While something like an Hexadecimal-autofiller color picker is specified like this:

```json
{
  "bindings": [
    {
      "symbol": "MyLibrary.Color",
      "kind": "color",
      "target": {
        "parameter": "hexColor"
      },
      "encoding": "hex"
    }
  ]
}
```
Note that you should only be mentioning the **affected** parameters in your target, as Luduvo LSP will only change those. If the target has extra parameters other than the ones mentioned, they will be ignored.

Currently, the full list of supported encodings are:

| Color Encoding | Parameters |
|---|---|
| `rgb` | `r: number(0-1)`, `g: number(0-1)`, `b: number(0-1)` |
| `rgb255` | `r: number(0-255)`, `g: number(0-255)`, `b: number(0-255)` |
| `hex` | `hexColor: string` |
| `hsv` | `hue: number(0-360)`, `saturation: number(0-1)`, `value: number(0-1)` |

### Resources

Resources supply enum-like name suggestions through bindings for function arguments, type arguments, and member/table fields. These come in handy with respect to Luduvo's API, as there are many generic strings that don't actually act as enums when they should.

To create and bind resources, there are 3 main systems in play:

#### Resource sources

In order to use assemble a resource, you must first tell Luduvo LSP where to find its contents. To do so, you need to give Luduvo LSP a list of providers to use for resource autocomplete called `sources`.

To make a source, you need to add them to a dictionary in `resources.sources`. Each key in the dictionary is the name of the source, and the value is another dictionary that defines how Luduvo LSP should fetch the resource values. Each source dictionary can define some `provider`, and that provider may have additional fields that define how the provider should be used. If not defined, it defaults to `static`.

Currently, all the providers are:

| Provider | Extra settings | Supplies |
|---|---|---|
| `static` | `values: ["" \| {name: "", documentation: "" }]` | A list of names with optional documentation |
| `project` | `kind: "event-table"` | Event-table names indexed from associated project scripts and attached core scripts. |
| `project` | `kind: "handle"` | Handle names observed in reads from scripts attached to the same instance as the current script. These are hints, not proof that the handles exist at runtime. |
| `project` | `kind: "script"` | Paths of all scripts used with the selected project |
| `project` | `kind: "component"` | Named custom components declared by API 58+ project scripts and imported Luduvo packages. |

Project sources require project context. For example, `{ "provider": "project", "kind": "script" }` supplies script paths to any group that includes that source. See [Project schemas](project-context.md#project-schemas-and-portable-types) for indexing details.

For a static source, `values` can be plain strings or dictionaries containing a required `name` field alongside a plethora of other optional fields. Those include Markdown `documentation` (rendered in the `summary` section), `notes` (a list of strings), `example` (a string of Luau code), `deprecated` (a boolean), and `deprecation` (replacement guidance). Tooltips follow `platform.luduvo.hover.sections`. Source values marked as deprecated here should act the exact same as how deprecated values are normally handled by your editor (assuming they support it).

```json
{
  "resources": {
    "sources": {
      "sourcelist-name": {
        "provider": "static",
        "values": [
          {
            "name": "Test",
            "documentation": "A project-defined prefab.",
            "notes": ["Use this prefab for existing maps."],
            "example": "local prefab = game.Prefabs.Spawn(\"Test\")"
          },
          "Test2 with no documentation"
        ]
      }
    }
  }
}
```

#### Resource groups

After defining your sources, you can define groups that apply those sources to your code. When making a group, you need to specify 3 things:

- The name of the group via naming the dictionary key that references the group the group's name
- The `sources` the group is using, and optionally `includeBuiltins` if the group is meant to build on top of existing built-in resources with the same name. An empty source list with `includeBuiltins` set to `false` intentionally provides no names, so if you need to "disable" a resource, you can.
- The `dataType`, which can be `string`, `componentHandle`, or `componentInitializer`.

These 3-4ish settings must go into a new dictionary inside `resources` called `groups`. For example:

```json
{
  "resources": {
    "groups": {
      "group-name": {
        "sources": [
          "sourcelist-name"
        ],
        "dataType": "string",
        "includeBuiltins": false // Unless you're extending built-in resources, you normally don't even need to include this in your config
      }
    }
  }
}
```

When you need to apply custom resources to your code, these are the names that you need to refer to your resource as so remember them good. You will never refer to a resource by its source name-- it has to be this.

If you ever want to modify the built-in groups Luduvo LSP comes with, this is the full list:

- `component`, which contains all of the names for the components in Luduvo
- `prefab`, which contains all of the names for the prefabs in Luduvo
- `object`, which supplies built-in names to `Instance.new`. Enable the `notes` hover section to see documented starting components.
- `event-table`, which contains all of the names for the event tables in your project
- `handle`, which contains all of the names for the handles in your project
- `script`, which contains all of the names for the scripts in your project
- `children`, which supplies direct child names for a resolved receiver
- `descendants`, which supplies child names at any depth for custom bindings
- `tag`, which supplies tag names from the captured scene
- `attribute`, which supplies attribute names on a resolved receiver

The last seven groups uses sources with the `project` provider, so they won't normally show up unless you have project context enabled. To overwrite these builtin groups, just define a new group with one of these names and it'll override that built-in group. Set `includeBuiltins: true` if you are looking to extend the builtins and not override them completely.

#### Resource bindings

Finally, after defining your resource groups, you need to tell Luduvo LSP how to bind them to your code. This would be where the `bindings` come in. To use resource bindings, you need to define the new binding kind as `resource`, then specify the group name and the parameter name to bind it to like so:

```json
"bindings": [
  {
    "symbol": "MyLibrary.Spawn",
    "kind": "resource",
    "target": {
      "parameter": "name" // The name of the parameter in the symbol's signature
    },
    "group": "prefab" // The name of the resource group that needs to be binded to this symbol
  }
]
```

`target.kind` selects where a resource binding applies.

- `callParameter` is the default and matches a named parameter using `parameter`.
- `callArgument` matches a call argument by its one-based `index`. Set `variadic: true` inside `target` to match that argument and all later arguments.
- `typeArgument` matches a type argument by its one-based `index`.
- `member` matches a table or class member and requires no position.

For example:

```json
{ "symbol": "MyAwesomeType", "kind": "resource", "group": "event-table", "target": { "kind": "typeArgument", "index": 1 } }
```

Note that the built-in `event-table`, `handle`, and `script` groups require that project context is enabled for you to get anything out of them.

Resource bindings intentionally only take one parameter name at a time because different parameters might want different resource groups to bind to. As such, you need to make a separate binding for each parameter:

```jsonc
"bindings": [
  {
    "symbol": "MyLibrary.Spawn",
    "kind": "resource",
    "target": {
      "parameter": "name" // The name of the parameter in the symbol's signature
    },
    "group": "test" // The name of the resource group that needs to be binded to this symbol
  },
  {
    "symbol": "MyLibrary.Spawn",
    "kind": "resource",
    "target": {
      "parameter": "newName" // A different name in the same symbol's signature
    },
    "group": "test2"
  }
]
```
There is a chance that said parameter is a varadic, or accepts multiple values than just one. If so, you can specify it via a `varadic` field in the `target` section like so:

```jsonc
"bindings": [
  {
    "symbol": "MyLibrary.Spawn",
    "kind": "resource",
    "target": {
      "parameter": "name", // The name of the parameter in the symbol's signature
      "varadic": true // Whether the parameter accepts multiple values
    },
    "group": "test" // The name of the resource group that needs to be binded to this symbol
  }
]
```
This should go without saying, but there are a few more things to keep in mind when configuring resource bindings to a specific parameter:

- The parameter name must match the name of the parameter in the symbol's signature (its case sensitive)
- The binded parameter must match the `dataType` of the resource group it is being binded to (which again is just `string` for now)
- The last binding defined for a given symbol/parameter combo will overwrite any previous bindings (including bindings that are predefined internally by Luduvo LSP)

Once this is done, Luduvo LSP will automatically update any tooltip references to this parameter in your code. For grammar reasons, you might also need to tell Luduvo that the parameter is a plural noun:

```jsonc
"bindings": [
  {
    "symbol": "MyLibrary.Spawn",
    "kind": "resource",
    "target": {
      "parameter": "name", // The name of the parameter in the symbol's signature
      "varadic": true, // Whether the parameter accepts multiple values
    },
    "group": "test", // The name of the resource group that needs to be binded to this symbol
    "pluralResourceNoun": true
  }
]
```

To combine everything together, take this for example that extends the built-in prefabs with your own project prefabs, create a custom "animation-state" group, and mark a custom function parameter as accepting prefab names:

```jsonc
{
  "platform": {
    "luduvo": {
      "resources": {
        "groups": {
          "prefab": {
            "dataType": "string",
            "includeBuiltins": true,
            "sources": ["project-prefabs"]
          },
          "animation-state": {
            "dataType": "string",
            "sources": ["default-states"]
          }
        },
        "sources": {
          "project-prefabs": {
            "provider": "static",
            "values": [
              {
                "name": "MyProjectPrefab",
                "documentation": "This is my awesome prefab description."
              }
            ]
          },
          "default-states": {
            "provider": "static",
            "values": ["Idle", "Running"]
          }
        }
      },
      "bindings": [
          {
            "symbol": "MyLibrary.Spawn", // note that the symbol is literally just the function's name. Do not include the rest of the API path like `@luduvo/client/globaltype/MyLibrary.Spawn`
            "kind": "resource",
            "target": {
              "parameter": "name"
            },
            "group": "prefab"
          }
      ]
    }
  }
}
```

## Diagnostics and linting

Luduvo LSP comes packed with its own custom error diagnostics that lint a select few runtime errors that would normally only trigger when running the project in a live game. So far, these are the ones that have been implemented:

| Rule ID | Default Severity | Trigger Condition |
|---|---|---|
| `net.conflicting-declaration` | error | Statically known Net declarations with the same name disagree on direction, field count, field type, or transport setting. Cross-file checks use the tracked project index. |
| `component.presence` | warning (off by default) | Using `Entity.Position` as a presence check. Enable `luduvo.diagnostics.component.presence` in `platform.features` to opt in. |
| `script.autorun-self-access` | error | Attempting to use Luduvo's `self` inside an `autorun` directory, where Luduvo supplies `nil`. Should not trigger if you redefine `self` locally |
| `world.empty-query` | error | Calling `game.World.Query` or `World.Query` without any expected arguments (a string component name or `Pair`) |
| `event-table.write` | error | Writing EventTable members or EventColumn rows. |
| `event-table.fields.count` | error | Using more than 24 fields in an event-table |
| `event-table.fields.shape` | error | Not formatting the fields for an event table in the correct `{{"field", game.EventTable.Type}}` shape |
| `event-table.fields.type` | error | Using an unknown or invalid `EventFieldType` value while declaring an event table field |
| `event-table.fields.empty-name` | error | Having empty string(s) as an event-table field name |
| `event-table.fields.name-length` | error | Writing a table field name that exceeds 31 bytes (usually that's 31 total characters but some characters can take up more than 1 byte) |
| `event-table.fields.reserved-name` | error | Using count, sender, tick, Push, PushTo, Rows, ToServer, ToClients, F32, I32, U8, Bool, Vec3, Color, Instance, Entity, String, FireServer, FireClient, FireAllClients, OnServerEvent, or OnClientEvent as an event table field name |
| `event-table.fields.duplicate` | error | Using the same field name twice in an event table field |
| `event-table.unknown-column` | error | Accessing an undeclared literal column on an event table whose inline column lists are fully indexed. Inherited API members remain available; incomplete or aliased schema lists retain an open fallback |
| `directive.invalid-nolint` | warning | Referring to an unknown Luduvo diagnostic rule in a `--!nolint luduvo/...` directive, or slightly mispelling it to the point that the LSP can guess what your intent was. Any lint that doesn't start with `luduvo/` won't get this lint and instead gets the default upstream Luau hint |

If you feel the need, severities can be changed without globally disabling every Luduvo diagnostic:

```jsonc
{
  "platform": {
    "luduvo": {
      "diagnostics": {
        "default": "default", // Keep the LSP-assigned default severities for all diagnostics not specified in categories
        "categories": {
          "script": "warning", // All script diagnostics are treated as warnings...
          "script.autorun-self-access": "off" // ... Save for self-access diagnostics, which are disabled entirely
        }
      }
    }
  }
}
```

Supported severities are `default`, `error`, `warning`, `information`, `hint`, and `off`. Category keys work somewhat like a collasped dictionary, with dotted IDs representing how far nested you are when modifying severities. The most specific matching entry wins, followed by `diagnostics.default`, followed by the builtin default severities shown in the table above.

Just like normal lints, Luduvo lints can also be suppressed via `--!nolint`:

```luau
--!nolint luduvo/world.empty-query
```

Luduvo nolint arguments are start with `luduvo/`, but note that diagnostic IDs used in your config omit that prefix. Nolint arguments can only specify individual rule IDs for now. Only 1 rule per line is supported. A bare `--!nolint` suppresses all Luduvo lints alongside Luau's built-in ones

## Notification suppression

Since context notifications can get annoying, Luduvo can now selectively suppress them through `platform.luduvo.notifications`. For example:

```json
{
  "platform": {
    "luduvo": {
      "notifications": {
        "default": false, // Every other notification not specified in categories is disabled by default
        "categories": {
          "context": true, // All context notifications are enabled...
          "context.autodump.started": false // ...except for the autodump notification, which is disabled/suppressed
        }
      }
    }
  }
}
```

Keys inside `categories` can be notification IDs or dotted categories such as `context`, `types`, `server`, `definitions`, and `configuration`. Outside that, the config works identically to diagnostic's own `categories` config so there's no need to repeat how it works here.

Below is the full list of notification IDs and their supression defaults:

| Notification ID | Default | Appears when... |
|---|---|---|
| `configuration.invalid` | On | Invalid Luduvo diagnostics, bindings, or resource settings are ignored |
| `definitions.fallback` | On | Installed or overridden Luduvo definitions cannot be loaded and fallback definitions are used |
| `types.export.created` | On | The helper creates a referenced generated project type module. |
| `types.export.updated` | Off | Saved schemas change a generated module. |
| `types.export.failed` | On | An active type export cannot be written. |
| `types.export.conflict` | On | A user-owned file occupies the generated module path. |
| `types.export.stopped` | Off | The last generated module reference disappears. |
| `server.crash-reporting.suggestion` | On | The VS Code extension crashes after an unexpected exit, though only if the binary its using has reporting support. For Luduvo LSP specifically, you will likely never naturally see it |
| `context.tracking.started` | On | The first live LSP begins tracking a project |
| `context.tracking.stopped` | Off | The last live LSP stops tracking a project during a registration update. A forcibly terminated LSP cannot send this message |
| `context.project.stale` | On | A tracked project becomes stale and automatic refresh is disabled or cannot start. Offers Autodump and Redump manually |
| `context.files.added` | Off | Newly inferred script attachments are added to context. Multiple additions may be grouped into one message |
| `context.autodump.started` | Off | An offscreen automatic dump starts |
| `context.updated` | Off | A new world dump replaces captured project context. Includes save/autosave provenance and source age, with a Redump manually action |
| `context.dump.choose-method` | On | Offers two dump methods in editors without a native picker when `context.dumpMethod` is `ask`. Suppressing it leaves automatic refresh pending. |
| `context.autodump.failed` | On | An automatic dump fails. Includes the manual `world.dump` command as a fallback |
| `context.refresh.required` | On | Fresh context is needed for whatever action you are about to preform but said project's content is stale. Also will appear if automatic dumps are enabled and it can't refresh on its own for whatever reason |
| `context.selection.required` | On | Luduvo LSP doesn't know which project context to use for an opened script that belongs to multiple projects |
| `context.state` | Off | A context-state check reports that no project matches or that the selected capture is current |
| `context.error` | On | Some error occurs while reading context or updating project tracking |
| `slang.export.failed` | On | The configured Slang source export could not complete |

Actionable LSP prompts offer **Do not show again**. Plain warnings such as `slang.export.failed` can be suppressed by ID in notification settings.

## Logs

In VSCode, open **View > Output** (`Ctrl+Shift+U`) and select **Luduvo Language Server** from the channel dropdown. To enable detailed operational logs, set `luduvo-lsp.reporting.default` to `{ "logs": "Verbose", "ui": true }` in VSCode settings. The `ui` option also enables context debug information in tooltips.

Functionally, Luduvo logs work the same as logs from any other LSP (outside of the helper, which writes its logs to stderr because stdout is already being use to spit out outputs). However, you can configure how verbose the logs are and what the logs talk about in `luduvo-lsp.reporting` in your config:

```json
"reporting": {
  "default": { "logs": "Info", "ui": false },
  "categories": {
    "helper": { "logs": "Debug" }, // All helper logs get reported with debug-level verbosity, but...
    "helper.autodump": { "logs": "Verbose" }, // helper.autodump logs specifically get reported with verbose verbosity
    "context.schemas": { "logs": "Debug", "ui": true } // and context.schemas logs get reported with debug ui appended to hovers
  }
}
```

Note that notification suppression is separate from logging, so disabling logging for something like `helper.autodump` won't make autodump notifications go away. You'll have to set both to off to achieve that behavior.
This is probably the only Luduvo-specific setting that isn't inside the `luduvo` platform settings, since EVERY part of luau needed to be hooked into Luduvo's log wrapper or else the log file will look weird and work haphazardly.

Reporting's dot-separated category names work exactly the same as diagnostics and notification's `category` structure, where the most specific category name takes precedence over the ones before it.

Each reporting entry independently controls `logs` and `ui`. UI debugging can be enabled without enabling debug logs, and vice versa. If you enable UI debugging for a category, hover and autocomplete markdown UI will get debug information relating to that specific setting appended to the bottom of it.

Log levels are `Off`, `Error`, `Warning`, `Info`, `Debug`, and `Verbose` (all case-insensitive). Debug-level logs and higher can contain local paths and editor output, so if you plan on sharing your logs and you care about things like that, be sure to sanitize them before sharing. Source files, full world dumps, and protocol payloads are not included normal logging.

Here is a table of all the categories and what they generally log:

| Categories | Events |
| --- | --- |
| `server.lifecycle`, `server.configuration`, `server.communication` | Server lifecycle, settings, communication failures |
| `workspace.files`, `workspace.definitions` | File watching, definition loading and fallback |
| `bindings.resources`, `bindings.colors` | Resource and color binding configuration and resolution |
| `analysis`, `analysis.diagnostics` | Analysis failures, diagnostics, analysis timing |
| `requests.hover`, `requests.completion`, `requests.signatureHelp`, `requests` | Request timing and failures; operation-specific decisions where instrumented |
| `context.tracking`, `context.snapshots`, `context.refresh`, `context.schemas`, `context.exports` | LSP context tracking, snapshot updates, freshness and refresh coordination |
| `helper.lifecycle`, `helper.clients`, `helper.commands`, `helper.storage`, `helper.cleanup` | Shared helper lifecycle, registrations, command watching, storage, cleanup |
| `helper.autodump`, `helper.autodump.process`, `helper.autodump.autosaves` | Dump lifecycle, editor launch/exit/output, autosave preservation |
| `documentation.sources` | Documentation provenance in hover and completion when UI debugging is enabled |
| `other` | Events without a more specific category |

CLI commands accept `--log-level [level]`, which overrides category settings for that run. Context commands also respect `reporting` settings if you pass in your config with `--settings`. Since all running LSPs share the same helper process, helper events belonging to a specific LSP process are relayed sent back to said LSP, where each LSP process will apply its own logging settings.

Finally, note that `reporting` doesn't control notifications and general notification suppression. If you need to change that, do so in the dedicated `notifications` section of your config
