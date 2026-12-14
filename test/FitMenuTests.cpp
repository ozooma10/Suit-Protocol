#include "Integration/FitInput.h"
#include "Integration/ThumbnailCapture.h"
#include "Core/HelmetThumbnail.h"
#include <cmath>
#include <iostream>
#include <thread>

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

    InputQueue queue;
    queue.Poll({ .command = 3 }, false);
    check(!queue.Busy(), "ignore edits before the preview is ready");
    queue.Poll({ .command = 4 }, true);
    queue.Poll({ .dx = 0.25F }, true);
    queue.Poll({ .dx = 0.25F, .dy = -0.5F, .failedImage = 101 }, true);
    queue.Poll({ .orbit = 2.F, .zoom = 3.F }, true);
    const auto click = queue.Take();
    check(click.command == 4 && click.orbit == 2.F && click.zoom == 2.F && click.failedImage == 101,
        "use the current camera and report a failed thumbnail while draining an older click");
    queue.Poll({ .orbit = 3.F, .zoom = 0.F }, true);
    const auto movement = queue.Take();
    check(movement.dx == 0.5F && movement.dy == -0.5F && movement.orbit == 3.F && movement.zoom == 0.5F &&
        !movement.command && !movement.failedImage && !queue.Busy(), "coalesce drags without replaying errors");
    for (int i = 1; i <= 128; ++i) {
        queue.Poll({ .command = i }, true);
        check(queue.Take().command == i, "preserve edit order across wraparound");
    }
    // Back up the movie across a full turn of the ring. Later camera changes
    // must still reach the oldest edit even when no more edits will fit.
    for (int i = 1; i <= 64; ++i) queue.Poll({ .command = i }, true);
    queue.Poll({ .orbit = 4.F, .zoom = 1.5F, .command = 65, .failedImage = 102 }, true);
    for (int i = 1; i <= 64; ++i) {
        const auto edit = queue.Take();
        check(edit.command == i && edit.orbit == 4.F && edit.zoom == 1.5F &&
            edit.failedImage == (i == 1 ? 102 : 0), "preserve queued clicks, update camera and consume errors once");
    }
    check(!queue.Busy(), "overflow cannot overwrite queued edits or leave the editor busy");

    using namespace std::chrono_literals;
    {
        using namespace SuitProtocol::Thumbnail;
        const auto waitFor = [](auto ready) {
            const auto limit = std::chrono::steady_clock::now() + 5s;
            while (!ready() && std::chrono::steady_clock::now() < limit) std::this_thread::sleep_for(1ms);
            return ready();
        };
        const auto file = std::filesystem::absolute("build/test-menu-cache.dds");
        check(Save(file, std::vector<std::uint32_t>(Size * Size)), "write cache fixture");
        auto hit = CheckCache(file.string());
        auto miss = CheckCache(file.string() + ".missing");
        check(waitFor([&] { return hit->load() != CacheState::Pending && miss->load() != CacheState::Pending; }),
            "cache workers finish");
        check(hit->load() == CacheState::Hit && miss->load() == CacheState::Miss, "validate cached images off-thread");
        std::filesystem::remove(file);

        // A fast sequence of page changes can leave several jobs finishing
        // after the menu drops its last reference to the shared device.
        std::shared_ptr<CaptureDevice> device;
        std::weak_ptr<CaptureDevice> original;
        std::array<std::shared_ptr<Page>, 12> pages;
        for (auto& page : pages) {
            page = std::make_shared<Page>();
            page->cancellation.request_stop();
            Capture(page, device);
            if (page == pages.front()) original = device;
            check(device && original.lock() == device, "reuse the same capture device across pages");
        }
        device.reset();
        check(waitFor([&] { return original.expired(); }), "workers release the device after closing the menu");
        for (const auto& page : pages) {
            check(page->done.load() && !page->unavailable && !page->saved && page->error.empty(),
                "each cancelled page finishes without capturing or writing");
        }
    }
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
