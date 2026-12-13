#pragma once

#include "nlohmann/json.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace luduvo
{

struct WorldPosition
{
    double x = 0;
    double y = 0;
    double z = 0;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(WorldPosition, x, y, z)

struct WorldInstance
{
    uint64_t row = 0;
    uint64_t nodeId = 0;
    uint64_t instanceId = 0;
    uint64_t parentNodeId = 0;
    std::string name;
    std::string type;
    uint64_t shape = 0;
    WorldPosition position;
    std::vector<std::string> scripts;
    nlohmann::json scene;
};
void from_json(const nlohmann::json& json, WorldInstance& instance);

struct WorldDumpSource
{
    std::string kind; // save, autosave, or unknown for externally supplied dumps.
    std::string path;
    int64_t modifiedAtUnixMs = 0;
};
void to_json(nlohmann::json& json, const WorldDumpSource& source);
void from_json(const nlohmann::json& json, WorldDumpSource& source);

struct WorldDumpSnapshot
{
    int formatVersion = 1;
    uint64_t tick = 0;
    uint64_t commandSequence = 0;
    uint64_t undoCount = 0;
    uint64_t redoCount = 0;
    int64_t capturedAtUnixMs = 0;
    std::string sourcePath;
    WorldDumpSource inputSource;
    std::vector<WorldInstance> instances;
    int sceneFormat = 0;
    std::optional<uint32_t> scriptApiLevel;
    nlohmann::json prefabs;
    nlohmann::json singletons;
    // Populated by context reconciliation. A missing script entry means no provider supplied handle names.
    std::map<std::string, std::vector<std::string>> scriptHandles;
    // Positive Studio observations, keyed by a slash-separated path from World. Empty key is World.
    std::map<std::string, std::vector<std::string>> liveChildren;
    int64_t liveHierarchyCapturedAt = 0;
};
void to_json(nlohmann::json& json, const WorldDumpSnapshot& snapshot);
void from_json(const nlohmann::json& json, WorldDumpSnapshot& snapshot);

struct WorldDumpParseResult
{
    std::optional<WorldDumpSnapshot> snapshot;
    std::vector<std::string> warnings;
    std::optional<std::string> error;
};

WorldDumpParseResult parseWorldDump(std::string_view source, std::string sourcePath = {});
WorldDumpParseResult parseWorldDumpFile(const std::string& path);
std::string formatContextTimestamp(int64_t time);
nlohmann::json worldDumpScene(const WorldDumpSnapshot& snapshot);
nlohmann::json worldDumpMetadata(const WorldDumpSnapshot& snapshot);
std::string describeWorldDumpSource(const WorldDumpSnapshot& snapshot);

} // namespace luduvo
