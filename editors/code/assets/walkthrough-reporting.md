# Logs and debugging

Open **View > Output** with **Ctrl+Shift+U** and choose **Luduvo Language Server** from the dropdown.

The `luduvo-lsp.reporting.default` setting controls operational reporting. Set its `logs` field to `Debug` or `Verbose` for troubleshooting. Set `ui` to `true` to include context provenance and capture information in tooltips.

Use `luduvo-lsp.reporting.categories` to narrow reporting to a category such as `bindings`, `context`, or `helper`. Child categories inherit their parent's settings.

To see the full list of available settings to , see [docs/configuration.md](https://github.com/luduvo-devhub/luduvo-lsp/blob/main/docs/configuration.md#logs).
