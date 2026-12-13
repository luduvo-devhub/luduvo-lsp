#include "Platform/luduvo/LuduvoDefinitionResolver.hpp"

#include "LSP/Utils.hpp"
#include "LuauFileUtils.hpp"
#include "Platform/luduvo/context/LuduvoContextStore.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <filesystem>

static std::string joinPath(std::string_view left, std::string_view right)
{
    return Luau::FileUtils::joinPaths(std::string(left), std::string(right));
}

#ifndef __APPLE__
static std::optional<std::string> environmentVariable(const char* name)
{
    if (const char* value = std::getenv(name); value && *value)
        return value;
    return std::nullopt;
}
#endif

std::optional<std::string> getDefaultLuduvoDataDirectory()
{
#ifdef _WIN32
    if (auto appData = environmentVariable("APPDATA"))
        return joinPath(joinPath(*appData, "Luduvo"), "Client");
#elif defined(__APPLE__)
    if (auto home = getHomeDirectory())
        return joinPath(joinPath(joinPath(*home, "Library"), "Application Support/Luduvo"), "Client");
#else
    std::optional<std::string> dataHome = environmentVariable("XDG_DATA_HOME");
    if (!dataHome)
    {
        if (auto home = getHomeDirectory())
            dataHome = joinPath(*home, ".local/share");
    }
    if (dataHome)
        return joinPath(joinPath(*dataHome, "Luduvo"), "Client");
#endif
    return std::nullopt;
}

static bool isSafeVersionName(std::string_view version)
{
    if (version.empty() || version == "." || version == "..")
        return false;

    return std::all_of(version.begin(), version.end(),
        [](unsigned char character)
        {
            return std::isalnum(character) || character == '.' || character == '_' || character == '-';
        });
}

std::optional<LuduvoActiveContent> resolveActiveLuduvoContent(const ClientLuduvoConfiguration& configuration, std::string* error)
{
    auto fail = [error](std::string message) -> std::optional<LuduvoActiveContent>
    {
        if (error)
            *error = std::move(message);
        return std::nullopt;
    };

    std::optional<std::string> dataDirectory;
    if (!configuration.directories.roaming.empty())
        dataDirectory = joinPath(resolvePath(configuration.directories.roaming), "Client");
    else if (!configuration.dataDirectory.empty())
        dataDirectory = resolvePath(configuration.dataDirectory);
    else
        dataDirectory = getDefaultLuduvoDataDirectory();

    if (!dataDirectory)
        return fail("could not determine Luduvo's data directory");

    const std::string contentRoot = joinPath(*dataDirectory, "content");
    const std::string currentPath = joinPath(contentRoot, "current");
    auto current = Luau::FileUtils::readFile(currentPath);
    if (!current)
        return fail("could not read " + currentPath);

    trim(*current);
    if (!isSafeVersionName(*current))
        return fail("invalid content version " + *current);

    return LuduvoActiveContent{contentRoot, joinPath(joinPath(contentRoot, "versions"), *current), *current};
}

std::optional<Uri> findLuduvoProjectRoot(const Uri& location)
{
    if (location.scheme != "file")
        return std::nullopt;
    for (auto candidate = std::optional{location}; candidate; candidate = candidate->parent())
        if (candidate->resolvePath("project.json").isFile() || candidate->resolvePath("world.ldv").isFile())
            return candidate;
    return std::nullopt;
}

static LuduvoDefinitionCandidate readCandidate(std::string label, const std::string& path)
{
    LuduvoDefinitionCandidate candidate{std::move(label), Uri::file(path)};
    candidate.source = Luau::FileUtils::readFile(path);
    if (!candidate.source)
        candidate.error = "could not read " + path;
    return candidate;
}

