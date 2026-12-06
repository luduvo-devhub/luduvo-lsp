# Editor preferences

Luduvo declarations load automatically. Files ending in `.server.lua` or `.server.luau` use server declarations. Files ending in `.client.lua` or `.client.luau` use client declarations. Choose `platform.luduvo.definitions.defaultScriptSide` for other filenames.

Use `platform.luduvo.diagnostics.default` and `platform.luduvo.diagnostics.categories` to control Luduvo diagnostic severities.

Resource completion supplies names such as components, prefabs, and built-in object kinds. Project sources add context-dependent suggestions. Custom `resources.sources`, `resources.groups`, and `bindings` extend those suggestions for your APIs.

Choose the content and ordering of tooltips through `platform.luduvo.hover.sections`. The `notes` and `example` sections provide additional reference material.

Use `platform.luduvo.notifications` to control individual notifications or categories. An Info or Verbose reporting level controls log output separately.
