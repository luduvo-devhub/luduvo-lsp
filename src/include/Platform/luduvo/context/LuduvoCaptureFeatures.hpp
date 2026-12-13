#pragma once

namespace luduvo
{
struct CaptureFeatures
{
    bool savedScene = true;
    bool worldDump = true;
    bool liveStudio = true;
    bool studioHandles = true;
    bool studioHierarchy = true;

    bool allowsWorld(bool saved) const
    {
        return saved ? savedScene : worldDump;
    }

    bool operator!=(const CaptureFeatures& other) const
    {
        return savedScene != other.savedScene || worldDump != other.worldDump || liveStudio != other.liveStudio ||
               studioHandles != other.studioHandles || studioHierarchy != other.studioHierarchy;
    }
};
} // namespace luduvo
