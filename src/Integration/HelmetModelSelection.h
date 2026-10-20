#pragma once

namespace RE { class TESObjectARMA; class BGSModelMaterialSwap; }

namespace SuitProtocol
{
    // Uses the engine's sex-aware third-person model selector. An empty female
    // model falls back only when the native selector says so.
    const RE::BGSModelMaterialSwap* ResolveHelmetWornModel(const RE::TESObjectARMA* addon, bool female);
}
