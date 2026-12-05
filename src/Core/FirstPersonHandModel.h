#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace SuitProtocol
{
    // Create a first-person ANIO from a Starfield ground NIF. Existing geometry,
    // material paths and block indices are preserved.
    std::vector<std::uint8_t> MakeHandModel(std::span<const std::uint8_t> nif);
} // namespace SuitProtocol
