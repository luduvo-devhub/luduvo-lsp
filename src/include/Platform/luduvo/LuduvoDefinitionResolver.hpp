#pragma once

#include "LSP/ClientConfiguration.hpp"
#include "LSP/Uri.hpp"
#include "Platform/luduvo/LuduvoApiProfile.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum struct LuduvoDefinitionKind
{
    Server,
    Client,
};

std::optional<Uri> findLuduvoProjectRoot(const Uri& location);

std::optional<uint32_t> findSavedLuduvoApiLevel(const ClientLuduvoConfiguration& configuration, const std::string& projectDirectory);

struct LuduvoDefinitionCandidate
{
    std::string label;
    std::optional<Uri> sourceUri;
    std::optional<std::string> source;
    std::optional<std::string> error;
    bool notifyOnFailure = false;
};

struct LuduvoActiveContent
{
    std::string contentRoot;
    std::string versionRoot;
    std::string version;
};

/// Returns Luduvo's per-user Client directory for the current operating system.
std::optional<std::string> getDefaultLuduvoDataDirectory();

/// Resolves and validates the installed content version selected by `content/current`.
std::optional<LuduvoActiveContent> resolveActiveLuduvoContent(const ClientLuduvoConfiguration& configuration, std::string* error = nullptr);

/// Resolves configured, project, installed, and embedded declaration candidates in priority order.
std::vector<LuduvoDefinitionCandidate> resolveLuduvoDefinitionCandidates(
    LuduvoDefinitionKind kind, const ClientLuduvoConfiguration& configuration, std::string_view embeddedDefinitions,
    uint32_t apiLevel = 0, std::string_view projectDirectory = {}, std::string_view workspaceDirectory = {});

std::vector<LuduvoDefinitionCandidate> resolveLuduvoPluginDefinitionCandidates(
    const ClientLuduvoConfiguration& configuration, std::string_view embeddedDefinitions,
    uint32_t apiLevel, std::string_view projectDirectory, std::string_view workspaceDirectory);
