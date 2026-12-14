#include "Integration/AstroNAV.h"
#include "Core/AstroNAVState.h"
#include "Util/Clock.h"

#include "RE/I/IMenu.h"
#include "RE/S/ScaleformGFxASMovieRootBase.h"
#include "RE/S/ScaleformGFxFunctionHandler.h"
#include "RE/S/ScaleformGFxValue.h"

#include <memory>

namespace SuitProtocol::AstroNAV
{
    namespace
    {
        using namespace RE::Scaleform::GFx;
        HelmetSignal g_helmet;

        bool Resolve(ASMovieRootBase& root, Value& display, const char* name, Value& result)
        {
            Value info, domain, known;
            const Value key(name);
            return (display.GetMember("loaderInfo", &info) && info.IsObject() &&
                    info.GetMember("applicationDomain", &domain) && domain.IsObject() &&
                    domain.Invoke("hasDefinition", &known, &key, 1) && known.IsBoolean() && known.GetBoolean() &&
                    domain.Invoke("getDefinition", &result, &key, 1) && result.IsObject()) ||
                   (root.GetVariable(&result, name) && result.IsObject());
        }

        bool FindProvider(ASMovieRootBase& root, Value& display, Value& provider)
        {
            Value manager, ready;
            // Only observe an existing watch. Starting one during menu setup
            // can synchronously reenter the data shuttle.
            const Value args[]{ "EnvironmentEffectsData", false };
            return Resolve(root, display, "Shared.AS3.Data.BSUIDataManager", manager) &&
                   manager.Invoke("GetDataFromClient", &provider, args, 2) && provider.IsObject() &&
                   provider.GetMember("dataReady", &ready) && ready.IsBoolean() && ready.GetBoolean();
        }

        double Protection(const Value& data)
        {
            Value value;
            if (!data.GetMember("fSoakDamagePct", &value)) return 0.0;
            if (value.IsNumber()) return value.GetNumber();
            if (value.IsInt()) return value.GetInt();
            if (value.IsUInt()) return value.GetUInt();
            return 0.0;
        }

        // UIDataFromClient holds the live payload. Never write to it, even
        // temporarily. Preserve hazard arrays and any other provider fields.
        struct CopyPayload final : Value::ObjectVisitor
        {
            Value copy;
            bool ok{ true };

            void Visit(const char* name, const Value& value) override
            {
                if (name && ok) ok = copy.SetMember(name, value);
            }
        };

        bool DispatchStowed(ASMovieRootBase& root, Value& provider, Value& data)
        {
            CopyPayload payload;
            root.CreateObject(&payload.copy);
            if (!payload.copy.IsObject()) return false;
            data.VisitMembers(&payload);
            if (!payload.ok || !payload.copy.HasMember("fSoakDamagePct") ||
                !payload.copy.SetMember("fSoakDamagePct", Value(0.0))) return false;

            // Both movies require a typed FromClientDataEvent. Using their
            // classes keeps AstroNAV's own boot, alert and scanner logic active.
            Value shadow, event, sample, result;
            root.CreateObject(&shadow, "Shared.AS3.Data.UIDataFromClient", &payload.copy, 1);
            const Value silent(false);
            if (!shadow.IsObject() || !shadow.Invoke("SetReady", nullptr, &silent, 1)) return false;
            root.CreateObject(&event, "Shared.AS3.Data.FromClientDataEvent", &shadow, 1);
            return event.IsObject() && event.GetMember("data", &sample) && sample.IsObject() &&
                   sample.HasMember("fSoakDamagePct") && Protection(sample) == 0.0 &&
                   provider.Invoke("dispatchEvent", &result, &event, 1) && result.IsBoolean() && result.GetBoolean();
        }

        class Listener final : public FunctionHandler
        {
        public:
            bool Attach(ASMovieRootBase& root, Value& display)
            {
                Value args[]{ "enterFrame", Value{} };
                root.CreateFunction(&args[1], this, &m_frameTag);
                return display.Invoke("addEventListener", nullptr, args, 2);
            }

