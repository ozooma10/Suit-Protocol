#include "Integration/HelmetFitMenu.h"
#include "Integration/FitInput.h"
#include "Integration/HipPreview.h"
#include "Integration/Settings.h"
#include "RuntimeService.h"
#include "RE/G/GameMenuBase.h"

#undef near
#undef far
#include "RE/A/Actor.h"
#include "RE/A/AIProcess.h"
#include "RE/B/BSInputEventUser.h"
#include "RE/I/IMenu.h"
#include "RE/U/UI.h"
#include "RE/M/MemoryManager.h"
#include "RE/N/NiAVObject.h"
#include "RE/N/NiCamera.h"
#include "RE/N/NiNode.h"
#include "RE/N/NiUpdateData.h"
#include "RE/P/PlayerCharacter.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <type_traits>

namespace SuitProtocol
{
    namespace
    {
        class HelmetFitMenu final : public RE::GameMenuBase
        {
        public:
            SF_MENU_NAME(kHelmetFitMenuName);
            HelmetFitMenu()
            {
                menuName = MENU_NAME.data();
                SetFlags(kUsesMenuMode | kPausesGame | kBlocksLowerMenuInput | ShowCursor | kModal);
            }
            ~HelmetFitMenu() override { Release(); }
            const char* GetName() const override { return MENU_NAME.data(); }
            const char* GetRootPath() const override { return "root1"; }
            ScaleModeType GetViewScaleMode() override { return ScaleModeType::kShowAll; }
            RE::BSEventNotifyControl ProcessEvent(const RE::UpdateSceneRectEvent&, RE::BSTEventSource<RE::UpdateSceneRectEvent>*) override
            {
                return RE::BSEventNotifyControl::kContinue;
            }
            void PostCreate() override
            {
                depthPriority = 0x0B;
                AddInputContext(InputContextID::kBasicMenuNav);
                AddInputContext(InputContextID::kLeftThumbstick);
                AddInputContext(InputContextID::kRightThumbstick);
                AddInputContext(InputContextID::kVirtualController);
            }
            // The movie imports the vanilla SettingsPanel event backend.
            bool UseEventDispatcher() override { return true; }
            void MapCodeObjectFunctions() override
            {
                RegisterNativeFunction("updateFit", 1);
                RegisterNativeFunction("close", 2);
                RegisterNativeFunction("japanese", 3);
            }
            bool ShouldHandleEvent(const RE::InputEvent* event) override
            {
                if (event) {
                    std::scoped_lock lock(m_lock);
                    using Device = RE::InputEvent::DeviceType;
                    using Type = RE::InputEvent::EventType;
                    const bool pad = event->deviceType == Device::kGamepad;
                    if (pad && event->eventType == Type::kThumbstick) {
                        const auto& stick = static_cast<const RE::ThumbstickEvent&>(*event);
                        if (m_controls.Stick(stick.idCode == 0x0C, stick.x, stick.y, m_result.marker,
                            Fit::PanelInput::Clock::now())) return false;
                    } else if (pad && event->eventType == Type::kDeviceConnect) {
                        m_controls.SelectDevice(false);
                    } else if (event->eventType == Type::kButton &&
                        (pad || event->deviceType == Device::kKeyboard || event->deviceType == Device::kMouse)) {
                        const auto& button = static_cast<const RE::ButtonEvent&>(*event);
                        m_controls.Button(pad, button.value, button.heldDownSecs);
                    } else if (event->deviceType == Device::kMouse && event->eventType == Type::kMouseMove) {
                        const auto& mouse = static_cast<const RE::MouseMoveEvent&>(*event);
                        m_controls.MouseMove(mouse.deltaX, mouse.deltaY);
                    }
                }
                return RE::GameMenuBase::ShouldHandleEvent(event);
            }
            void Call(const RE::Scaleform::GFx::FunctionHandler::Params& params) noexcept override;
            void Unk_0B() override
            {
                if (m_stopped) return;
                try { Tick(); }
                catch (...) { Fail("error updating helmet preview"); }
            }
            void OnRemovedFromMenuStack() override
            {
                m_stopped = true;
                Release();
                RE::GameMenuBase::OnRemovedFromMenuStack();
            }

        private:
            void Tick();
            void Release();
            void Fail(const char* reason);
            Fit::Result Poll(Fit::Input input);