std::optional<uint32_t> findSavedLuduvoApiLevel(const ClientLuduvoConfiguration& configuration, const std::string& projectDirectory)
{
    const luduvo::ContextStore store(luduvo::defaultContextStateDirectory(configuration.directories.local, configuration.directories.context));
    const auto catalog = store.load();
    if (!catalog)
        return std::nullopt;
    const auto directory = luduvo::normalizeContextPath(projectDirectory);
    for (const auto& [id, project] : catalog->projects)
    {
        if (project.directory != directory)
            continue;
        if (const auto current = store.loadWorld(id); current && current->scriptApiLevel)
            return current->scriptApiLevel;
        if (const auto previous = store.loadAlternateWorld(project); previous && previous->scriptApiLevel)
            return previous->scriptApiLevel;
    }
    return std::nullopt;
}

static std::optional<uint32_t> definitionApiLevel(std::string_view source)
{
    const auto header = source.substr(0, source.find('\n'));
    constexpr std::string_view legacy = "-- Luduvo script API definitions (";
    constexpr std::string_view modern = "-- Luduvo level ";
    if (header.substr(0, legacy.size()) == legacy)
        return 0; // Legacy files name the family but do not declare a numeric level.
    if (header.substr(0, modern.size()) != modern)
        return std::nullopt;

    uint32_t level = 0;
    const auto end = header.data() + header.size();
    const auto parsed = std::from_chars(header.data() + modern.size(), end, level);
    constexpr std::string_view suffix = " script API definitions (";
    if (parsed.ec != std::errc{} || luduvoApiProfileFor(level).family != LuduvoDefinitionFamily::Modern ||
        std::string_view(parsed.ptr, size_t(end - parsed.ptr)).substr(0, suffix.size()) != suffix)
        return std::nullopt;
    return level;
}

static bool matchesApiLevel(std::string_view source, uint32_t apiLevel)
{
    if (apiLevel == 0)
        return true;
    const auto declared = definitionApiLevel(source);
    if (!declared)
        return false;
    return luduvoApiProfileFor(apiLevel).family == LuduvoDefinitionFamily::Legacy ? *declared == 0 : *declared != 0 && *declared <= apiLevel;
}

static void appendInstalledCandidates(std::vector<LuduvoDefinitionCandidate>& candidates, LuduvoDefinitionKind kind,
    const ClientLuduvoConfiguration& configuration, uint32_t apiLevel)
{
    std::string error;
    auto content = resolveActiveLuduvoContent(configuration, &error);
    if (!content)
    {
        candidates.push_back({"installed Luduvo definitions", std::nullopt, std::nullopt, std::move(error), true});
        return;
    }

    const char* file = kind == LuduvoDefinitionKind::Server ? "luduvo.d.luau" : "luduvo.client.d.luau";
    const auto firstInstalled = candidates.size();
    std::vector<std::string_view> directories{"defs"};
    if (luduvoApiProfileFor(apiLevel).family == LuduvoDefinitionFamily::Legacy)
        directories.insert(directories.begin(), "defs-legacy");
    for (const auto& directory : directories)
    {
        auto candidate = readCandidate("installed Luduvo definitions", joinPath(joinPath(content->versionRoot, directory), file));
        if (apiLevel == 0 || (candidate.source && matchesApiLevel(*candidate.source, apiLevel)))
        {
            candidate.notifyOnFailure = true;
            candidates.push_back(std::move(candidate));
        }
    }
    if (candidates.size() == firstInstalled)
        candidates.push_back({"installed Luduvo definitions", std::nullopt, std::nullopt,
            "no matching script API declarations in Luduvo content " + content->version, true});
}

