# Luduvo Language Server

A (very incomplete) fork of Jonny Morganz's [Luau Language Server](https://github.com/JohnnyMorganz/luau-lsp) to work with Luduvo. The docs linked in this readme only covers the Luduvo-specific changes, so [check them out](#further-reading) for more information on how to use this.

<!-- luduvo-api-stats:start -->
As of Luduvo 61, the prefab section of `resources.luduvo.json`, `globalTypes.luduvo.client.d.luau`, and `globalTypes.luduvo.server.d.luau` files inside Luduvo LSP are essentially copy/pasted global type files straight from Luduvo itself (you can find them in the `prefabs/` and `defs/` directory of your Luduvo install's roaming data equivalent respectively). The components side of `resources.luduvo.json` was dumped from Luduvo's `LuduvoEditor.exe`. Currently, these files contain ~7618 entries spanning across:

```text
├── 7,219 API entries (2,527 documented)
│   ├── 6,839 entries under 1,029 types (2,169 documented)
│   │   ├── 802 types with members (Entity, ComponentNamespace, Query, Signal, etc. | 268 documented)
│   │   │   ├── 641 Entity members (104 documented)
│   │   │   │   ├── 24 methods (entity:Has, entity:Find, entity:Set, etc. | all documented)
│   │   │   │   └── 617 fields (entity.Position, entity.Parent, etc. | 80 documented)
│   │   │   ├── 308 Component namespace members (Component.Find, Component.Position, etc. | none documented)
│   │   │   └── 4,861 other type members (Query.System, Signal.Connect, PluginEdit.Create, etc. | 1,778 documented)
│   │   └── 227 types without member entries (AnimLayers, CharacterInit, WornInit, etc. | 19 documented)
│   └── 380 entries under 47 globals (358 documented)
│       └── 43 globals with separate member entries (Net, Input, Vector3, task, etc. | 42 documented)
│           ├── 11 Entity global members (Entity.ActiveChanged, Entity.ChildAdded, Entity.Visible, etc. | all documented)
│           └── 322 other global members (Net.ToServer, Prefabs.Spawn, Vector3.new, task.wait, etc. | 302 documented)
├── 361 Exposed* components (Position, Character, Anchored, etc. | 269 documented)
│   └── * = Luduvo uses more components than this, but those aren't exposed in scripts
└── 38 Prefabs (Part, ScreenGui, SpawnLocation, etc. | none documented)
```

Out of said 7618 entries, there are docs for about 2796 of them.
<!-- luduvo-api-stats:end -->

Luduvo also refers to different global types depending on the script's scope (client, server, or plugin). Files ending in `.client.lua(u)` receive client globals, files ending in `.server.lua(u)` receive server globals, and files either ending with `.plugin(s).lua(u)` or belongs to `plugins/*/init.lua(u)` specifically receives plugin globals. Right now the default script side is set to `server` when parsing files that don't have a special suffix, but you can override this behavior in your config.

## Installation

For now, there is no official "auto updater" for Luduvo LSP (largely because making one might conflict with other autoupdaters already packaged inside your LSP). Maybe one will exist in the future if I decide that I no longer care (like with what happened with platform=luduvo), but for now you will need to manually reinstall it via the instructions below.

### Via VS Code

If you install the `luduvo-lsp` VSCode extension, it will automatically use the Luduvo LSP binary from the releases tab and apply the necessary configuration and reccomended defaults for you without you needing to do much of anything. It just works. For transparency, these are the settings that changed:

- `luau-lsp.platform.type` -> `"luduvo"`
- `luau-lsp.analyzeLuaFiles` -> `true`
- `luau-lsp.fflags.enableNewSolver` -> `true`
- `luau-lsp.sourcemap.enabled` -> `false`
- `luau-lsp.sourcemap.autogenerate` -> `false`
- `luau-lsp.diagnostics.workspace` -> `true`

You can still rechange these in your config and it will override these defaults.

Since the `luduvo-lsp` extension is not on the VSCode/VSCodium Marketplace, you will need to manually install it. Here's how to do that:

1. Download the latest release from the [releases tab](https://github.com/luduvo-devhub/luduvo-lsp/releases)
2. Extract the contents of the release archive
3. Open VSCode/VSCodium and go to `Extensions` (or `Preferences` > `Extensions`)
4. Click the `...` button in the top right corner and select `Install from VSIX...`
5. Navigate to the extracted release archive and select the `.vsix` file
6. Restart VSCode/VSCodium

Even though Luduvo LSP doesn't have auto updates, you can still use [VSIX Manager](https://marketplace.visualstudio.com/items?itemName=zokugun.vsix-manager) ([Codeium version](https://open-vsx.org/extension/zokugun/vsix-manager)) to add this repo as a custom extension source for automatic updates. A quick tutorial on that as well:

1. Download VSIX manager and make sure its running
2. Navigate to your VS Code JSON settings (not the regular settings page)
3. Add the following entry to `vsix.extensions`:
```json
{
  "vsix.extensions": [
    "github:luduvo-devhub/luduvo-lsp!luduvo-lsp"
  ]
}
```
4. Run **VSIX Manager: Adopt unmanaged extensions**
  - If you didn't install luduvo lsp beforehand, you can run **VSIX Manager: Synchronize extensions** instead
5. Run **VSIX Manager: Update extensions** anytime you want to check for updates

To *automatically* update, VSIX Manager wants you to use their accompanying [Cron Tasks](https://marketplace.visualstudio.com/items?itemName=zokugun.cron-tasks) extension ([Codeium version](https://open-vsx.org/extension/zokugun/cron-tasks)):

```json
{
  "cronTasks.tasks": [
    { "at": "0 12 * * *", "run": "vsix.update" }
  ]
}
```

One final note, though this is probably not necessary for the vast majority of people: Anywhere you see config paths start with `luau-lsp`, use `luduvo-lsp` instead. Other than that, you can use Luduvo LSP just as you would if it were Luau LSP.

### Via the LSP binary

If you install Luduvo LSP or point your editor's `binary.path` to the builds in the releases tab, Luduvo will be automatically entered as the default platform provided that you don't override it with `platform.type`. You can also select it explicitly with `platform.type = "luduvo"`, or use `luau-lsp analyze --platform=luduvo path/to/script.luau`. Otherwise, its just a drag and drop replacement. The other platforms (`roblox` and `standard`) still exist and will work with minor (but theoretically invisible) changes.

Finally, Luduvo's official global files use features only available under Luau's SolverV2 flag. If Luduvo LSP attempts to load official client/server definition files while `fflags.enableNewSolver` is false, the LSP reports an error and skips loading those files at all. If you set `platform.luduvo.definitions.globalPolicy` to `"definitionFilesOnly"`, Luduvo LSP won't cause any flag any issues.

For example, this is what I put in my `.zed/settings.json`:

```jsonc
{
  "file_types": {
    "Luau": [ // This is one way to get Luduvo LSP to run on Luduvo files...
      "**/*.client.lua",
      "**/*.server.lua",
      "**/scripts/*.lua"
    ]
  },
  "lsp": {
    "luau-lsp": {
      "settings": {
        "binary": {
          "path": "C:\\my\\path\\to\\luduvo-lsp.exe",
          "ignore_system_version": true
        },

        "fflags": {
          "enable_new_solver": true
        },

        "luau-lsp": {
          "analyzeLuaFiles": true, // ...and this is the other way. It's nested inside of here because these are override settings that get passed into luau-lsp directly instead of going through Zed's (slightly outdated) LSP config settings

          "platform": {
            "type": "luduvo",
            "luduvo": {
                // Put any Luduvo-specific settings here
            }
          },

          "sourcemap": {
            "enabled": false,
            "autogenerate": false
          },

          "diagnostics": {
            "workspace": true
          }
        }
      }
    }
  }
}
```

If you want to test if it works, see the example file at `examples/luduvo/test.luau`.

## Known issues

These won't affect 99% of users, but there's a few gatchas to be aware of when using Luduvo LSP (for now):

- Make sure `diagnostics.workspace` inside your editor is set to `false` if you're using Luduvo LSP inside of the Luduvo LSP's repo. There seems to be some issues with hangs and whatnot triggering editor's crash monitor and subsequently killing the server
- Avoid combining `fflags.enable_by_default: false` with `fflags.enable_new_solver: true` unless every required companion FFlag is explicitly enabled. Weird FFlag combinations can cause the luau anyalzer to crash, and it doesn't help that Luduvo LSP requires the `SolverV2` fflag to be enabled in most cases

If your settings look something like this:

```jsonc
"fflags": {
  "enable_by_default": true,
  "enable_new_solver": true,
  "sync": false
},
"luau-lsp": {
  "diagnostics": {
    "workspace": false
  }
}
```
Then you'll probable be fine

## Further Reading

- [Project Context](docs/project-context.md) covers the basics of how to use Luduvo LSP's Project Context and its helper commands
- [Configuration Reference](docs/configuration.md) covers every feature and anything else you need to know about configuring Luduvo LSP to your liking. Warning that this is a pretty long document.
- [Building Luduvo LSP](docs/building.md) has instructions for building Luduvo LSP from source and other development-related information