            // Movie and input callbacks exchange only plain data with the menu tick.
            std::mutex m_lock;
            Fit::PanelInput m_controls;
            Fit::InputQueue m_input;
            Fit::Result m_result;
            std::uint64_t m_worldEpoch{};
            RE::BSFixedString m_name;
            struct Doll;
            Doll* m_doll{};
            unsigned m_wait{}, m_readyFrames{};
            const bool m_rebuild{ API::TakeThumbnailRebuild() };
            bool m_attached{}, m_stopped{};
        };

        // MenuPaperDoll / BSMenu3D layouts from Xenobiology's CreatureStage (Steam 1.16.244).
        // Leave CreateMenuActor and CopyPlayerInventory entirely to the game.
        struct Scene
        {
            std::byte pad00[0x18];
            RE::NiCamera* camera;
            std::byte pad20[0x14];
            std::uint8_t composite;
        };
        struct SceneDesc
        {
            float scale{ 1.0F }, fov{};
            const void* name{}; // pooled BSFixedString entry, not the character buffer
            std::uint32_t color{ 0xFFFFFF }, flags{};
        };
        static_assert(sizeof(SceneDesc) == 0x18 && offsetof(Scene, composite) == 0x34);

        std::uintptr_t Scenes(RE::IMenu& menu)
        {
            return reinterpret_cast<std::uintptr_t>(&menu) + 0x98;
        }

        bool FrameCamera(Scene& scene, RE::NiAVObject* root, const Fit::View& view, const Fit::Input& input, Fit::Result& result)
        {
            auto& camera = *scene.camera;
            const auto& f = camera.viewFrustum;
            const float tx = (f.right - f.left) * 0.5F, ty = (f.top - f.bottom) * 0.5F;
            if (!(tx > 0 && ty > 0 && view.width > 0)) return false;
            // Match the opening in the ShowAll 1920x1080 movie.
            const float unit = std::min(tx / 960.F, ty / 540.F);
            const auto& picker = result.panel.picker;
            const bool grid = picker.open;
            constexpr float width = 920.F;
            const float centerX = grid ? 960.F : 1336.F;
            const float centerY = grid ? 540.F : 528.F;
            const float distance = std::clamp(grid ? 0.92F / (1920.F * unit) : view.width / (width * unit * input.zoom), 0.45F, 10.F);
            const float az = view.azimuth + (grid ? 0.F : input.orbit);
            const RE::NiPoint3 forward{ -std::cos(az), -std::sin(az), 0 };
            const RE::NiPoint3 up{ 0, 0, 1 };
            const RE::NiPoint3 right{ forward.y, -forward.x, 0 };
            // Stay in the doll's lighting at torso height, just beside its silhouette.
            RE::NiPoint3 focus{ view.x, view.y, view.z };
            if (grid) focus = focus - right * 0.94F + up * 0.24F;
            const auto pos = focus - (forward + right * ((centerX - 960.F) * unit) - up * ((centerY - 540.F) * unit)) * distance;
            if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return false;
            if (picker.Visible()) {
                // Match the transparent apertures in FitPanel and HelmetGrid.
                // Keep the small selector in front of the doll even at high zoom.
                const auto layout = Fit::Layout(result.panel);
                const float depth = grid ? distance : std::min(0.55F, distance * 0.45F);
                for (unsigned i = 0; i < (grid ? 12u : 1u); ++i) {
                    if (!picker.choices[i].ready || picker.choices[i].image[0]) continue;
                    const float x = grid ? layout.CenterX(i) : 192.F;
                    const float y = grid ? layout.CenterY(i) : 178.F;
                    const auto center = pos + (forward + right * ((x - 960.F) * unit) - up * ((y - 540.F) * unit)) * depth;
                    // Match each tile's sight line, including the off-axis selector.
                    const float horizontal = (x - 960.F) * unit;
                    const auto tileRight = (right - forward * horizontal) * (1.F / std::sqrt(1.F + horizontal * horizontal));
                    HipPreview::PlaceThumbnail(root, i, {center.x, center.y, center.z,
                        (grid ? 188.F * layout.scale : 113.F) * depth * unit, tileRight.x, tileRight.y});
                }
            }
            if (!grid && view.marker) {
                const auto d = RE::NiPoint3{ view.markerX, view.markerY, view.markerZ } - pos;
                const float depth = d.x * forward.x + d.y * forward.y;
                if (depth > 0.05F) {
                    result.markerX = 960.F + (d.x * right.x + d.y * right.y) / (depth * unit);
                    result.markerY = 540.F - d.z / (depth * unit);
                }
            }
            camera.viewFrustum.near = 0.05F;
            camera.local.rotate[0] = { forward.x, forward.y, forward.z, 0.F };
            camera.local.rotate[1] = { up.x, up.y, up.z, 0.F };
            camera.local.rotate[2] = { right.x, right.y, right.z, 0.F };
            camera.local.translate = pos;
            camera.local.scale = 1.F;
            alignas(16) RE::NiUpdateData data{};
            static_assert(sizeof(data) == 0x60 && offsetof(RE::NiUpdateData, flags) == 0x38);
            auto* cam = &camera;
            std::memcpy(reinterpret_cast<std::byte*>(&data) + 8, &cam, sizeof(cam));
            data.flags = 1;
            camera.UpdateWorldData(&data);
            camera.Update(&data);
            static REL::Relocation<void (*)(Scene*)> refresh{ REL::ID(130596) };
            refresh(&scene);
            return true;
        }
    }

