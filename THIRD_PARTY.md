# Third-Party Notices

## Assets

### Read the Room

Suit Protocol's helmet equip and unequip animations are converted and modified
from **Read the Room** by **istayzoomin**:

https://www.nexusmods.com/skyrimspecialedition/mods/77605

The original author permits asset reuse, modification, and conversion to other
games with credit. These assets remain noncommercial. Donation Points are
permitted under the author's stated permissions.

Converted files:

- `helmet_equip.af`
- `helmet_unequip.af`

## Code

### OSF UI (SDK header)

- Author: ozooma10 / OSF UI project
- License: GPL-3.0-or-later, with the modding/linking exception in OSF UI's
  `EXCEPTIONS`
- Vendored file: `src/Integration/OSFUI_API.h`, a verbatim copy of OSF UI's
  `sdk/OSFUI_API.h` (C ABI 1.7). Header-only: nothing is linked against
  OSFUI.dll at build time, and the bridge is resolved at runtime through
  `GetModuleHandleW(L"OSFUI.dll")` + `GetProcAddress("OSFUI_RequestBridge")`,
  so the plugin loads and runs when OSF UI is absent.
- Vendored at OSF UI 1.5.0 / bridge ABI 1.7.
