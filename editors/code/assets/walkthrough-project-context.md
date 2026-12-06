# Project context

Enable `luduvo-lsp.platform.luduvo.context.enabled`, then run **Luduvo: Add Project to Context** and select the folder containing `project.json` and `world.ldv`.

Open a project script to use shared event-table schemas, handle suggestions, and hierarchy information. Use **Luduvo: Inspect Project Context** to check the selected project and capture history. **Luduvo: Choose Project Context** resolves files shared by multiple projects.

Automatic refresh is enabled by default after context is enabled. Save in Studio regularly. Saved-scene captures use the latest save or newer autosave, so edits still only in Studio memory may be missing. **Luduvo: Refresh Project Context** also offers a manual capture workflow.

The default refresh method tries the saved-scene reader first. Review `context.dumpMethod` to choose a method and `context.lazyRefresh` to control when refreshes run.

Luduvo's data directories are detected automatically. If your installation uses another location, configure `platform.luduvo.directories.roaming` and `platform.luduvo.directories.local` with folder paths.
