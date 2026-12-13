import { access, chmod, copyFile, mkdir } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath } from "node:url";

const extensionDirectory = path.dirname(fileURLToPath(import.meta.url));
const repositoryDirectory = path.resolve(extensionDirectory, "../..");
const executableName = process.platform === "win32" ? "luduvo-lsp.exe" : "luduvo-lsp";
const stagedName = process.platform === "win32" ? "server.exe" : "server";
const stagedPath = path.join(extensionDirectory, "bin", stagedName);
const defaultBuildPath = path.join(
  repositoryDirectory,
  "build",
  "luduvo",
  "local",
  executableName,
);
const configuredBuildPath = process.env.LUDUVO_LSP_SERVER_PATH;
const buildPath = configuredBuildPath
  ? path.resolve(configuredBuildPath)
  : defaultBuildPath;

async function exists(filePath) {
  try {
    await access(filePath);
    return true;
  } catch {
    return false;
  }
}

if (await exists(buildPath)) {
  await mkdir(path.dirname(stagedPath), { recursive: true });
  await copyFile(buildPath, stagedPath);
  if (process.platform !== "win32") {
    await chmod(stagedPath, 0o755);
  }
  console.log(`Staged language server: ${stagedPath}`);
} else if (configuredBuildPath) {
  console.error(`LUDUVO_LSP_SERVER_PATH does not exist: ${buildPath}`);
  process.exitCode = 1;
} else if (await exists(stagedPath)) {
  console.log(`Using already-staged language server: ${stagedPath}`);
} else if (process.env.LUDUVO_LSP_ALLOW_MISSING_SERVER === "1") {
  console.warn(
    "Skipping native server staging because LUDUVO_LSP_ALLOW_MISSING_SERVER=1.",
  );
} else {
  console.error(
    [
      "Cannot package the VS Code extension without a language server!",
      `Build with: cmake --build build/luduvo/local --target Luau.LanguageServer.CLI --parallel`,
      "Or set LUDUVO_LSP_SERVER_PATH to an existing luduvo-lsp executable.",
      `Expected default build output: ${defaultBuildPath}`,
    ].join("\n"),
  );
  process.exitCode = 1;
}
