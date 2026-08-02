# Third-Party Notices

## Assets

### Read the Room

Suit Protocol's helmet route and hold animations are converted and modified
from **Read the Room** by **istayzoomin**:

https://www.nexusmods.com/skyrimspecialedition/mods/77605

The original author permits asset reuse, modification, and conversion to other
games with credit. These assets remain noncommercial. Donation Points are
permitted under the author's stated permissions.

Converted files:

- `helmet_head_to_held.af`
- `helmet_held_to_stow.af`
- `helmet_stow_to_held.af`
- `helmet_held_to_head.af`
- `helmet_hold.af`

### Helmet seal and unseal sounds

Suit Protocol's helmet sound cues are edited, filtered, and layered derivatives
of these Creative Commons CC0 1.0 recordings from Freesound:

- **Click of a Motorcycle Helmet Visor** by **rylandbrooks**
  https://freesound.org/people/rylandbrooks/sounds/328103/
- **Steam/hiss** by **wubitog**
  https://freesound.org/people/wubitog/sounds/234782/

Distributed derivatives:

- `Sound/OSF/SuitProtocol/seal.wav`
- `Sound/OSF/SuitProtocol/unseal.wav`

## Code

### CommonLibSF

- Project: https://github.com/ozooma10/commonlibsf
- Build revision: `9e62d8fdd503143fcb8b43edb9ef1faf939340aa`
- License: GPL-3.0-or-later with the project's modding/linking exceptions
- Suit Protocol links against CommonLibSF; the library remains under its own
  license and corresponding-source requirements.

### OSF Animation (Scene API header)

- Project: https://github.com/ozooma10/osf-animation
- License: GPL-3.0-or-later with the project's modding/linking exception
- Vendored file: `src/Integration/OSFSceneAPI.h`, the ABI 1.3 consumer surface
  used for runtime discovery of `OSF Animation.dll`.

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
