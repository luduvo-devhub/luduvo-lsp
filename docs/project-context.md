# Project context

Luduvo LSP has a helper process that captures project context from world dumps and watches Luduvo Studio's command log. If you want to try it out, set `platform.luduvo.context.enabled` to `true` and restart the LSP.

When Context is enabled, the LSP starts a helper that dumps your project's metadata into a shared local database that (by default) gets injected into Luduvo's install directory. These dumps mostly contain things that the editor could use for better linting and autocomplete like an instance's script attachments, all the scripts being used in your project, and the project's world hierarchy.

To get this data, the LSP finds either the normal `world.ldv` save or the backups/autosaves of a project at `.backups/world.000001.ldv` or `world.ldv.autosave` (whichever is newer), then dumps them either by running `ldv-dump --json` on the selected world or by copying the project to a temporary directory and running `world.dump` via LuduvoEditor's `--exec` (if autodump is enabled). Depending on your config, the LSP will do this automatically, or ask you to do it manually by running some commands in your command prompt or Luduvo command line respectively. Saved-scene providers reflect the chosen save or autosave. The [live Studio provider](configuration.md#workspace-feature-flags) can supplement those snapshots while Studio is open.

## Refresh and freshness

A capture reflects the selected save/autosave, not necessarily the latest changes in Studio memory. The tracking and update notifications explain this limitation; update notifications identify the source and its age. If you have made unsaved changes since then, save in Studio or choose **Redump manually** and run the provided project-specific command in your existing Studio session.

`file.save` and world-changing commands mark tracked context stale. `context.lazyRefresh` defaults to `false`, so `context.autoDump` refreshes in the background as soon as context becomes stale. Refresh requests are coalesced per project across LSP clients. Set `lazyRefresh` to `true` to schedule refresh when analysis next requests project context. Requests return immediately using available typing; world-dependent features fall back while context is stale. Script-derived schemas continue updating independently of world dumps.

`context inspect` shows world-capture and schema-index ages, export timestamps, and the selected save/autosave path and modification time. Capture age and source age are separate. External/manual dumps with no recorded source retain unknown provenance as JSON `null`.


## Manage projects

