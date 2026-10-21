#pragma once

namespace RE { class Actor; }

namespace SuitProtocol
{
    // Apply vanilla's helmet/headwear decision in the verified frame drain.
    // Full outfit transitions remain on vanilla's normal update path.
    // False means the actor/process is temporarily unavailable; retry next tick.
    // An unsupported native contract keeps vanilla's eventual refresh behavior.
    bool RefreshCompanionApparel(RE::Actor& actor);
}
