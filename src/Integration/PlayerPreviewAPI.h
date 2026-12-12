#pragma once

// Experimental, process-lifetime registration before Settings opens.
// Frame runs on the menu tick. root is a borrowed NiAVObject from the menu actor.
// A null root ends the session before the actor is released. Never modify the player.
namespace OSFSettings::Preview
{
    struct View
    {
        float x, y, z;  // world-space focus
        float azimuth;  // radians from +X toward +Y, looking in
        float width;    // visible width at focus, in meters
    };

    using Frame = bool (*)(void* root, const char* key, float value, View* view) noexcept;
    using Register = bool (*)(const char* mod, const char* key, Frame frame) noexcept;
    inline constexpr char Export[] = "OSFSettings_RegisterPlayerPreviewPrototype1";
}
