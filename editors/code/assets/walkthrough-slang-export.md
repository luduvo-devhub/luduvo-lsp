# Slang shader API

Luduvo allows for custom slang shader code using their dedicated Luduvo shader API. While Luduvo LSP does not come bundled with a Slang language server, it can be used to assist Slang's LSP by providing the code it needs to understand and lint Luduvo's shader API.

To enable, set `luduvo-lsp.platform.luduvo.slangExportPath` to a directory such as `./.luduvo/slang`. Add that directory to your Slang language server's search paths, and it will auto-update with the latest Luduvo content version at LSP startup.
