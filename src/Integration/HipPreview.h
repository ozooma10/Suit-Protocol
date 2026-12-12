#pragma once

#include "Core/LiveSettings.h"
#include "Core/BeltTether.h"
#include <optional>
#include "Integration/PlayerPreviewAPI.h"

namespace SuitProtocol
{
    class StarfieldRuntime;

    class HipPreview
    {
    public:
        static bool Update(RE::NiAVObject* root, const LiveSettings& draft, OSFSettings::Preview::View& view);
        static void Close();

    private:
        bool Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped);
        void Detach();
        bool Place(RE::NiAVObject* root, const LiveSettings& draft, OSFSettings::Preview::View& view);

        RE::NiPointer<RE::NiAVObject> m_helmet, m_clip, m_pivot;
        std::array<RE::NiPointer<RE::NiAVObject>, kBeltSkinBoneCount> m_bones{};
        BeltTetherLayout m_base{};
        std::optional<HelmetModelFit> m_fit;
        ModelPlacement m_tucked{};
        std::optional<std::array<float, 3>> m_lastOffset;
        std::optional<std::uint64_t> m_pendingMeasure;
    };
}
