#include "Platform/luduvo/context/LuduvoWorldDump.hpp"

#include "LuauFileUtils.hpp"

#include <charconv>
#include <filesystem>
#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>
#include <map>

namespace luduvo
{

void from_json(const nlohmann::json& json, WorldInstance& instance)
{
    instance = {};
    instance.row = json.value("row", instance.row);
    instance.nodeId = json.value("nodeId", instance.nodeId);
    if (const auto field = json.find("instanceId"); field != json.end() && !field->is_null())
        field->get_to(instance.instanceId);
    instance.parentNodeId = json.value("parentNodeId", instance.parentNodeId);
    instance.name = json.value("name", instance.name);
    instance.type = json.value("type", instance.type);
    instance.shape = json.value("shape", instance.shape);
    if (const auto field = json.find("position"); field != json.end() && !field->is_null())
        field->get_to(instance.position);
    instance.scripts = json.value("scripts", instance.scripts);
    instance.scene = json.value("scene", instance.scene);
}

static WorldDumpSnapshot readScene(const nlohmann::json& scene, int format);

nlohmann::json worldDumpScene(const WorldDumpSnapshot& snapshot)
{
    using nlohmann::json;
    std::map<uint64_t, size_t> indexes;
    for (size_t i = 0; i < snapshot.instances.size(); ++i)
        indexes.emplace(snapshot.instances[i].nodeId, i);

    json entities = json::array();
    size_t roots = 0;
    for (const WorldInstance& instance : snapshot.instances)
    {
        json entity = instance.scene.is_object() ? instance.scene : json::object();
        entity["index"] = entities.size();
        const auto parent = indexes.find(instance.parentNodeId);
        entity["parent"] = instance.parentNodeId && parent != indexes.end() ? json(parent->second) : json(nullptr);
        roots += entity["parent"].is_null();
        if (instance.scene.is_null())
        {
            entity["world"] = {{"pos", {instance.position.x, instance.position.y, instance.position.z}}};
            entity["scripts"] = json::array();
            for (const std::string& path : instance.scripts)
                entity["scripts"].push_back({{"path", path}, {"scope", nullptr}});
            entity["studio"] = {{"row", instance.row}, {"nodeId", instance.nodeId}, {"instanceId", instance.instanceId}, {"type", instance.type},
                {"shape", instance.shape}};
        }
        entity["name"] = instance.name;
        entities.push_back(std::move(entity));
    }
    return {{"format", snapshot.sceneFormat ? json(snapshot.sceneFormat) : json(nullptr)},
        {"api", snapshot.scriptApiLevel ? json(*snapshot.scriptApiLevel) : json(nullptr)}, {"roots", roots}, {"prefabs", snapshot.prefabs},
        {"singletons", snapshot.singletons}, {"entities", std::move(entities)}};
}

void to_json(nlohmann::json& output, const WorldDumpSnapshot& snapshot)
{
    using nlohmann::json;
    json studio = nullptr;
    if (!snapshot.sceneFormat)
        studio = {{"tick", snapshot.tick}, {"commandSequence", snapshot.commandSequence}, {"undoCount", snapshot.undoCount},
            {"redoCount", snapshot.redoCount}};
    output = {{"formatVersion", 2},
        {"capture", {{"producer", snapshot.sceneFormat ? "ldv-dump" : "world.dump"}, {"capturedAtUnixMs", snapshot.capturedAtUnixMs},
                        {"sourcePath", snapshot.sourcePath}, {"inputSource", snapshot.inputSource}}},
        {"scene", worldDumpScene(snapshot)}, {"studio", std::move(studio)}};
    if (!snapshot.scriptHandles.empty())
        output["scriptHandles"] = snapshot.scriptHandles;
    if (!snapshot.liveChildren.empty())
        output["liveChildren"] = snapshot.liveChildren;
}
void from_json(const nlohmann::json& json, WorldDumpSnapshot& snapshot)
{
    const int version = json.value("formatVersion", 1);
    if (version == 2)
    {
        const auto& scene = json.at("scene");
        const auto& format = scene.at("format");
        snapshot = readScene(scene, format.is_null() ? 0 : format.get<int>());
        snapshot.formatVersion = version;
        const auto& capture = json.at("capture");
        snapshot.capturedAtUnixMs = capture.at("capturedAtUnixMs").get<int64_t>();
        snapshot.sourcePath = capture.at("sourcePath").get<std::string>();
        snapshot.inputSource = capture.at("inputSource").get<WorldDumpSource>();
        if (const auto handles = json.find("scriptHandles"); handles != json.end())
            handles->get_to(snapshot.scriptHandles);
        if (const auto children = json.find("liveChildren"); children != json.end())
            children->get_to(snapshot.liveChildren);
        const auto& studio = json.at("studio");
        if (!studio.is_null())
        {
            snapshot.tick = studio.at("tick").get<uint64_t>();
            snapshot.commandSequence = studio.at("commandSequence").get<uint64_t>();
            snapshot.undoCount = studio.at("undoCount").get<uint64_t>();
            snapshot.redoCount = studio.at("redoCount").get<uint64_t>();
        }
        return;
    }
    if (version != 1)
        throw std::runtime_error("unsupported context snapshot format");
    snapshot = {};
    snapshot.formatVersion = json.value("formatVersion", snapshot.formatVersion);
    if (const auto field = json.find("tick"); field != json.end() && !field->is_null())
        field->get_to(snapshot.tick);
    if (const auto field = json.find("commandSequence"); field != json.end() && !field->is_null())
        field->get_to(snapshot.commandSequence);
    if (const auto field = json.find("undoCount"); field != json.end() && !field->is_null())
        field->get_to(snapshot.undoCount);
    if (const auto field = json.find("redoCount"); field != json.end() && !field->is_null())
        field->get_to(snapshot.redoCount);
    snapshot.capturedAtUnixMs = json.value("capturedAtUnixMs", snapshot.capturedAtUnixMs);
    snapshot.sourcePath = json.value("sourcePath", snapshot.sourcePath);
    snapshot.inputSource = json.value("inputSource", snapshot.inputSource);
    snapshot.instances = json.value("instances", snapshot.instances);
    snapshot.sceneFormat = json.value("sceneFormat", snapshot.sceneFormat);
    snapshot.prefabs = json.value("prefabs", snapshot.prefabs);
    snapshot.singletons = json.value("singletons", snapshot.singletons);
}

void to_json(nlohmann::json& json, const WorldDumpSource& source)
{
    json = {{"kind", source.kind.empty() ? nlohmann::json(nullptr) : nlohmann::json(source.kind)},
        {"path", source.path.empty() ? nlohmann::json(nullptr) : nlohmann::json(source.path)},
        {"modifiedAtUnixMs", source.modifiedAtUnixMs ? nlohmann::json(source.modifiedAtUnixMs) : nlohmann::json(nullptr)}};
}
void from_json(const nlohmann::json& json, WorldDumpSource& source)
{
    source = {};
    if (json.is_object())
    {
        if (json.contains("kind") && json.at("kind").is_string())
            source.kind = json.at("kind").get<std::string>();
        if (json.contains("path") && json.at("path").is_string())
            source.path = json.at("path").get<std::string>();
        if (json.contains("modifiedAtUnixMs") && json.at("modifiedAtUnixMs").is_number_integer())
            source.modifiedAtUnixMs = json.at("modifiedAtUnixMs").get<int64_t>();
    }
}
std::string formatContextTimestamp(int64_t value)
{
    if (!value)
        return "unknown";
    const auto raw = std::time_t(value / 1000);
    std::tm time{};
#ifdef _WIN32
    gmtime_s(&time, &raw);
#else
    gmtime_r(&raw, &time);
#endif
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::ostringstream output;
    output << std::put_time(&time, "%Y-%m-%d %H:%M:%S UTC") << " (" << std::max<int64_t>(0, (now - value) / 1000) << " seconds ago)";
    return output.str();
}
nlohmann::json worldDumpMetadata(const WorldDumpSnapshot& snapshot)
{
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto age = [now](int64_t value) -> nlohmann::json
    {
        return value ? nlohmann::json(std::max<int64_t>(0, (now - value) / 1000)) : nlohmann::json(nullptr);
    };
    return {{"ageSeconds", age(snapshot.capturedAtUnixMs)}, {"sourceAgeSeconds", age(snapshot.inputSource.modifiedAtUnixMs)},
        {"tick", snapshot.sceneFormat ? nlohmann::json(nullptr) : nlohmann::json(snapshot.tick)},
        {"commandSequence", snapshot.sceneFormat ? nlohmann::json(nullptr) : nlohmann::json(snapshot.commandSequence)},
        {"sceneFormat", snapshot.sceneFormat ? nlohmann::json(snapshot.sceneFormat) : nlohmann::json(nullptr)},
        {"scriptApiLevel", snapshot.scriptApiLevel ? nlohmann::json(*snapshot.scriptApiLevel) : nlohmann::json(nullptr)},
        {"producer", snapshot.sceneFormat ? "ldv-dump" : "world.dump"},
        {"capturedAtUnixMs", snapshot.capturedAtUnixMs ? nlohmann::json(snapshot.capturedAtUnixMs) : nlohmann::json(nullptr)},
        {"capturedAt", snapshot.capturedAtUnixMs ? nlohmann::json(formatContextTimestamp(snapshot.capturedAtUnixMs)) : nlohmann::json(nullptr)},
        {"sourcePath", snapshot.sourcePath.empty() ? nlohmann::json(nullptr) : nlohmann::json(snapshot.sourcePath)},
        {"inputSource", snapshot.inputSource}};
}
std::string describeWorldDumpSource(const WorldDumpSnapshot& snapshot)
{
    const auto& source = snapshot.inputSource;
    if (source.kind.empty())
        return "Source: manual or external world dump.\nIf you have newer unsaved changes, save in Studio or choose Redump manually.";
    return "Source: " + std::string(source.kind == "autosave" ? "autosave" : "saved project") + ", written " +
           formatContextTimestamp(source.modifiedAtUnixMs) +
           ".\nIf you have made unsaved changes since then, save in Studio or choose Redump manually.";
}

static std::optional<uint64_t> parseUnsigned(std::string_view value)
{
    uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        return std::nullopt;
    return result;
}

static bool startsWith(std::string_view value, std::string_view prefix)
{
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

static std::optional<double> parseNumber(std::string_view value)
{
    std::string text(value);
    char* end = nullptr;
    const double result = std::strtod(text.c_str(), &end);
    if (!end || end != text.c_str() + text.size())
        return std::nullopt;
    return result;
}

static std::vector<std::string_view> splitWords(std::string_view value)
{
    std::vector<std::string_view> result;
    size_t position = 0;
    while (position < value.size())
    {
        while (position < value.size() && value[position] == ' ')
            ++position;
        const size_t begin = position;
        while (position < value.size() && value[position] != ' ')
            ++position;
        if (begin != position)
            result.push_back(value.substr(begin, position - begin));
    }
    return result;
}

static bool parseStatus(std::string_view line, WorldDumpSnapshot& snapshot)
{
    const auto words = splitWords(line);
    if (words.size() != 7 || words[0] != "status" || words[1] != "seq" || words[3] != "undo" || words[5] != "redo")
        return false;

    const auto sequence = parseUnsigned(words[2]);
    const auto undo = parseUnsigned(words[4]);
    const auto redo = parseUnsigned(words[6]);
    if (!sequence || !undo || !redo)
        return false;

    snapshot.commandSequence = *sequence;
    snapshot.undoCount = *undo;
    snapshot.redoCount = *redo;
    return true;
}

static std::optional<WorldInstance> parseInstance(std::string_view line)
{
    constexpr std::string_view rowPrefix = "row ";
    constexpr std::string_view nodeMarker = " nid ";
    constexpr std::string_view instanceMarker = " entity ";
    constexpr std::string_view parentMarker = " parent ";
    constexpr std::string_view nameMarker = " name ";
    constexpr std::string_view typeMarker = " type ";
    constexpr std::string_view shapeMarker = " shape ";
    constexpr std::string_view positionMarker = " pos ";
    constexpr std::string_view scriptMarker = " script ";

    if (!startsWith(line, rowPrefix))
        return std::nullopt;

    const size_t node = line.find(nodeMarker, rowPrefix.size());
    const size_t instance = line.find(instanceMarker, node == std::string_view::npos ? 0 : node + nodeMarker.size());
    const size_t parent = line.find(parentMarker, instance == std::string_view::npos ? 0 : instance + instanceMarker.size());
    const size_t name = line.find(nameMarker, parent == std::string_view::npos ? 0 : parent + parentMarker.size());
    const size_t type = line.find(typeMarker, name == std::string_view::npos ? 0 : name + nameMarker.size());
    const size_t shape = line.find(shapeMarker, type == std::string_view::npos ? 0 : type + typeMarker.size());
    const size_t position = line.find(positionMarker, shape == std::string_view::npos ? 0 : shape + shapeMarker.size());
    if (node == std::string_view::npos || instance == std::string_view::npos || parent == std::string_view::npos || name == std::string_view::npos ||
        type == std::string_view::npos || shape == std::string_view::npos || position == std::string_view::npos)
        return std::nullopt;

    const size_t firstScript = line.find(scriptMarker, position + positionMarker.size());
    const size_t end = line.size();
    const auto rowValue = parseUnsigned(line.substr(rowPrefix.size(), node - rowPrefix.size()));
    const auto nodeValue = parseUnsigned(line.substr(node + nodeMarker.size(), instance - node - nodeMarker.size()));
    const auto instanceValue = parseUnsigned(line.substr(instance + instanceMarker.size(), parent - instance - instanceMarker.size()));
    const auto parentValue = parseUnsigned(line.substr(parent + parentMarker.size(), name - parent - parentMarker.size()));
    const auto shapeValue = parseUnsigned(line.substr(shape + shapeMarker.size(), position - shape - shapeMarker.size()));
    if (!rowValue || !nodeValue || !instanceValue || !parentValue || !shapeValue)
        return std::nullopt;

    const std::string_view positionText =
        line.substr(position + positionMarker.size(), (firstScript == std::string_view::npos ? end : firstScript) - position - positionMarker.size());
    const auto positionWords = splitWords(positionText);
    if (positionWords.size() != 3)
        return std::nullopt;
    const auto x = parseNumber(positionWords[0]);
    const auto y = parseNumber(positionWords[1]);
    const auto z = parseNumber(positionWords[2]);
    if (!x || !y || !z || !std::isfinite(*x) || !std::isfinite(*y) || !std::isfinite(*z))
        return std::nullopt;

    WorldInstance result;
    result.row = *rowValue;
    result.nodeId = *nodeValue;
    result.instanceId = *instanceValue;
    result.parentNodeId = *parentValue;
    result.name = std::string(line.substr(name + nameMarker.size(), type - name - nameMarker.size()));
    result.type = std::string(line.substr(type + typeMarker.size(), shape - type - typeMarker.size()));
    result.shape = *shapeValue;
    result.position = {*x, *y, *z};

    size_t script = firstScript;
    while (script != std::string_view::npos)
    {
        const size_t valueStart = script + scriptMarker.size();
        const size_t next = line.find(scriptMarker, valueStart);
        std::string value(line.substr(valueStart, (next == std::string_view::npos ? end : next) - valueStart));
        if (value.empty())
            return std::nullopt;
        if (value != "-")
            result.scripts.push_back(std::move(value));
        script = next;
    }
    return result;
}

static WorldDumpSnapshot readScene(const nlohmann::json& scene, int format)
{
    const auto& entities = scene.at("entities");
    if (!entities.is_array())
        throw std::runtime_error("scene instances must be an array");

    WorldDumpSnapshot snapshot;
    snapshot.sceneFormat = format;
    if (const auto api = scene.find("api"); api != scene.end() && api->is_number_integer())
    {
        const auto level = api->get<uint64_t>();
        // ldv-dump uses zero for files that are not places.
        if (level > 0 && level <= std::numeric_limits<uint32_t>::max())
            snapshot.scriptApiLevel = static_cast<uint32_t>(level);
    }
    snapshot.prefabs = scene.at("prefabs");
    snapshot.singletons = scene.at("singletons");
    snapshot.instances.reserve(entities.size());
    std::vector<std::optional<size_t>> parents;
    parents.reserve(entities.size());
    for (const auto& entity : entities)
    {
        WorldInstance instance;
        instance.row = entity.at("index").get<uint64_t>();
        if (instance.row != snapshot.instances.size())
            throw std::runtime_error("scene instances are out of order");
        instance.nodeId = instance.row + 1;
        const auto& parent = entity.at("parent");
        parents.push_back(parent.is_null() ? std::nullopt : std::optional<size_t>(parent.get<size_t>()));
        if (parents.back() && (*parents.back() >= entities.size() || (format && *parents.back() >= instance.row)))
            throw std::runtime_error("scene instance has an invalid parent index");

        instance.name = entity.at("name").get<std::string>();
        if (const auto world = entity.find("world"); world != entity.end())
        {
            const auto& position = world->at("pos");
            instance.position = {position.at(0).get<double>(), position.at(1).get<double>(), position.at(2).get<double>()};
        }
        if (const auto components = entity.find("components"); components != entity.end())
            if (const auto shape = components->find("Shape"); shape != components->end())
                instance.shape = shape->value("type", uint64_t(0));

        const auto& scripts = entity.at("scripts");
        if (!scripts.is_array())
            throw std::runtime_error("scene instance has invalid scripts");
        for (const auto& script : scripts)
            instance.scripts.push_back(script.at("path").get<std::string>());

        if (format)
        {
            instance.scene = entity;
            for (const auto key : {"index", "parent", "name", "studio"})
                instance.scene.erase(key);
        }
        else
        {
            const auto& studio = entity.at("studio");
            instance.row = studio.at("row").get<uint64_t>();
            instance.nodeId = studio.at("nodeId").get<uint64_t>();
            instance.instanceId = studio.at("instanceId").get<uint64_t>();
            instance.type = studio.at("type").get<std::string>();
            instance.shape = studio.at("shape").get<uint64_t>();
        }
        snapshot.instances.push_back(std::move(instance));
    }
    for (size_t i = 0; i < parents.size(); ++i)
        if (parents[i])
            snapshot.instances[i].parentNodeId = snapshot.instances[*parents[i]].nodeId;
    return snapshot;
}

static WorldDumpParseResult parseSceneDump(std::string_view source, std::string sourcePath)
{
    try
    {
        const auto dump = nlohmann::json::parse(source);
        if (dump.value("formatVersion", 0) == 2)
        {
            auto snapshot = dump.get<WorldDumpSnapshot>();
            if (snapshot.sourcePath.empty())
                snapshot.sourcePath = std::move(sourcePath);
            return {std::move(snapshot), {}, std::nullopt};
        }
        const int format = dump.at("format").get<int>();
        if (dump.at("dump") != 1 || format <= 0)
            return {std::nullopt, {}, "unsupported ldv-dump JSON format"};
        auto snapshot = readScene(dump, format);
        snapshot.sourcePath = std::move(sourcePath);
        return {std::move(snapshot), {}, std::nullopt};
    }
    catch (const std::exception& error)
    {
        return {std::nullopt, {}, std::string("invalid ldv-dump JSON: ") + error.what()};
    }
}

WorldDumpParseResult parseWorldDump(std::string_view source, std::string sourcePath)
{
    if (source.substr(0, 3) == "\xef\xbb\xbf")
        source.remove_prefix(3);
    const auto first = source.find_first_not_of(" \t\r\n");
    if (first != std::string_view::npos && source[first] == '{')
        return parseSceneDump(source, std::move(sourcePath));
    WorldDumpParseResult result;
    WorldDumpSnapshot snapshot;
    snapshot.sourcePath = std::move(sourcePath);
    snapshot.capturedAtUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    bool sawTick = false;
    bool sawStatus = false;
    bool sawInvalidRecord = false;
    size_t lineNumber = 0;
    size_t position = 0;
    while (position <= source.size())
    {
        const size_t newline = source.find('\n', position);
        std::string_view line = source.substr(position, (newline == std::string_view::npos ? source.size() : newline) - position);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        ++lineNumber;

        if (startsWith(line, "tick "))
        {
            if (const auto tick = parseUnsigned(line.substr(5)))
            {
                snapshot.tick = *tick;
                sawTick = true;
            }
            else
            {
                result.warnings.push_back("line " + std::to_string(lineNumber) + ": invalid tick");
                sawInvalidRecord = true;
            }
        }
        else if (startsWith(line, "status "))
        {
            sawStatus = parseStatus(line, snapshot);
            if (!sawStatus)
            {
                result.warnings.push_back("line " + std::to_string(lineNumber) + ": invalid status");
                sawInvalidRecord = true;
            }
        }
        else if (startsWith(line, "row "))
        {
            if (auto instance = parseInstance(line))
                snapshot.instances.push_back(std::move(*instance));
            else
            {
                result.warnings.push_back("line " + std::to_string(lineNumber) + ": invalid instance row");
                sawInvalidRecord = true;
            }
        }

        if (newline == std::string_view::npos)
            break;
        position = newline + 1;
    }

    if (!sawTick)
        result.error = "world dump is missing its tick header";
    else if (!sawStatus)
        result.error = "world dump is missing a valid status header";
    else if (snapshot.instances.empty())
        result.error = "world dump contains no readable instance rows";
    else if (sawInvalidRecord)
        result.error = "world dump contains malformed records";
    else
    {
        std::set<uint64_t> rows;
        std::set<uint64_t> nodeIds;
        std::set<uint64_t> instanceIds;
        for (const WorldInstance& instance : snapshot.instances)
        {
            if (!rows.insert(instance.row).second)
            {
                result.error = "world dump contains duplicate row " + std::to_string(instance.row);
                break;
            }
            if (!nodeIds.insert(instance.nodeId).second)
            {
                result.error = "world dump contains duplicate node id " + std::to_string(instance.nodeId);
                break;
            }
            if (!instanceIds.insert(instance.instanceId).second)
            {
                result.error = "world dump contains duplicate instance id " + std::to_string(instance.instanceId);
                break;
            }
        }
        if (!result.error)
        {
            for (const WorldInstance& instance : snapshot.instances)
            {
                if (instance.parentNodeId == instance.nodeId)
                {
                    result.error = "world dump node " + std::to_string(instance.nodeId) + " is its own parent";
                    break;
                }
                if (instance.parentNodeId != 0 && !nodeIds.count(instance.parentNodeId))
                {
                    result.error =
                        "world dump node " + std::to_string(instance.nodeId) + " refers to missing parent " + std::to_string(instance.parentNodeId);
                    break;
                }
            }
        }
        if (!result.error)
            result.snapshot = std::move(snapshot);
    }
    return result;
}

WorldDumpParseResult parseWorldDumpFile(const std::string& path)
{
    auto source = Luau::FileUtils::readFile(path);
    if (!source)
        return {std::nullopt, {}, "could not read world dump: " + path};
    auto parsed = parseWorldDump(*source, path);
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(std::filesystem::u8path(path), error);
    if (parsed.snapshot && !parsed.snapshot->capturedAtUnixMs && !error)
        parsed.snapshot->capturedAtUnixMs = std::chrono::time_point_cast<std::chrono::milliseconds>(
            modified - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now())
                                                .time_since_epoch()
                                                .count();
    return parsed;
}

} // namespace luduvo
