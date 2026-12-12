#pragma once

#include "Integration/StarfieldRuntime.h"

// Helpers shared by StarfieldRuntime.cpp and StarfieldRuntimeProxy.cpp.
namespace SuitProtocol::RuntimeDetail
{
    inline constexpr char kBeltTetherMeshPath[] = "SuitProtocol\\helmet_carabiner.nif";
    inline constexpr RE::TESFormID kArmorTypeSpacesuitHelmetFormID = 0x0023C7C1;
    inline constexpr RE::TESFormID kArmorTypeSpacesuitBodyFormID = 0x0023C7C0;
    inline constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U); // Biped slot 36.

    template <class T>
    inline T* LookupEditorID(const char* editorID)
    {
        return editorID && *editorID ? RE::TESForm::LookupByEditorID<T>(RE::BSFixedString(editorID)) : nullptr;
    }

    template <class T>
    inline T* LookupEditorID(std::string_view editorID)
    {
        if (editorID.empty()) return nullptr;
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

    inline bool HasHelmetSlotOrKeyword(const RE::TESObjectARMO& armor,
        RE::BGSKeyword* spacesuitHelmetKeyword, RE::BGSKeyword* helmetKeyword)
    {
        const auto slots = armor.bipedModelData.bipedObjectSlots | AddonSlots(armor);
        if ((slots & kHelmetSlotMask) != 0U) return true;
        return (spacesuitHelmetKeyword && armor.HasKeyword(spacesuitHelmetKeyword)) ||
            (helmetKeyword && armor.HasKeyword(helmetKeyword));
    }

    inline bool IsStandaloneHelmetArmor(const RE::TESObjectARMO& armor)
    {
        if (auto* bodyKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
            bodyKeyword && armor.HasKeyword(bodyKeyword)) {
            return false;
        }
        const auto slots = armor.bipedModelData.bipedObjectSlots | AddonSlots(armor);
        if ((slots & kHelmetSlotMask) != 0U) return true;
        if (auto* spacesuitHelmetKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
            spacesuitHelmetKeyword && armor.HasKeyword(spacesuitHelmetKeyword)) {
            return true;
        }
        auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        return helmetKeyword && armor.HasKeyword(helmetKeyword);
    }

    inline ModelPlacement PlacementFromTransform(const RE::NiTransform& transform)
    {
        const auto& r = transform.rotate;
        const auto& t = transform.translate;
        // Engine storage is transposed relative to column-vector math.
        // Read it with the exact inverse mapping of TransformFromPlacement.
        return { { r[0].x, r[1].x, r[2].x, r[0].y, r[1].y, r[2].y, r[0].z, r[1].z, r[2].z },
            { t.x, t.y, t.z }, transform.scale };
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