            void Call(const Params& params) noexcept override try
            {
                if (m_state.forwarding || !params.movie || !params.movie->asMovieRoot ||
                    !params.args || !params.argCount || !params.args[0].IsObject()) return;
                auto& root = *params.movie->asMovieRoot;
                auto& event = params.args[0];
                const auto signal = g_helmet.Read();
                if (params.userData == &m_frameTag) {
                    if (m_state.NeedsRefresh(signal)) Refresh(root, event, signal);
                    return;
                }
                if (!HelmetSignal::Hidden(signal)) return;
                Value data, provider;
                if (!event.GetMember("data", &data) || !data.IsObject() ||
                    !event.GetMember("currentTarget", &provider) || !provider.IsObject()) return;
                if (m_state.Replace(signal, Protection(data), [&] {
                    const bool sent = DispatchStowed(root, provider, data);
                    if (!sent && !m_warned) {
                        m_warned = true;
                        REX::WARN("[AstroNAV] could not dispatch the helmet display event, keeping the original data");
                    }
                    return sent;
                })) {
                    event.Invoke("stopImmediatePropagation");
                }
            } catch (...) {
                REX::WARN("[AstroNAV] listener failed, leaving the original event intact");
            }

        private:
            void Refresh(ASMovieRootBase& root, Value& event, std::uint32_t signal)
            {
                if (!m_state.BeginRefresh(signal, Util::NowSeconds())) return;
                Value display, provider;
                if (!event.GetMember("currentTarget", &display) || !display.IsObject() ||
                    !FindProvider(root, display, provider)) return;
                const bool first = !m_state.subscribed;
                if (first) {
                    // BSUIDataManager.Subscribe uses priority zero.
                    Value args[]{ "change", Value{}, false, 100 };
                    root.CreateFunction(&args[1], this);
                    if (!provider.Invoke("addEventListener", nullptr, args, 4)) return;
                    m_state.subscribed = true;
                }
                // A presentation change needn't cause a game data event.
                // DispatchChange reads the latest real sample on reseal.
                if (!provider.Invoke("DispatchChange")) return;
                m_state.Refreshed(first);
            }

            MovieState m_state;
            bool m_warned{};
            int m_frameTag{};
        };

        const char* VisorClass(const char* menu)
        {
            if (menu && !_stricmp(menu, "HUDMenu")) return "visor.VisorManager";
            if (menu && !_stricmp(menu, "MonocleMenu")) return "visor.MonocleStyle";
            return nullptr;
        }

        void OnMovie(RE::IMenu* menu) noexcept try
        {
            if (!menu || !menu->uiMovie || !menu->uiMovie->asMovieRoot) return;
            const char* name = VisorClass(menu->menuName.c_str());
            if (!name) name = VisorClass(menu->GetName());
            if (!name) return;
            auto& root = *menu->uiMovie->asMovieRoot;
            Value display, definition;
            const auto* path = menu->GetRootPath();
            if (menu->menuObj.IsDisplayObject()) display = menu->menuObj;
            else if (!(path && root.GetVariable(&display, path) && display.IsDisplayObject()) &&
                     !(root.GetVariable(&display, "root1") && display.IsDisplayObject())) return;
            if (display.HasMember("OnSuitProtocolHelmetState") || !Resolve(root, display, name, definition)) return;

            // The movie owns the AS functions. Keep no UI handles across frames.
            const auto release = [](Listener* listener) { listener->Release(); };
            std::unique_ptr<Listener, decltype(release)> listener{ new Listener(), release };
            const bool armed = listener->Attach(root, display);
            REX::INFO("[AstroNAV] detected {}, helmet listener installed={}", name, armed);
        } catch (...) {
            REX::WARN("[AstroNAV] could not install the helmet listener");
        }
    }

    void Install()
    {
        if (const auto* menus = SFSE::GetMenuInterface()) menus->Register(OnMovie);
    }

    void Publish(bool equipped, bool sealed, bool force) noexcept { g_helmet.Publish(equipped, sealed, force); }
    void Reset() noexcept { g_helmet.Reset(); }
}
