#pragma once

namespace SuitProtocol
{
    inline constexpr char kHelmetFitMenuName[] = "SuitProtocolHelmetFitMenu";

    // Register after the runtime starts. Settings discovers the menu via the schema.
    void RegisterHelmetFitMenu();
}
