#pragma once

#include <cstdint>
#include <optional>

enum struct LuduvoDefinitionFamily
{
    Legacy,
    Modern,
};

enum struct LuduvoApiFeature
{
    Any,
    Legacy,
    Modern,
    EventTable,
    Net,
};

struct LuduvoApiProfile
{
    // Without a known level, individual features can use the declarations present in the workspace.
    std::optional<LuduvoDefinitionFamily> family;
    bool eventTables = true;
    bool net = true;

    bool supports(LuduvoApiFeature feature) const;
};

LuduvoApiProfile luduvoApiProfileFor(uint32_t level);