    struct HelmetFitMenu::Doll
    {
        std::byte pad00[0x60];
        Scene* scene;
        std::byte pad68[0x48];
        RE::Actor* actor;
        std::byte padB8[0xC];
        std::uint8_t state;
        std::byte padC5[0xEB];
    };

    void RegisterHelmetFitMenu()
    {
        auto* ui = RE::UI::GetSingleton();
        const auto name = HelmetFitMenu::MENU_NAME.data();
        if (!ui || ui->IsMenuRegistered(RE::BSFixedString(name))) {
            REX::WARN("[HelmetFitMenu] cannot register menu");
            return;
        }
        ui->RegisterMenu(name, +[]() -> RE::Scaleform::Ptr<RE::IMenu> {
            return RE::Scaleform::Ptr<RE::IMenu>{ new HelmetFitMenu() };
        }, true);
        REX::INFO("[HelmetFitMenu] registered={}", ui->IsMenuRegistered(RE::BSFixedString(name)));
    }

    Fit::Result HelmetFitMenu::Poll(Fit::Input input)
    {
        std::scoped_lock lock(m_lock);
        m_input.Poll(input, m_result.ready);
        if (m_input.Busy()) m_result.busy = true;
        auto result = m_result;
        result.gamepad = m_controls.Gamepad();
        m_result.changed = false;
        return result;
    }