Project context also connects scripts to the shared event-table and handle schemas described in [Project schemas](#project-schemas-and-portable-types). You can inspect project contexts, reselect context for a script, and refresh stale captures. Code actions on `game.World` and `self` offer these operations when context is stale or unresolved. Standard editor notifications report context changes according to your notification settings. Commands for context inspection and management are available via the VSCode extension as the following:

- `Luduvo: Add Project to Context`, which adds or reindexes a Luduvo project selected from a folder picker
- `Luduvo: Inspect Project Context`, which inspects the currently opened script when one is available and otherwise shows the complete stored project catalog
- `Luduvo: Choose Project Context`, which lets you select a different project context if the LSP gets it wrong
- `Luduvo: Refresh Project Context`, which starts an automatic dump when `context.autoDump` is enabled and otherwise generates the manual `world.dump` command
- `Luduvo: Reset Project Context Choice`, which resets the current project context choice
- `Luduvo: Show Project Context Status`, which shows helper health, refresh settings, registered LSP clients, and cleanup counts
- `Luduvo: Remove Generated Type Dependencies`, which removes Luduvo LSP's generated type file from the project as well as cleans up other any references to it in the project's code (depending on which option(s) you choose)

### Command line

If you don't have VSCode installed, Luduvo LSP's CLI also got extended (which a lot more effort went into):

```text
luduvo-lsp context parse <world-dump.txt> [--format text|json] [--output <path>]
luduvo-lsp context inspect [--format text|json] [--output <path>]
luduvo-lsp context inspect <dump|project|script> <path> [--format text|json] [--output <path>]
luduvo-lsp context inspect project <stored-project-name>
luduvo-lsp context inspect project <--project NAME|--project-id ID|--project-directory DIRECTORY>
luduvo-lsp context inspect instance <--node-id ID|--instance-id ID|--name NAME> [project selector] [--section <name>]
luduvo-lsp context update <project|dump> <path> [--project <name>] [--project-directory <path>]
luduvo-lsp context clean [client|project|snapshot] [selectors...] [--all]
luduvo-lsp context forget [project|script] [selectors...] [--all] [--yes]
luduvo-lsp context run [--commands-log <path>] [--state-directory <directory>] [--poll-interval <milliseconds>] [--idle-timeout <seconds>]
luduvo-lsp context status [--state-directory <directory>] [--format text|json] [--output <path>]
luduvo-lsp context stop [--state-directory <directory>]
```

Commands that can access a project database also can accept your LSP config via `--settings <path>`, like with other LSP command from upstream (namely `luduvo-lsp analyze`). If you share other arguments that may conflict with the information in `--settings`, said arguments will take precedence.

`run` starts the context helper and watches `--commands-log`, using the operating-system default location when omitted. It imports project-associated dumps into `--state-directory` and checks client registrations every `--poll-interval` milliseconds. If no live LSP registrations remain for `--idle-timeout` seconds, it exits.

On Windows, Linux, and macOS, the helper can read live handle names when it matches a tracked project to a Studio process listening on its configured Language Server Port. It reads Studio's saved preference and falls back to port 6009 when the setting is missing or invalid. On Linux, it checks `$XDG_CONFIG_HOME/Luduvo/Luduvo Studio.conf` (normally under `~/.config`). On macOS, it reads `editor.lsp_port` from `com.luduvo-dev.Luduvo Studio` in MacOS' preferences folder. Open the project from Studio to record the project path in the command log.

`stop` also stops the context helper but without any of the autmoated checks

`parse` parses a dump and turns it into a snapshot of some kind (depends on what you specify). Note that merely pasring a project does not add it to the project database. Use `update` for that.

`inspect` gives information about the thing that you provide it as an input in some way (depends on what you specify). It can be:
  - all projects (if nothing other than `inspect` is provided), which reports surfscenlevel information about all stored projects including indexed scripts, captured instances, freshness, and named cleanup candidates.
- a project (via its directory, `project.json`, project name, or project ID), which reports all of its assets, its asset types, autorun scripts, attached scripts, and relavent cleanup information if files are missing and whatnot
- a script path, which reports every known project containing that script, how it was found to be apart of said project, its selected and active context, freshness, snapshot metadata, and attached world instances. Script inspection reads the shared catalog from `--state-directory` or the default helper project state directory decided by the config file or your OSes' default.
- a tracked instance's name or ID, which returns information about all tracked projects that the instance could belong to. It will do nothing if the instance's name or ID doesn't belong to a project inside of the LSP's project database. If found, it reports its basic information, its hierarchy, attached scripts, and more.
- a dump, which it reports instance, instance hierarchy, and script counts.

Both `parse` and `inspect` can display its output in a human-readable format or JSON via `--format`, then output it to some path via `--output`

`update` reindexes the project database, either by reindexing project scripts or checking for a dump to import, then reports the resulting catalog if anything changed. If the project dir given to update isn't already in the database, it will add it

`status` gives operational information about the helper, including its process, state and catalog paths, catalog generation, active Studio project, registered LSP clients, and cleanup candidate counts. Use argument-free `inspect` for the stored projects and the full cleanup-candidate list.

`clean` deletes anything that you tell it to provided that the helper has proven that its stale or otherwise invalid, such as dead client registrations deleted projects, etc. You can just clean everything all at once with `clean --all`, or clean only specific categories with `clean <category> --all`.

`forget` is like `clean`, but removes anything regardless of if the LSP thinks its stale or not. You will need a confirmation unless `--yes` is in the prompt, and it only accepts projects and scripts instead of everythig that `clean` takes in. Otherwise, its command structure is identical

Neither `clean` nor `forget` will actually delete any of your Luduvo projects/source files. It only delete's the LSP context

## Project schemas and portable types

With project context enabled, Luduvo LSP gains context for all the entities, scripts, and general world hierarchy for any given project. This enables Luduvo LSP to provide some features that have never been possible before:

### Cross-script EventTable context (API 54 and earlier)

Luduvo releases 55–57 still use script API 54. Script API 58 replaces EventTable with Net.

Known `game.EventTable("Name")` calls can now extend the regular `EventTable` with named, typed columns that are shared across all scripts in the same project. The exception to this is if the event table name/fields are dynamic (set with a variable) or are defined multiple times in different ways in the same project (via an if statement or something similar). The LSP will do its best to infer the schema from the known event tables and combine unclear types with unions where it can, but a lot of times in those scenarios, the LSP falls back to regular `[string]: any` event table indexing.

Another thing to note is that the LSP is still a Luau type analyzer at the end of the day, so the LSP is still privy to all the same drawbacks and shortcomings that Luau's own type solver has. For example, explicitly typing any variable with the old broad `: EventTable` annotation also widens away any specialized fields the LSP adds. If you try to access an eventColumn field with a variable and assign it to a typed variable/field, you will get a type error even if it would work in any other situation. Trying to keep type checking for a specific eventTable if its passed in as an argument (e.g. `eventTable.OnServerEvent/OnClientEvent(table: EventTable)`) is nigh impossible. To help soften this blow, Luduvo LSP bundles event tables with 2 new type functions that you can use to help yourself out: `Events<name>` (AKA `EventTableFor<name, EventTable, EventColumn>`) and `EventKeys<name>` (AKA `EventTableKeys<name>`).

`Events<name>` exposes the types the LSP uses for its own type checking for EventTables to Luau so that you can explicitly tell luau what a specific variable is suppoed to type. `name` is the name of the event table as a string literal.

`EventTableKeys<name>` provides a union of all the known event column type values inside Luduvo LSP. If the event table keys you are asking for are dynamic or otherwise incomplete/unknown, schemas fall back to `string`. If the EventTable fields are empty, it'll instead return `never` (because it'll never have any custom keys). `name` is the name of the event table as a string literal.

