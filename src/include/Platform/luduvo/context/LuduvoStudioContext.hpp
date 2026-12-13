#pragma once

#include "Platform/luduvo/context/LuduvoContextStore.hpp"
#include "Platform/luduvo/context/LuduvoProcessIdentity.hpp"

namespace luduvo
{
std::optional<WorldDumpSnapshot> captureStudioContext(
    const ContextProject& project, const ProcessIdentity& studio, uint32_t apiLevel, CaptureFeatures features);
struct StudioCapture
{
    WorldDumpSnapshot snapshot;
    bool active = false;
};

std::optional<StudioCapture> loadStudioCapture(const ContextStore& store, const ContextProject& project);
void publishStudioContext(const ContextStore& store, const ContextProject& project, const ProcessIdentity& studio, WorldDumpSnapshot snapshot);
void clearStudioContext(const ContextStore& store, const std::string& projectId);
}
