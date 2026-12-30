#pragma once
#include <cstdint>

namespace SuitProtocol::Fit
{
    // World-space framing for one menu-only thumbnail.
    struct Thumbnail
    {
        float x, y, z, diameter;
        float rightX, rightY;
    };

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
        float orbit{}, zoom{ 1.F };
        int command{};   // button ID, 0 for no button
        float dx{}, dy{}; // marker drag in viewport widths, +right and +up
        int failedImage{}; // choice command whose DDS failed to load, or zero
    };

    // Menu ticks compare complete panels. Keep all padding initialized.
    struct Control
    {
        char label[112]{}, value[96]{};
        int primary{}, secondary{}; // button, or decrement/increment when secondary is set
        bool enabled{};
        std::uint8_t reserved[3]{};
    };

    struct Choice
    {
        char label[192]{};
        char image[257]{}; // Optional Data-relative DDS path.
        std::uint8_t reserved[3]{};
        int command{};
        bool selected{}, ready{}, failed{};
        std::uint8_t tail{};
    };

    struct Picker
    {
        bool open{}, busy{}, maintenance{};
        std::uint8_t reserved{};
        int page{}, pages{}, previous{}, next{}, close{};
        Choice choices[12]{};

        // An empty grid still shows rebuild status. A closed picker needs a selected card.
        bool Visible() const { return open || choices[0].label[0]; }
    };

    struct Panel
    {
        char subject[192]{}, detail[192]{}, status[224]{}, help[160]{};
        // Picker, three offsets, side, angle, tilt, two saves, discard, remove. FitPanel.as has a row for each.
        Control controls[11]{};
        Picker picker{};
    };

    // Shared 1920x1080 stage geometry for the movie, camera and tile captures.
    // Keep pages aligned as the player scrolls. A single short list can use
    // the full area without reserving empty slots for later pages.
    struct GridLayout
    {
        unsigned columns{4}, rows{3};
        float left{124.F}, top{184.F}, scale{1.F};

        float CenterX(unsigned i) const { return left + (204.5F + 421.F*(i%columns))*scale; }
        float CenterY(unsigned i) const { return top + (94.F + 249.F*(i/columns))*scale; }
    };

    inline GridLayout Layout(const Panel& panel)
    {
        const auto& picker = panel.picker;
        if (!picker.open || picker.pages != 1) return {};
        unsigned count = 0;
        for (const auto& item : picker.choices) if (*item.label) ++count;
        if (!count || count > 9) return {};
        const unsigned columns = count <= 3 ? count : count == 4 ? 2 : count <= 6 || count == 9 ? 3 : 4;
        const unsigned rows = (count + columns - 1) / columns;
        const float scale = count <= 2 ? 1.6F : count == 4 ? 1.4F : count <= 6 ? 1.25F : 1.F;
        return {columns, rows, 960.F - (421.F*columns - 12.F)*scale*0.5F,
            553.F - (249.F*rows - 9.F)*scale*0.5F, scale};
    }
}