Both `Events<name>` and `EventKeys<name>` are automatically generated and maintained by the LSP for as long as the event table is actually registered somewhere in your codebase. To activate exporting of these types, all you have to do is find them in your autocomplete suggestions and then Luduvo LSP will automatically make the alias, create the export, and link it to your script via a require and some autogenerated type aliases that get added to the top of your script. If you get rid of all references to the event table types and delete the LSP type require, the LSP will stop exporting/maintaining the types file it generated for you.

For example, if you wanted to use the custom types for an event table named `Chat`, this is what the LSP generates for it:

```luau
-- Generated by Luduvo LSP
local LSP = require("./types/ProjectTypes")
type Events<Name> = LSP.EventTableFor<Name, EventTable, EventColumn>
type EventKeys<Name> = LSP.EventTableKeys<Name>

-- Your stuff
local events: Events<"Chat"> = game.EventTable("Chat")
local keys: EventKeys<"Chat"> = "some valid event column key (or error)"
local value: number = events[keys][1]
```

### Cross-script handle completion

While `world.dump` dumps a lot of things, handle names are not one of them. To make things worse, the bundled Luduvo world dumper is broken and also omits handle information. However, Luduvo LSP does the next best thing and exposes handle names that you've read/referenced in your script (`handles.Testing`, `handles["Testing"]`, and indirect handle reads through variable assignements like `local h = handles ; local h2 = h.Testing`) and suggests them in scripts attached to the same instance.

To get around Luau's type inference limitations, handles come with a new `ScriptHandle` type (AKA `HandlesFor<scriptPath, typeof(handles)>`) that exports the shared handle type for a given script path. As with all Luduvo LSP types, the LSP will automatically update the types file with the context it gains from after you add it to your script. To use it, all you need to do is select the `ScriptHandle` type from inside autocomplete and Luduvo LSP will automatically set everything up for you.

For example, if you wanted to typecheck a script handle, this is what the LSP generates for it:

```luau
-- Generated by Luduvo LSP
local LSP = require("./types/ProjectTypes")
type ScriptHandles = LSP.HandlesFor<"scripts/menu.server.luau", typeof(handles)>

-- Your stuff
local shared: ScriptHandles = handles
```

## Custom components

On script API 58+, the `component` project source indexes named `World.DefineComponent` declarations. For example, `World.DefineComponent("AmmoData", { Count = 30 })` gives the LSP a component named `AmmoData` with a numeric `Count` field. The built-in `query-component` group suggests `Component.AmmoData` in `World.Query`, where the component handle carries the inferred field type into Luau's query and column generics. The `spawn-component` group supplies initializer keys in `World.Spawn` and `Prefabs.Spawn`. Those initializers use the same field types, so `Count = "full"` produces a type error.

### Reads from arbitrary entities

For `entity.AmmoData` or `entity["AmmoData"]`, the LSP suggests the indexed component name and deliberately suppresses Luau's unknown-property diagnostic for that name. Luau still uses its base declarations to type the read, so a type mismatch such as `local count: string = entity.ComponentName.FieldThatsObiouslyNotAString` goes essentially unreported.

To keep Luau's unknown-property diagnostic, set `schema.components.entityAccess` to `false` under `platform.features.categories` in the LSP settings:

```json
{
  "platform": {
    "features": {
      "categories": {
        "schema.components.entityAccess": false
      }
    }
  }
}
```

[Back to the README](../README.md)
