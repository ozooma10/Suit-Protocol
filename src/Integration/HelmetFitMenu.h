#pragma once

namespace SuitProtocol
{
    inline constexpr char kHelmetFitMenuName[] = "SuitProtocolHelmetFitMenu";
    inline constexpr char kOpenHelmetFitAction[] = "openHelmetFit";

    // Register after the runtime starts. Settings discovers the menu via the schema.
    void RegisterHelmetFitMenu();
}