    void HelmetFitMenu::Call(const RE::Scaleform::GFx::FunctionHandler::Params& params) noexcept try
    {
        using Value = RE::Scaleform::GFx::Value;
        if (!params.ret || !params.movie || !params.movie->asMovieRoot) return;
        const auto id = reinterpret_cast<std::uintptr_t>(params.userData);
        if (id == 3) {
            *params.ret = Value(API::UseJapaneseLabels());
            return;
        }
        if (id == 2) {
            if (params.argCount && params.args[0].IsString())
                REX::ERROR("[HelmetFitMenu] movie failed: {}", params.args[0].GetString());
            if (auto* queue = RE::UIMessageQueue::GetSingleton())
                queue->AddMessage(RE::BSFixedString(MENU_NAME.data()), RE::UI_MESSAGE_TYPE::kHide);
            return;
        }
        if (id != 1 || params.argCount != 6) return;
        const auto number = [&](unsigned slot, double limit) {
            const auto& arg = params.args[slot];
            const double v = arg.IsNumber() ? arg.GetNumber() : arg.IsInt() ? double(arg.GetInt()) :
                arg.IsUInt() ? double(arg.GetUInt()) : 0.;
            return static_cast<float>(std::isfinite(v) ? std::clamp(v, -limit, limit) : 0.);
        };
        const auto result = Poll({ number(0, 1.e6), number(1, 2.), static_cast<int>(number(2, 65535.)),
            number(3, 1.), number(4, 1.), static_cast<int>(number(5, 65535.)) });
        auto* root = params.movie->asMovieRoot.get();
        const auto Text = [](Value& out, const char* key, const char* text) { out.SetMember(key, Value(text)); };
        root->CreateObject(params.ret);
        auto& out = *params.ret;
        out.SetMember("ready", Value(result.ready));
        out.SetMember("failed", Value(result.failed));
        out.SetMember("busy", Value(result.busy));
        out.SetMember("gamepad", Value(result.gamepad));
        out.SetMember("marker", Value(result.marker));
        if (!result.ready) return;
        out.SetMember("mx", Value(double(result.markerX)));
        out.SetMember("my", Value(double(result.markerY)));
        if (!result.changed) return;
        const auto& panel = result.panel;
        Text(out, "subject", panel.subject);
        Text(out, "detail", panel.detail);
        Text(out, "status", panel.status);
        Text(out, "help", panel.help);
        Value list;
        root->CreateArray(&list);
        for (const auto& control : panel.controls) {
            if (!*control.label) break;
            Value item;
            root->CreateObject(&item);
            Text(item, "label", control.label);
            Text(item, "value", control.value);
            item.SetMember("primary", Value(double(control.primary)));
            item.SetMember("secondary", Value(double(control.secondary)));
            item.SetMember("enabled", Value(control.enabled));
            list.PushBack(item);
        }
        out.SetMember("controls", list);
        const auto& picker = panel.picker;
        if (picker.Visible()) {
            Value data, choices;
            root->CreateObject(&data);
            data.SetMember("open", Value(picker.open));
            data.SetMember("page", Value(double(picker.page)));
            data.SetMember("pages", Value(double(picker.pages)));
            data.SetMember("previous", Value(double(picker.previous)));
            data.SetMember("next", Value(double(picker.next)));
            data.SetMember("close", Value(double(picker.close)));
            data.SetMember("busy", Value(picker.busy));
            data.SetMember("standalone", Value(picker.maintenance));
            if (picker.open) {
                const auto layout = Fit::Layout(panel);
                data.SetMember("columns", Value(double(layout.columns)));
                data.SetMember("rows", Value(double(layout.rows)));
                data.SetMember("left", Value(double(layout.left)));
                data.SetMember("top", Value(double(layout.top)));
                data.SetMember("scale", Value(double(layout.scale)));
            }
            root->CreateArray(&choices);
            for (const auto& choice : picker.choices) {
                if (!*choice.label) break;
                Value item;
                root->CreateObject(&item);
                Text(item, "label", choice.label);
                item.SetMember("command", Value(double(choice.command)));
                item.SetMember("selected", Value(choice.selected));
                item.SetMember("ready", Value(choice.ready));
                item.SetMember("failed", Value(choice.failed));
                if (*choice.image) Text(item, "image", choice.image);
                choices.PushBack(item);
            }
            data.SetMember("choices", choices);
            out.SetMember("picker", data);
        }
    } catch (...) {
        // The movie can request the entire panel again after a failed conversion.
        try {
            std::scoped_lock lock(m_lock);
            m_result.changed = true;
        } catch (...) {}
    }

    void HelmetFitMenu::Release()
    {
        if (!m_doll) return;
        HipPreview::Close();
        if (m_attached) {
            static REL::Relocation<void (*)(std::uintptr_t)> clear{ REL::ID(91357) };
            clear(Scenes(*this));
        }
        // Engine scalar deleting destructor drops the cell, actor and scene.
        using Destroy = void* (*)(Doll*, std::uint32_t);
        (*reinterpret_cast<Destroy**>(m_doll))[0](m_doll, 1);
        m_doll = nullptr;
        m_attached = false;
    }

    void HelmetFitMenu::Fail(const char* reason)
    {
        REX::WARN("[HelmetFitMenu] {} (state {})", reason, m_doll ? int(m_doll->state) : -1);
        m_stopped = true;
        Release();
        std::scoped_lock lock(m_lock);
        m_input = {};
        m_result = { false, true };
    }

