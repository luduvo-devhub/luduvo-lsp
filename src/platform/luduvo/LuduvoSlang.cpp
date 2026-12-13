#include "Platform/luduvo/LuduvoSlang.hpp"

#include "LSP/AtomicFile.hpp"
#include "LSP/Logs.hpp"
#include "LSP/Utils.hpp"
#include "Platform/luduvo/LuduvoDefinitionResolver.hpp"
#include "Platform/luduvo/LuduvoNotifications.hpp"

#include <filesystem>
#include <stdexcept>

static void exportSlangSources(const ClientLuduvoConfiguration& config, const std::filesystem::path& outputDirectory)
{
    std::string error;
    const auto content = resolveActiveLuduvoContent(config, &error);
    if (!content)
        throw std::runtime_error(error);

    const auto source = std::filesystem::u8path(content->versionRoot) / "shaders" / "src";
    const auto destination = std::filesystem::weakly_canonical(outputDirectory);
    const Uri installed = Uri::file(std::filesystem::canonical(std::filesystem::u8path(content->contentRoot)).generic_u8string());
    const Uri exported = Uri::file(destination.generic_u8string());
    if (installed.isAncestorOf(exported) || exported.isAncestorOf(installed))
        throw std::runtime_error("export directory overlaps the installed Luduvo content");

    const auto entryPoint = source / "luduvo.slang";
    if (!std::filesystem::is_regular_file(entryPoint))
        throw std::runtime_error("could not find " + entryPoint.generic_u8string());

    bool changed = false;
    const auto exportFile = [&](const std::filesystem::path& file, bool force)
    {
        const auto output = destination / file.lexically_relative(source);
        const auto parent = std::filesystem::weakly_canonical(output.parent_path());
        if (!exported.isAncestorOf(Uri::file(parent.generic_u8string())))
            throw std::runtime_error("export path leaves the destination directory: " + output.generic_u8string());
        const auto inputPath = file.generic_u8string();
        const auto bytes = readSharedFile(inputPath, &error);
        if (!bytes)
            throw std::runtime_error("could not read " + inputPath + ": " + error);
        const auto outputPath = output.generic_u8string();
        if (force || readSharedFile(outputPath) != bytes)
        {
            if (!writeFileAtomically(outputPath, *bytes, &error))
                throw std::runtime_error(error);
            changed = true;
        }
    };
    for (const auto& entry : std::filesystem::recursive_directory_iterator(source))
        if (entry.path() != entryPoint && std::filesystem::is_regular_file(entry.symlink_status()))
            exportFile(entry.path(), false);
    exportFile(entryPoint, changed);
    if (changed)
        logging::write(logging::Level::Info, "slang.export", "Exported Luduvo Slang API from content " + content->version + " to " + destination.generic_u8string());
}

std::future<void> luduvo::startSlangExport(const ClientPlatformConfiguration& config, const Uri& workspace, Client* client)
{
    if (config.type != LSPPlatformConfig::Luduvo || config.luduvo.slangExportPath.empty() || !config.featureEnabled("luduvo.slang.export"))
        return {};
    const auto reportFailure = [sender = NotificationSender(client, config.luduvo.notifications, config.features)](const std::string& reason)
    {
        sender.showBackground("slang.export.failed", lsp::MessageType::Warning, "Could not export the Luduvo Slang API. " + reason);
    };
    auto output = std::filesystem::u8path(resolvePath(config.luduvo.slangExportPath));
    if (output.is_relative() && workspace.scheme == "file")
        output = std::filesystem::u8path(workspace.fsPath()) / output;
    if (!output.is_absolute())
    {
        reportFailure("The export path must be absolute when no local workspace folder is open.");
        return {};
    }
    try
    {
        return std::async(std::launch::async,
            [settings = config.luduvo, output = std::move(output), reportFailure]
            {
                try
                {
                    exportSlangSources(settings, output);
                }
                catch (const std::exception& error)
                {
                    reportFailure(error.what());
                }
            });
    }
    catch (const std::system_error& error)
    {
        reportFailure(error.what());
        return {};
    }
}

