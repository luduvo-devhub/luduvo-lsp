# Project context

Luduvo LSP's project context enables Luduvo LSP to give more useful autocomplete and typing options by using information extracted from your Luduvo project like your world hierarchy information, running scripts, registered handles, and more.

This is a summary of its main features. For a more in-depth explanation, see [docs/project-context.md](https://github.com/luduvo-devhub/luduvo-lsp/blob/main/docs/project-context.md).

Enable `luduvo-lsp.platform.luduvo.context.enabled`, then run **Luduvo: Add Project to Context** and select the folder containing `project.json` and `world.ldv`.

Open a project script to use shared event-table schemas, handle suggestions, and hierarchy information. Use **Luduvo: Inspect Project Context** to check the selected project and capture history. **Luduvo: Choose Project Context** resolves files shared by multiple projects.

By default, Luduvo LSP automatically refreshes context on its own when Project Context is enabled. When Luduvo LSP can't find Luduvo Studio's internal LSP to get context from memory (which can be disabled by setting `platform.features.categories["context.providers.studio-lsp"]` to `false`), Luduvo LSP inspects the latest save or newer autosave, so edits still only in Studio memory may be missing until you save in Studio. If you are finding Luduvo LSP not properly refreshing, **Luduvo: Refresh Project Context** starts manual dumps.

The default refresh method tries the saved-scene reader first. Review `context.dumpMethod` to change the preferred dumping method (with the options of `savedScene` (dumps from a dedicated dumper tool), `studio` (dumps by making a temporary copy of your game and running dumping commands), `ask` (allows you to choose which dump method to use) and `auto` (dumps from savedScene then tries studio after)) and `context.lazyRefresh` to control when how often autodump refreshes run.

Luduvo's data directories are detected automatically. If your installation uses another location, configure `platform.luduvo.directories.roaming` and `platform.luduvo.directories.local` with folder paths.
