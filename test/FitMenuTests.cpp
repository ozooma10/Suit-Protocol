#include "Integration/FitInput.h"
#include <cmath>
#include <iostream>

int main()
{
    using namespace SuitProtocol::Fit;
    int failures{};
    const auto check = [&](bool ok, const char* message) {
        if (!ok) {
            ++failures;
            std::cerr << message << '\n';
        }
    };
    unsigned frames{};
    for (unsigned i = 0; i < 11; ++i) check(!SkeletonReady(2, true, frames), "wait for a stable skeleton");
    check(SkeletonReady(2, true, frames), "reopened preview accepts a loaded skeleton in state two");
    check(!SkeletonReady(2, false, frames) && frames == 0, "missing hips resets readiness");
    MenuApparel apparel{};
    check(!apparel.Request(5), "new menu actor waits for native outfit visibility");
    check(apparel.visible == 0 && apparel.requested == 0x05, "request suit and pack without faking visibility");
    apparel.visible = apparel.requested;
    check(apparel.Request(5), "ready after native outfit update");
    apparel.visible = apparel.requested = 0x07;
    check(!apparel.Request(5) && apparel.requested == 0x05, "keep the worn helmet off the preview head");

    using namespace std::chrono_literals;
    PanelInput controls;
    const PanelInput::Clock::time_point start{};
    Input drag{};
    controls.Move(drag, false, start);
    check(controls.Stick(true, 0.1F, 0, true, start) && !controls.Gamepad(), "stick drift does not switch hints");
    check(!controls.Stick(false, 0.6F, -0.8F, true, start) && controls.Gamepad(), "left stick remains available for navigation");
    controls.Move(drag, true, start + 10ms);
    check(!drag.dx && !drag.dy, "left stick never drags the ring");
    check(controls.Stick(true, 0.6F, -0.8F, true, start + 10ms), "right stick belongs to the exposed marker");
    controls.Move(drag, true, start + 40ms);
    check(std::abs(drag.dx - 0.006F) < 0.00001F && std::abs(drag.dy + 0.008F) < 0.00001F,
        "diagonal stick motion produces a time-scaled drag in viewport units");
    drag.dx = drag.dy = 0;
    controls.Move(drag, true, start + 200ms);
    check(!drag.dx && !drag.dy, "a stale stick sample cannot keep moving the marker");
    check(!controls.Stick(true, 0.6F, -0.8F, false, start + 200ms), "inactive markers do not capture the stick");
    controls.Move(drag, true, start + 220ms);
    check(!drag.dx && !drag.dy, "leaving the picker cannot replay stick movement");
    controls.MouseMove(0, 0);
    check(controls.Gamepad(), "stationary mouse does not switch hints");
    controls.MouseMove(1, 0);
    check(!controls.Gamepad(), "moving the mouse restores mouse hints");
    controls.Button(true, 1.F, 0);
    check(controls.Gamepad(), "controller button chooses controller hints");
    controls.Button(false, 1.F, 0);
    check(!controls.Gamepad(), "keyboard button restores keyboard and mouse hints");
    controls.Button(true, 1.F, 0.1F);
    check(!controls.Gamepad(), "held buttons do not steal mouse hints");

    return failures ? 1 : 0;
}
