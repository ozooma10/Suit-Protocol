#pragma once
#include <cstdint>

// Experimental Steam 1.16.244 API. Register once at PostLoad. All text is
// UTF-8. Every pointer except the process-lifetime callback is borrowed.
namespace OSFSettings::Preview
{
    struct View
    {
        float x, y, z;   // world-space focus
        float azimuth;   // radians from +X toward +Y, looking in
        float width;     // visible width at focus, in metres
        bool marker;     // optional interactive point in the scene
        float markerX, markerY, markerZ;
    };

    struct Input
    {
        float value{}, orbit{}, zoom{ 1.F };
        bool expanded{};
        int command{};   // provider-defined button ID, 0 for no button
        float dx{}, dy{}; // marker drag in viewport widths, +right and +up
    };

    struct Control
    {
        char label[112]{}, value[96]{};
        int primary{}, secondary{}; // button, or decrement/increment when secondary is set
        bool enabled{};
    };

    struct Panel
    {
        char subject[192]{}, detail[192]{}, status[224]{}, help[160]{};
        Control controls[8]{};
    };

    // Runs on menu ticks. Only attach owned objects to the private actor root.
    // A null root ends the session before the actor is released.
    using Frame = bool (*)(void* root, const char* key, const Input* input, View* view, Panel* panel) noexcept;

    struct Provider
    {
        Frame frame{};
        std::uint32_t apparelMask{};
        // Null title leaves the existing float inline. Otherwise display a
        // single expandable action in place of the listed setting rows.
        const char* title{};
        const char* hint{};
    };
    using Register = bool (*)(const char* mod, const char* const* keys, std::uint32_t count, const Provider* provider) noexcept;
    inline constexpr char Export[] = "OSFSettings_RegisterPlayerPreview2";
}