    void HelmetFitMenu::Tick()
    {
        auto* ui = RE::UI::GetSingleton();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell || !ui || ui->IsMenuOpen("MainMenu") || ui->IsMenuOpen("LoadingMenu"))
            return Fail("requires loaded player");
        if (!m_doll) {
            static_assert(sizeof(Doll) == 0x1B0 && offsetof(Doll, actor) == 0xB0 && offsetof(Doll, state) == 0xC4);
            const auto record = REL::ID(909458).address();
            const auto* cell = *reinterpret_cast<RE::TESForm**>(record + 0x48);
            if (!cell || cell->GetFormType() != RE::FormType::kCELL) return Fail("missing render cell");
            auto* manager = RE::MemoryManager::GetSingleton();
            auto* memory = manager ? manager->Allocate(sizeof(Doll), 16, false) : nullptr;
            if (!memory) return Fail("allocation failed");
            m_name = "SuitProtocolHelmetFit";
            SceneDesc desc{};
            std::memcpy(&desc.name, &m_name, sizeof(desc.name));
            std::memset(memory, 0, sizeof(Doll));
            static REL::Relocation<void* (*)(void*, std::uintptr_t, void*, SceneDesc*, std::uint8_t)> create{ REL::ID(91208) };
            create(memory, record, nullptr, &desc, std::uint8_t{});
            m_doll = static_cast<Doll*>(memory);
        }
        static REL::Relocation<void (*)(Doll*)> update{ REL::ID(91213) };
        update(m_doll);
        auto* actor = m_doll->actor;
        auto* scene = m_doll->scene;
        // Primary vfptr installed by CreateMenuActor (91215), not an Actor
        // or PlayerCharacter. Check before touching any menu-only fields.
        static const auto menuActorTable = REL::ID(442273).address();
        if (actor && (actor == player || *reinterpret_cast<const std::uintptr_t*>(actor) != menuActorTable))
            return Fail("expected a separate menu actor");
        RE::NiPointer<RE::NiAVObject> root;
        if (actor && m_doll->state >= 2) {
            const auto loaded = actor->loadedData.LockRead();
            if (*loaded) root = (*loaded)->data3D;
        }
        if (m_doll->state != 3 || !actor || !scene || !scene->camera) {
            ++m_wait;
            if (actor && m_doll->state == 2) {
                static_assert(offsetof(RE::Actor, actorState2) == 0xFC);
                const auto load = actor->actorState2 & 7u;
                if (m_wait == 15 || m_wait == 120 || m_wait == 360) {
                    REX::INFO("[HelmetFitMenu] frame={} load={} root={} scene={} camera={}",
                        m_wait, load, bool(root), bool(scene), bool(scene && scene->camera));
                }
                // On reopening, the worker can leave the actor at 2 even with
                // a complete skeleton. Advance only our private doll, never the
                // actor's shared load flags. The native update already ran above.
                if (Fit::SkeletonReady(load, root && root->GetObjectByName(RE::BSFixedString("C_Hips")), m_readyFrames)) {
                    REX::INFO("[HelmetFitMenu] completing private doll with skeleton, load={}", load);
                    m_doll->state = 3;
                }
            }
            if (m_wait > 600) Fail("load timed out");
            return;
        }
        if (!root) return Fail("missing menu skeleton");
        if (!m_attached) {
            // MenuPaperDoll::Update (91213) compares MenuActor::GetMask
            // (91206) to the requested mask, updates the private process and
            // calls ApplyApparelVisibility. Let it do that on the next tick.
            if (!actor->currentProcess || !actor->currentProcess->middleHigh)
                return Fail("missing menu actor process");
            auto& apparel = *reinterpret_cast<Fit::MenuApparel*>(actor);
            if (!apparel.Request(0x05)) { // Show suit and pack, leaving the head clear.
                if (++m_wait > 600) Fail("apparel visibility timed out");
                return;
            }
        }
        Fit::Input input;
        Fit::View view{};
        Fit::Result result{};
        {
            std::scoped_lock lock(m_lock);
            input = m_input.Take();
            m_controls.Move(input, m_result.marker, Fit::PanelInput::Clock::now());
        }
        bool saved{};
        const auto settings = API::CurrentSettings();
        if (!RuntimeService::Get().WithPreviewPlayer(m_worldEpoch, [&](StarfieldRuntime& runtime) {
                if (m_rebuild) return HipPreview::Rebuild(runtime, root.get(), settings.showUnownedHelmets, view, result.panel);
                return HipPreview::Edit(runtime, root.get(), settings, input, view, result.panel, saved);
            }))
            return Fail("helmet fit unavailable");
        if (saved) API::NotifyFitSaved();
        if (!m_attached) {
            static REL::Relocation<void (*)(std::uintptr_t, Scene**)> push{ REL::ID(44195) };
            static REL::Relocation<void (*)(Doll*)> clearColor{ REL::ID(91212) };
            push(Scenes(*this), &m_doll->scene);
            clearColor(m_doll);
            scene->composite = 1;
            m_attached = true;
            REX::INFO("[HelmetFitMenu] menu actor ready, {} frames", m_wait);
        }
        if (!FrameCamera(*scene, root.get(), view, input, result)) return Fail("invalid camera");
        result.ready = true;
        result.marker = view.marker && !result.panel.picker.open;
        std::scoped_lock lock(m_lock);
        result.busy = m_input.Busy();
        static_assert(std::has_unique_object_representations_v<Fit::Panel>);
        result.changed = !m_result.ready || m_result.changed ||
            std::memcmp(&result.panel, &m_result.panel, sizeof(result.panel)) != 0;
        m_result = result;
    }
}
