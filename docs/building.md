# Developer Info

[Back to the README](../README.md)

## Building Luduvo LSP

Install CMake, Ninja, and a C++ compiler. Windows CI uses MSVC with Ninja,
Linux uses GCC, and macOS uses Apple Clang. MinGW GCC works on Windows too.
Run these commands from the repository root. For MSVC, run them from an x64
[Developer PowerShell or Developer Command Prompt](https://learn.microsoft.com/en-us/visualstudio/ide/reference/command-prompt-powershell)
with the Visual Studio C++ build tools installed.

```sh
git submodule update --init --recursive
cmake -S . -B build/luduvo/local -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/luduvo/local --target Luau.LanguageServer.CLI Luau.LanguageServer.Test --parallel
```

Use a fresh build directory when switching compilers. On Linux, set
`-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` at configure time if
you want Clang. For a universal macOS build like the release, add
`'-DCMAKE_OSX_ARCHITECTURES=x86_64;arm64'` when configuring.

You can also generate a Visual Studio solution on Windows. Choose the generator
listed by `cmake --help` for your installed version. With a
[multi-config generator](https://cmake.org/cmake/help/latest/manual/cmake-buildsystem.7.html#build-configurations),
select `Release` at build time. For example, with Visual Studio 2022:

```powershell
cmake -S . -B build/luduvo/visual-studio -G "Visual Studio 17 2022" -A x64
cmake --build build/luduvo/visual-studio --config Release --target Luau.LanguageServer.CLI Luau.LanguageServer.Test --parallel
```

The CLI executable is `luduvo-lsp.exe` on Windows and `luduvo-lsp` on Linux
and macOS. Ninja puts it directly in the build directory. The Visual Studio
generator puts it in a configuration subdirectory such as `Release/`.

On Windows, configuring `-DLSP_KILL_BEFORE_LINK=ON` stops any processes using
the CLI executable at that build output path before relinking. For a quick
unoptimized build with GCC or `clang++`, configure with
`-DCMAKE_CXX_FLAGS_RELEASE="-O0 -DNDEBUG"`. The equivalent MSVC flags are
`-DCMAKE_CXX_FLAGS_RELEASE="/Od /DNDEBUG"`.

On final note that pertains to crash reporting: You have to provide your own Sentry DSN now. Alongside `LSP_BUILD_WITH_SENTRY=ON`, you also need `LSP_SENTRY_DSN` and a URL to your own Sentry project. Runtime reporting still also requires the user to explicitly enable `luduvo-lsp.server.crashReporting.enabled` or pass `lsp --enable-crash-reporting` in the CLI.

## Building the VS Code extension

Use Node.js 22, which matches the release workflow. From the repository root, run:

```sh
cd editors/code
npm ci
npm run compile
```

This checks the TypeScript and builds the extension into `editors/code/dist/`.
To test in a VS Code Extension Development Host, run `code --extensionDevelopmentPath="$PWD"` from `editors/code` and set `luduvo-lsp.server.path` to the absolute path of the native executable you built above.

### Package a VSIX with the server

Build the native `Luau.LanguageServer.CLI` target for the intended platform.
VSIX packaging automatically stages `build/luduvo/local/luduvo-lsp[.exe]` as
`editors/code/bin/server[.exe]`. For a different build path, set
`LUDUVO_LSP_SERVER_PATH` to the executable before packaging. Packaging fails
with build instructions if it cannot find a built or already-staged server.

Then run the packaging command from `editors/code`:

```sh
npm exec -- vsce package --target win32-x64 --out ../../luduvo-lsp-win32-x64.vsix
```

Use the VS Code target that matches your native executable, such as `linux-x64`
or `darwin-arm64`. In VS Code, run **Extensions: Install from VSIX** and select
the resulting file.

## Generating Luduvo LSP's API docs

To generate the API docs that Luduvo LSP uses during building, `dumpLuduvoApi.py` combines three sources into a single `luduvo-api.json` file:

| Source | What it supplies | Options |
| --- | --- | --- |
| Luau declaration files | API symbols, types, and declaration comments | By default, read the active installation's `defs/`. Use `--content-manifest-url` to read official downloadable declarations or `--server-definitions`, `--client-definitions`, and `--plugin-definitions` to supply specific files. |
| Luduvo website | Reference descriptions and metadata, including examples where available | The dumper reads the website's search index by default. `--source` accepts a local or remote search index. `--no-docs` skips the website. |
| Studio's embedded docs | Descriptions and examples that are still missing | `--studio-docs` extracts `apidocs/` from the Windows editor. Use `--editor-binary <path>` with it to select an executable, or use `--mcp-docs <archive.zip>` to read an existing archive. |

When `--studio-docs` is enabled, the dumper uses the installed Windows editor by default. With `--content-manifest-url`, or when running outside Windows, it downloads the stable Windows bundle. The [Luduvo API reference](https://docs.luduvo.com/reference/) supplies web documentation.

`--generate` writes the server, client, and available plugin declarations, hover docs, and resource catalog alongside the API catalog. Use `--output-dir` to write the snapshot to a separate directory.

Luduvo LSP can discover declarations in your project's directory and Studio's data directory. Unless you configure a custom data directory, it checks the platform default (`%APPDATA%\Luduvo\Client` on Windows, `~/Library/Application Support/Luduvo/Client` on macOS, and `$XDG_DATA_HOME/Luduvo/Client` (or `~/.local/share/Luduvo/Client`) on Linux)

To refresh the bundled declarations, API catalog, and hover docs from the website, run:

```sh
python scripts/luduvo/dumpLuduvoApi.py --generate
```

To refresh only the bundled declarations, run:

```sh
python scripts/luduvo/dumpLuduvoTypes.py
```

The type dumper copies server, client, and Studio plugin declarations by default when available. Repeat `--surface` to choose specific snapshots, for example `--surface server --surface client`.

Release snapshots live in `api-docs/<script-api-level>/`. Each folder can contain
the declaration files, `luduvo-api.json`, `documentation.luduvo.json`, and the resource
catalog. The generator reads the level from the server and client declarations
and refreshes that folder. `api-docs/54/` comes from Luduvo LSP `1.71.3L-alpha`.
To import an additional archived hover catalog, repeat `--pinned-docs LEVEL=FILE_OR_URL`
with `--generate`.

CMake embeds the archived declarations and hover catalogs. For declarations, project
and Studio files take priority over the bundled snapshot. For provenance, generated
catalogs include `documentation_sources` for fields with a known source. Enable
`"documentation.sources": { "ui": true }` under `reporting.categories` to see those sources in hover and
completion documentation.
See [workspace feature flags](configuration.md#workspace-feature-flags) for catalog selection.

See the [API inventory](../README.md#luduvo-definitions) for the bundled snapshot counts.