std::vector<LuduvoDefinitionCandidate> resolveLuduvoDefinitionCandidates(
    LuduvoDefinitionKind kind, const ClientLuduvoConfiguration& configuration, std::string_view embeddedDefinitions,
    uint32_t apiLevel, std::string_view projectDirectory, std::string_view workspaceDirectory)
{
    std::vector<LuduvoDefinitionCandidate> candidates;
    auto overridePath = resolvePath(
        kind == LuduvoDefinitionKind::Server ? configuration.definitions.serverOverride : configuration.definitions.clientOverride);
    const auto environment = configuration.definitions.environments.find(kind == LuduvoDefinitionKind::Server ? "server" : "client");
    if (environment != configuration.definitions.environments.end() && !environment->second.file.empty())
    {
        const auto base = workspaceDirectory.empty() ? projectDirectory : workspaceDirectory;
        const auto file = std::filesystem::u8path(base) / std::filesystem::u8path(resolvePath(environment->second.file));
        overridePath = file.lexically_normal().generic_u8string();
    }
    if (!overridePath.empty())
    {
        auto candidate = readCandidate("configured Luduvo definitions", overridePath);
        candidate.notifyOnFailure = true;
        candidates.push_back(std::move(candidate));
    }

    const auto firstAutomatic = candidates.size();
    if (!projectDirectory.empty())
    {
        const std::string_view file = kind == LuduvoDefinitionKind::Server ? "luduvo.d.luau" : "luduvo.client.d.luau";
        auto project = readCandidate("project Luduvo definitions", joinPath(projectDirectory, file));
        if (project.source && matchesApiLevel(*project.source, apiLevel))
        {
            project.notifyOnFailure = true;
            candidates.push_back(std::move(project));
        }
    }

    appendInstalledCandidates(candidates, kind, configuration, apiLevel);
    if (luduvoApiProfileFor(apiLevel).family == LuduvoDefinitionFamily::Modern)
    {
        const auto levelOf = [](const LuduvoDefinitionCandidate& candidate)
        {
            return candidate.source ? definitionApiLevel(*candidate.source).value_or(0) : 0;
        };
        std::stable_sort(candidates.begin() + firstAutomatic, candidates.end(),
            [&](const auto& left, const auto& right)
            {
                return levelOf(left) > levelOf(right);
            });
        for (auto entry = candidates.begin() + firstAutomatic; entry != candidates.end(); ++entry)
            if (const auto level = levelOf(*entry); level && level != apiLevel)
                entry->label += " (script API " + std::to_string(level) + " fallback for " + std::to_string(apiLevel) + ")";
    }
    if (!embeddedDefinitions.empty() && matchesApiLevel(embeddedDefinitions, apiLevel))
        candidates.push_back({"embedded Luduvo definitions", std::nullopt, std::string(embeddedDefinitions), std::nullopt});
    return candidates;
}

std::vector<LuduvoDefinitionCandidate> resolveLuduvoPluginDefinitionCandidates(
    const ClientLuduvoConfiguration& configuration, std::string_view embeddedDefinitions,
    uint32_t apiLevel, std::string_view projectDirectory, std::string_view workspaceDirectory)
{
    std::vector<LuduvoDefinitionCandidate> candidates;
    const auto environment = configuration.definitions.environments.find("plugin");
    if (environment != configuration.definitions.environments.end() && !environment->second.file.empty())
    {
        const auto base = workspaceDirectory.empty() ? projectDirectory : workspaceDirectory;
        const auto path = std::filesystem::u8path(base) / std::filesystem::u8path(resolvePath(environment->second.file));
        auto candidate = readCandidate("configured Luduvo plugin definitions", path.lexically_normal().generic_u8string());
        candidate.notifyOnFailure = true;
        candidates.push_back(std::move(candidate));
    }

    const auto profile = luduvoApiProfileFor(apiLevel);
    if (profile.supports(LuduvoApiFeature::Modern))
    {
        const auto serverCandidates =
            resolveLuduvoDefinitionCandidates(LuduvoDefinitionKind::Server, configuration, {}, apiLevel, projectDirectory, workspaceDirectory);
        for (const auto& server : serverCandidates)
        {
            if (!server.sourceUri || !server.source)
                continue;
            const auto path = std::filesystem::u8path(server.sourceUri->fsPath()).parent_path() / "luduvo.plugin.d.luau";
            auto candidate = readCandidate("Luduvo plugin definitions", path.generic_u8string());
            if (candidate.source)
                candidates.push_back(std::move(candidate));
        }
        if (!embeddedDefinitions.empty())
            candidates.push_back({"embedded Luduvo plugin definitions", std::nullopt, std::string(embeddedDefinitions), std::nullopt});
    }

    // Legacy server declarations already define Plugin, but do not declare its global.
    if (profile.supports(LuduvoApiFeature::Legacy))
        candidates.push_back({"legacy plugin global", std::nullopt, "declare plugin: Plugin\n", std::nullopt});
    return candidates;
}
