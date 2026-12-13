# Editor preferences

Luduvo LSP supports a wide range of editor preferences for configuring many things about LSP operation. This is a cherrypicked summary of the large number of the available settings. To see the full list of available settings, see [docs/configuration.md](https://github.com/luduvo-devhub/luduvo-lsp/blob/main/docs/configuration.md).

Luduvo declarations follow the project's script API level. Files ending in `.server.lua` or `.server.luau` use server declarations, files ending in `.client.lua` or `.client.luau` use client declarations, and Studio plugin entrypoints such as `plugins/build/init.lua` get plugin types alongside the server API. The plugin environment also recognizes `.plugin.lua`, `.plugin.luau`, `.plugins.lua`, and `.plugins.luau` despite those file extensions not being detected by Luduvo currently.

Use `platform.luduvo.definitions.environments` to change these suffixes, add an environment, or specify an optional declaration file. Choose `platform.luduvo.definitions.defaultEnvironment` for other scripts.

Use `platform.luduvo.diagnostics.default` and `platform.luduvo.diagnostics.categories` to control Luduvo diagnostic severities.

Resource completion supplies names such as components, prefabs, and built-in object kinds. Project sources add context-dependent suggestions. Custom `resources.sources`, `resources.groups`, and `bindings` extend those suggestions for your own APIs. For more details, see [docs/configuration.md](https://github.com/luduvo-devhub/luduvo-lsp/blob/main/docs/configuration.md#bindings).

Choose the content and ordering of tooltips hovers through `platform.luduvo.hover.sections`. The only tooltip section currently disabled by default is `example`, which provides example code snippets from the website API. Enable it by adding `example` to the `sections` array.

Use `platform.luduvo.notifications` to enable or suppress individual notifications or categories based on the IDs given at the bottom of each notification message.
