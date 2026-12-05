#pragma once

#include "Integration/StarfieldRuntime.h"

// Helpers shared by StarfieldRuntime.cpp and StarfieldRuntimeProxy.cpp.
namespace SuitProtocol::RuntimeDetail
{
    template <class T>
    inline T* LookupEditorID(std::string_view editorID)
    {
        const std::string name{ editorID };
        return RE::TESForm::LookupByEditorID<T>(RE::BSFixedString(name.c_str()));
    }

    inline const char* SealedName(bool sealed) { return sealed ? "SEALED" : "UNSEALED"; }

    inline std::uint32_t AddonSlots(const RE::TESObjectARMO& armor)
    {
        std::uint32_t slots{};
        for (const auto& entry : armor.modelArray) {
            if (entry.armorAddon) slots |= entry.armorAddon->bipedModelData.bipedObjectSlots;
        }
        return slots;
    }

    inline RE::NiTransform TransformFromPlacement(const ModelPlacement& placement)
    {
        RE::NiTransform transform;
        const auto& r = placement.rotation;
        transform.translate = { placement.translation[0], placement.translation[1], placement.translation[2] };
        // Compose in authored column-vector space first, then transpose
        // once for the engine (same convention as OSF's PropService).
        // The authored/engine transpose was validated in game 2026-07-30.
        transform.rotate = RE::NiMatrix3{
            r[0], r[3], r[6], 0.0F, r[1], r[4], r[7], 0.0F, r[2], r[5], r[8], 0.0F
        };
        transform.scale = placement.scale;
        return transform;
    }

    inline void ApplyTransform(RE::NiAVObject& object, const ProxyAttachment& attachment, const HelmetModelFit* fit)
    {
        object.local = TransformFromPlacement(AlignHelmetPlacement(attachment, fit));
    }
}
