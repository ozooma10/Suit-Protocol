#pragma once

#include "Core/LiveSettings.h"
#include "Core/BeltTether.h"
#include "Core/HipFits.h"
#include <optional>
#include "Integration/FitPanel.h"

namespace SuitProtocol
{
    class StarfieldRuntime;

    class HipPreview
    {
    public:
        static bool Update(StarfieldRuntime& player, RE::NiAVObject* root, const LiveSettings& settings, const Fit::Input& input,
            Fit::View& view, Fit::Panel& panel, bool& saved);
        static void PlaceThumbnail(RE::NiAVObject* root, unsigned index, const Fit::Thumbnail& target);
        static void Close();

    private:
        static bool Edit(StarfieldRuntime& player, RE::NiAVObject* root, const LiveSettings& settings, const Fit::Input& input,
            Fit::View& view, Fit::Panel& panel, bool& saved);
        static bool Rebuild(StarfieldRuntime& player, RE::NiAVObject* root, bool showUnowned, Fit::View& view,
            Fit::Panel& panel);
        bool Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped, std::uint32_t helmet);
        bool RefreshFit(StarfieldRuntime& player, RE::NiAVObject* root, RE::TESObjectARMO* armor,
            const RE::TESObjectARMO* suit, bool clipped);
        void Detach();
        bool Place(RE::NiAVObject* root, const std::array<float, 3>& offsetCm, Fit::View& view);

        RE::NiPointer<RE::NiAVObject> m_helmet, m_clip, m_pivot;
        std::array<RE::NiPointer<RE::NiAVObject>, kBeltSkinBoneCount> m_bones{};
        BeltTetherLayout m_base{};
        std::optional<HelmetModelFit> m_fit;
        ModelPlacement m_tucked{};
        std::optional<std::array<float, 3>> m_lastOffset;
        std::optional<std::uint64_t> m_pendingMeasure;
        std::optional<std::uint64_t> m_pendingHelmet;
        HipFitKey m_key;
        std::string m_suitName, m_helmetName;
        std::uint32_t m_form{}, m_suitForm{};
    };
}
