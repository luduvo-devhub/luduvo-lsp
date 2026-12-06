# Platform

Choose the platform through `luduvo-lsp.platform.type`.

## Luduvo (default)

Loads Luduvo's client and server declarations and documentation. Enable project context to add project-aware suggestions for scripts and instances.

Luduvo scripts use string paths with `require`, such as `require("../library")`.

## Standard

Loads Luau's built-in globals. Additional declaration files can describe your own APIs. Module paths follow Luau's require-by-string semantics.

## Roblox

Loads Roblox declarations and supports instance-based requires. Sourcemaps map filesystem paths to the Roblox DataModel.
