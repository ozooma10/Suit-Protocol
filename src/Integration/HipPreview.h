#pragma once

#include "Core/LiveSettings.h"
#include "Core/BeltTether.h"
#include "Core/HipFits.h"
#include <optional>
#include "Integration/PlayerPreviewAPI.h"

namespace SuitProtocol
{
    class StarfieldRuntime;

    class HipPreview
    {
    public:
        static bool Update(RE::NiAVObject* root, LiveSettings settings, const OSFSettings::Preview::Input& input,
            OSFSettings::Preview::View& view, OSFSettings::Preview::Panel& panel, bool& saved);
        static bool Rebuild(RE::NiAVObject* root, bool showUnowned, OSFSettings::Preview::View& view,
            OSFSettings::Preview::Panel& panel);
        static void Close();

    private:
        bool Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped, std::uint32_t helmet);
        void Detach();
        bool Place(RE::NiAVObject* root, const LiveSettings& draft, OSFSettings::Preview::View& view);

        RE::NiPointer<RE::NiAVObject> m_helmet, m_clip, m_pivot;
        std::array<RE::NiPointer<RE::NiAVObject>, kBeltSkinBoneCount> m_bones{};
        BeltTetherLayout m_base{};
        std::optional<HelmetModelFit> m_fit;
        ModelPlacement m_tucked{};
        std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> m_lastBones{};
        std::optional<std::array<float, 3>> m_lastOffset;
        std::optional<std::uint64_t> m_pendingMeasure;
        std::optional<std::uint64_t> m_pendingHelmet;
        HipFitKey m_key;
        std::string m_suitName, m_helmetName;
        std::uint32_t m_form{};
    };
}
