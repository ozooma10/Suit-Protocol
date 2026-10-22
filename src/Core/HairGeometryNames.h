#pragma once

#include <string>
#include <string_view>

namespace SuitProtocol
{
    inline std::string ToLowerAscii(std::string_view text)
    {
        std::string result{ text };
        for (auto& c : result) {
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        }
        return result;
    }

    // Lowercase file name without directory or extension.
    inline std::string HairModelStem(std::string_view path)
    {
        if (const auto slash = path.find_last_of("/\\"); slash != std::string_view::npos) path.remove_prefix(slash + 1);
        return ToLowerAscii(path.substr(0, path.find_last_of('.')));
    }

    // Used only within BSFaceGenNiNodeSkinned. Vanilla render-geometry names
    // include _Hair_; custom names must match a selected scalp-hair part's model.
    // Avoid broad "hair" substring tests that also match eyebrows/facial hair.
    inline bool IsLowercaseScalpHairGeometry(std::string_view name, std::string_view modelStem = {})
    {
        if (name.contains("facialhair") || name.contains("facial_hair")) return false;
        if (name.contains("_hair_") || name.starts_with("hair_")) return true;
        if (modelStem.empty() || !name.starts_with(modelStem)) return false;
        return name.size() == modelStem.size() || name[modelStem.size()] == ':';
    }

    inline bool IsScalpHairGeometry(std::string_view geometry, std::string_view modelStem = {})
    {
        return IsLowercaseScalpHairGeometry(ToLowerAscii(geometry), modelStem);
    }
}
