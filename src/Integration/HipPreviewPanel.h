#pragma once

#include "Core/HelmetPicker.h"
#include "Core/HipFits.h"
#include "Integration/FitPanel.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace SuitProtocol::HipPreviewPanel
{
    template <std::size_t N>
    void Label(char (&dst)[N], std::string_view text)
    {
        auto n = std::min(text.size(), N-1);
        while (n && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
        if (n) std::memcpy(dst, text.data(), n);
        dst[n] = 0;
    }

    enum Command { Backward = 3, Forward, Down, Up, Inward, Outward,
        SaveSuit, SavePair, Discard, Remove, ClipLeft, ClipRight, AngleLess, AngleMore, TiltLess, TiltMore };
    static_assert(int(TiltMore) < int(HelmetPicker::Open));

    inline void Adjust(HipFitDraft& edit, int command, bool clipped)
    {
        if (command >= Backward && command <= Outward) {
            const int i = command - Backward;
            NudgeHipFit(edit.draft.mm, i / 2, (i % 2) ? 1 : -1);
        } else if (clipped) {
            if (command == ClipLeft || command == ClipRight) edit.SetClipSide(command == ClipLeft);
            if (command == AngleLess || command == AngleMore) edit.TurnClip(command == AngleLess ? -1 : 1);
            if (command == TiltLess || command == TiltMore) edit.TiltHelmet(command == TiltLess ? -1 : 1);
        }
    }

    inline void NoSuit(Fit::View& view, Fit::Panel& panel, float rootHeight)
    {
        // The menu needs a valid camera even for a message. Frame empty space
        // above the doll since the suit mask hides its civilian clothes.
        view = { 0.F, 0.F, rootHeight + 4.F, 0.F, 0.66F };
        Label(panel.status, "Equip a spacesuit to adjust helmet fit.");
    }

    inline void ChooseHelmet(Fit::Panel& panel, const HelmetPicker& picker,
        std::string_view suit, std::string_view notice)
    {
        Label(panel.subject, suit);
        if (!picker.Count()) {
            Label(panel.status, picker.IncludesUnowned() ? "No helmets found." : "No helmets found in your inventory.");
            if (!picker.IncludesUnowned()) Label(panel.help, "Enable Show unowned helmets under Advanced to browse all helmets.");
            return;
        }
        Label(panel.status, notice.empty() ? "Choose a helmet to preview its fit." : notice);
        auto& choose = panel.controls[0];
        Label(choose.label, "Choose helmet");
        choose.enabled = true;
        choose.primary = HelmetPicker::Open;
    }
}
