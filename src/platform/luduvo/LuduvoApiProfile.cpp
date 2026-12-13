#include "Platform/luduvo/LuduvoApiProfile.hpp"

namespace
{
struct ProfileChange
{
    uint32_t firstLevel;
    std::optional<LuduvoDefinitionFamily> family;
    std::optional<bool> eventTables;
    std::optional<bool> net;
};

// Each row overrides only the settings that change at that level.
constexpr ProfileChange profileChanges[] = {
    {1, LuduvoDefinitionFamily::Legacy, true, false},
    {58, LuduvoDefinitionFamily::Modern, false, true},
};
} // namespace

bool LuduvoApiProfile::supports(LuduvoApiFeature feature) const
{
    switch (feature)
    {
    case LuduvoApiFeature::Any:
        return true;
    case LuduvoApiFeature::Legacy:
        return !family || family == LuduvoDefinitionFamily::Legacy;
    case LuduvoApiFeature::Modern:
        return !family || family == LuduvoDefinitionFamily::Modern;
    case LuduvoApiFeature::EventTable:
        return eventTables;
    case LuduvoApiFeature::Net:
        return net;
    }
    return false;
}

LuduvoApiProfile luduvoApiProfileFor(uint32_t level)
{
    LuduvoApiProfile profile;
    for (const auto& change : profileChanges)
    {
        if (change.firstLevel > level)
            break;
        profile.family = change.family ? change.family : profile.family;
        profile.eventTables = change.eventTables.value_or(profile.eventTables);
        profile.net = change.net.value_or(profile.net);
    }
    return profile;
}
