#pragma once

namespace SuitProtocol::AstroNAV
{
    void Install();
    void Publish(bool equipped, bool sealed, bool force) noexcept;
    void Reset() noexcept;
}
