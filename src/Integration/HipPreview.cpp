#include "Integration/HipPreview.h"
#include "Integration/HipPreviewPanel.h"
#include "Core/HelmetThumbnail.h"
#include "Integration/ThumbnailCapture.h"
#include "RE/T/TESDataHandler.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/HipFitStore.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Util/SceneGraph.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>

namespace SuitProtocol
{
    namespace
    {
        // Only the helmet fit menu tick owns the preview. Never retain pointers
        // into the inventory list or the gameplay skeleton.
        std::optional<HipPreview> preview;
        using enum HipPreviewPanel::Command;

        // One inventory walk per editor. Prefer the worn stack over other copies.
        struct Asset
        {
            RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
            std::string file, image;
            std::shared_ptr<Thumbnail::CacheCheck> check;
            bool checked{};
        };
        using Assets = std::unordered_map<std::uint32_t, Asset>;

        void BuildCatalog(HelmetPicker& picker, Assets& assets, RE::Actor& actor,
            std::uint32_t equipped, const std::string& equippedName)
        {
            using namespace RuntimeDetail;
            if (equipped) picker.Add(equipped, equippedName.empty() ? "Helmet" : equippedName, true);
            auto* space = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
            auto* helmet = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
            auto* body = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
            auto add = [&](RE::TESObjectARMO* armor, bool owned) {
                if (!armor || armor->IsDeleted() || armor->formID == equipped ||
                    (!owned && (armor->formID >> 24) == 0xFF) ||
                    (!(space && armor->HasKeyword(space)) && !(helmet && armor->HasKeyword(helmet))) ||
                    (body && armor->HasKeyword(body))) return false;
                const auto* path = armor->worldModels[0].model.c_str();
                if (!path || !*path || IsSuitContainerModel(path)) return false;
                const char* name = armor->GetFullName();
                return name && *name && picker.Add(armor->formID, name, owned);
            };
            actor.ForEachInventoryItem([&](const RE::BGSInventoryItem& item) {
                if (auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    if (armor->formID == equipped || add(armor, true)) {
                        const auto [entry, first] = assets.try_emplace(armor->formID);
                        if (first || item.IsEquipped()) entry->second.instance = item.instanceData;
                    }
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            if (auto* data = picker.IncludesUnowned() ? RE::TESDataHandler::GetSingleton() : nullptr) {
                auto& armors = data->formArrays[std::to_underlying(RE::FormType::kARMO)];
                RE::BSAutoReadLock lock(armors.lock);
                for (const auto& form : armors.formArray) {
                    if (form) add(form->As<RE::TESObjectARMO>(), false);
                }
            }
            picker.Finish(equipped);
            REX::INFO("[HipPreview] picker count={} showUnowned={}", picker.Count(), picker.IncludesUnowned());
        }

        struct Tile
        {
            RE::NiPointer<RE::NiAVObject> model;
            // Some ground models have no bound until their first render. Fall
            // back to the measured Constellation centre in ground-model space.
            RE::NiPoint3 center{0.F, 0.009F, 0.143F};
            float diameter{0.44F};
            std::uint32_t form{};
            std::optional<ModelPlacement> lastParent;
            Asset* asset{}; // Stable until the owning editor closes.
            bool attempted{};

            void Clear()
            {
                if (model && model->parent) Util::DetachChild(model->parent, model.get());
                model.reset();
                form = 0;
                lastParent.reset();
                asset = nullptr;
                attempted = false;
                center = {0.F, 0.009F, 0.143F};
                diameter = 0.44F;
            }

            void CheckImage(bool refresh)
            {
                auto& data = *asset;
                if (data.check) {
                    const auto state = data.check->load();
                    if (state == Thumbnail::CacheState::Pending) return;
                    if (state == Thumbnail::CacheState::Hit) {
                        data.image = std::string(Thumbnail::Directory) + data.file;
                        REX::DEBUG("[HipPreview] DDS hit {:08X} {}", form, data.file);
                    }
                    data.check.reset();
                    data.checked = true;
                    return;
                }
                data.checked = true;
                auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(form);
                if (!armor) return;
                const char* path = armor->worldModels[0].model.c_str();
                if (!path || !*path) return;
                data.file = Thumbnail::Filename(HipFitStore::Identify(0, form).helmet, path, bool(data.instance));
                if (data.file.empty() || refresh) return;
                data.check = Thumbnail::CheckCache(std::string(Thumbnail::Directory) + data.file);
                data.checked = false;
            }

            void Load(RE::NiNode* parent, const RE::Actor& wearer)
            {
                attempted = true;
                auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(form);
                if (!armor) return;
                const char* path = armor->worldModels[0].model.c_str();
                if (!path || !*path || Grip::HasSkinnedGroundModel(path, Grip::GroundCheck::Thumbnail)) return;
                RE::NiPointer<RE::NiAVObject> clone;
                if (!Util::CreateEquippedHelmetVisual(armor, clone)) return;
                ApplyHelmetAppearance(clone, *armor, asset->instance.get(), wearer);
                clone->local.MakeIdentity();
                if (!Util::UpdateOwnedVisual(clone.get(), nullptr)) return;
                const auto& bound = clone->worldBound;
                if (bound.radius > 0.04F && bound.radius < 1.5F &&
                    std::isfinite(bound.center.x + bound.center.y + bound.center.z)) {
                    center = bound.center;
                    diameter = bound.radius * 2.F;
                }
                clone->name = "SuitProtocol_PickerHelmet";
                if (Util::AttachChild(parent, clone.get())) model = std::move(clone);
            }

            void Place(RE::NiAVObject* root, const Fit::Thumbnail& target)
            {
                using namespace RuntimeDetail;
                if (!model || !model->parent) return;
                // The ground model faces +Y. Aim the visor towards the camera,
                // then turn it 25 degrees so its silhouette is visible too.
                const float c = -target.rightX * 0.9063F + target.rightY * 0.4226F;
                const float s = -target.rightY * 0.9063F - target.rightX * 0.4226F;
                const float scale = target.diameter / diameter;
                const ModelPlacement world{ {c,-s,0, s,c,0, 0,0,1},
                    { target.x - scale * (c * center.x - s * center.y),
                      target.y - scale * (s * center.x + c * center.y), target.z - scale * center.z }, scale };
                const auto parent = PlacementFromTransform(model->parent->world);
                if (auto local = RelativeHelmetPlacement(world, parent)) {
                    if (lastParent == parent && *local == PlacementFromTransform(model->local)) return;
                    model->local = TransformFromPlacement(*local);
                    lastParent.reset();
                    if (Util::UpdateOwnedVisual(model.get(), root)) lastParent = parent;
                }
            }
        };

        struct Editor : HipFitDraft
        {
            explicit Editor(bool showUnowned) : picker(showUnowned) {}
            HelmetPicker picker;
            Assets assets;
            std::array<Tile, HelmetPicker::PageSize> tiles{};
            std::string notice;
            HipFit displayed{};
            std::array<std::string, 3> values;
            std::string angle, tilt;
            bool confirming{};

            std::shared_ptr<Thumbnail::Page> capture;
            std::shared_ptr<Thumbnail::CaptureDevice> device;
            Thumbnail::Settle stable;
            bool attemptedCapture{};
            int updated{}, cacheable{};
            std::string cacheStatus;

            // Reformat only when the value behind a row changes.
            static std::string_view Value(std::string& text, int& shown, int value, std::string_view unit)
            {
                if (text.empty() || shown != value) {
                    text = value ? std::format("{:+} {}", value, unit) : std::format("0 {}", unit);
                    shown = value;
                }
                return text;
            }

            std::string_view AxisValue(unsigned axis) { return Value(values[axis], displayed.mm[axis], draft.mm[axis], "mm"); }
            std::string_view AngleValue() { return Value(angle, displayed.clipAngleDeg, draft.clipAngleDeg, "deg"); }
            std::string_view TiltValue() { return Value(tilt, displayed.helmetTiltDeg, draft.helmetTiltDeg, "deg"); }

            void ShowProgress()
            {
                cacheStatus = std::format("Rebuilding thumbnails   {} / {}", picker.page * HelmetPicker::PageSize, picker.Count());
            }

            void CancelCapture()
            {
                if (capture) capture->cancellation.request_stop();
                capture.reset();
                stable = {};
                attemptedCapture = false;
            }

            ~Editor()
            {
                CancelCapture();
                for (auto& tile : tiles) tile.Clear();
            }

            // Change pages only between ticks, before the menu and camera read
            // the next set of slots. A failed page never erases previous files.
            void PollCapture()
            {
                if (!attemptedCapture || (capture && !capture->done)) return;
                const bool unavailable = capture && capture->unavailable;
                if (capture) {
                    REX::INFO("[HipPreview] DDS saved={} error='{}'", capture->saved, capture->error);
                    if (picker.rebuilding) updated += capture->saved;
                    else if (!unavailable && capture->error.empty()) {
                        // No need to ask the worker again on a return visit.
                        // Page changes cancel the request before it reaches here.
                        for (auto& tile : tiles) if (tile.model) tile.asset->file.clear();
                    }
                    capture.reset();
                }
                if (!picker.rebuilding) return;
                if (unavailable) {
                    picker.rebuilding = false;
                    cacheStatus = "Couldn't capture the game window.";
                    return;
                }
                if (picker.AdvanceRebuild()) {
                    CancelCapture();
                    ShowProgress();
                    return;
                }
                cacheStatus = !cacheable ? "These helmets use live previews." :
                    updated ? std::format("Updated {} of {}. Restart Starfield to see the new thumbnails.", updated, cacheable) :
                    "Couldn't update any thumbnails.";
                REX::INFO("[HipPreview] {}", cacheStatus);
            }

            void CachePage(const Fit::Panel& panel)
            {
                if (!picker.open || attemptedCapture) return;
                bool needed = false;
                int eligible = 0;
                for (const auto& tile : tiles) {
                    if (!tile.form || !tile.asset->image.empty()) continue;
                    if (!tile.attempted) return;
                    if (tile.asset->file.empty()) continue;
                    ++eligible;
                    if (tile.model) needed = true;
                }
                if (needed && !stable.Ready(std::chrono::steady_clock::now(), picker.rebuilding)) return;
                attemptedCapture = true;
                if (picker.rebuilding) cacheable += eligible;
                if (!needed) return;
                auto page = std::make_shared<Thumbnail::Page>();
                page->layout = Fit::Layout(panel);
                page->refresh = picker.rebuilding;
                unsigned count{};
                for (unsigned i = 0; i < tiles.size(); ++i) {
                    const auto& tile = tiles[i];
                    if (!tile.model || tile.asset->file.empty()) continue;
                    page->files[i] = tile.asset->file;
                    ++count;
                }
                capture = std::move(page);
                REX::INFO("[HipPreview] DDS capture={} page={} rebuild={}", count, picker.page, picker.rebuilding);
                try { Thumbnail::Capture(capture, device); }
                catch (const std::system_error& e) {
                    capture->error = e.what();
                    capture->unavailable = true;
                    capture->done = true;
                }
            }

            void Select(const HipFitKey& key)
            {
                Begin(HipFitStore::Resolve(key));
                confirming = false;
                notice.clear();
            }

            void Adjust(const Fit::Input& input, float direction, float width, bool clipped)
            {
                if (input.command || input.dx || input.dy) {
                    notice.clear();
                    if (input.command != Remove) confirming = false;
                }
                HipPreviewPanel::Adjust(*this, input.command, clipped);
                if (input.dx || input.dy) {
                    const float mm = width * 1000.F / input.zoom;
                    Drag(input.dx * mm, input.dy * mm, direction);
                }
            }

            void Apply(int command, const HipFitKey& key, bool& saved)
            {
                if (command == Discard) { Select(key); return; }
                const bool remove = command == Remove;
                if (remove) {
                    if (Dirty() || !baseline.CanReset()) return;
                    if (!confirming) {
                        confirming = true;
                        notice = baseline.scope == FitScope::Pair ? "Remove the saved fit for this helmet?" : "Remove your suit default?";
                        return;
                    }
                } else if (!Dirty() || (command != SaveSuit && command != SavePair) ||
                    (command == SaveSuit && baseline.scope == FitScope::Pair && !baseline.fromAuthor)) return;
                const auto scope = remove ? baseline.scope : command == SavePair ? FitScope::Pair : FitScope::Suit;
                if (!HipFitStore::Save(key, scope, remove ? nullptr : &draft)) {
                    notice = "Couldn't save. Check HipFits_Custom.json.";
                    return;
                }
                saved = true;
                Select(key);
                if (!remove) notice = scope == FitScope::Pair ? "Saved for this suit and helmet." : "Suit default saved.";
            }
        };
        std::optional<Editor> editor;

        using HipPreviewPanel::Label;

        void FrameHip(const RE::NiTransform& hips, Fit::View& view, bool left = false)
        {
            // Fixed framing relative to the body. Following the helmet would hide adjustments.
            const auto& right = hips.rotate[2]; // negative actor right
            const auto& back = hips.rotate[1];
            const float side = left ? -1.F : 1.F;
            const float x = -0.13F * side * right.x + 0.18F * back.x;
            const float y = -0.13F * side * right.y + 0.18F * back.y;
            view = { hips.translate.x + x, hips.translate.y + y, hips.translate.z - 0.12F,
                std::atan2(y, x) + 0.45F * side, 0.66F };
        }

        void DescribePicker(Editor& state, RE::NiNode* parent, const RE::Actor& wearer,
            Fit::Panel& panel)
        {
            const auto& source = state.picker;
            auto& picker = panel.picker;
            picker.open = source.open;
            picker.page = source.page;
            picker.pages = source.Pages();
            picker.close = HelmetPicker::Close;
            picker.previous = source.page > 0 ? HelmetPicker::Previous : 0;
            picker.next = source.page + 1 < source.Pages() ? HelmetPicker::Next : 0;
            // Never instantiate the entire catalog. Release off-page clones immediately
            // and amortize model loads over successive menu ticks.
            // Cache checks run off-thread. Limit model loads and new work per tick.
            int loaded = 0;
            using Clock = std::chrono::steady_clock;
            Clock::time_point deadline{};
            const auto budget = [&] {
                const auto now = Clock::now();
                if (deadline == Clock::time_point{}) deadline = now + std::chrono::microseconds(500);
                return now < deadline;
            };
            for (int i = 0; i < HelmetPicker::PageSize; ++i) {
                const int index = source.open ? source.Index(i) : (i == 0 ? source.selected : -1);
                auto& tile = state.tiles[i];
                if (index < 0) { if (tile.form) tile.Clear(); continue; }
                const auto& item = source.items[index];
                if (tile.form != item.form) {
                    tile.Clear();
                    tile.form = item.form;
                    tile.asset = &state.assets[item.form];
                }
                auto& choice = picker.choices[i];
                if (!tile.asset->checked && budget()) tile.CheckImage(source.rebuilding);
                if (!tile.asset->image.empty()) {
                    Label(choice.image, tile.asset->image);
                } else if (tile.asset->checked && !tile.attempted && loaded < 2 && budget()) {
                    ++loaded;
                    tile.Load(parent, wearer);
                    if (!tile.model) REX::WARN("[HipPreview] no thumbnail for {:08X}", item.form);
                }
                Label(choice.label, item.name);
                choice.command = HelmetPicker::Choose + index;
                choice.selected = index == source.selected;
                choice.ready = bool(tile.model) || !tile.asset->image.empty();
                choice.failed = tile.attempted && !tile.model;
            }
            state.CachePage(panel);
        }

        void Describe(Fit::Panel& panel, Editor& state, const HipFitKey& key,
            const std::string& suit, const std::string& helmet, bool clipped, bool pending)
        {
            const bool published = state.baseline.fromAuthor;
            const bool pair = !published && state.baseline.scope == FitScope::Pair;
            const bool automatic = state.baseline.scope == FitScope::Automatic;
            const bool dirty = state.Dirty();
            Label(panel.subject, suit);
            Label(panel.detail, state.picker.IsEquipped() ? "Equipped helmet" : "Preview only");
            Label(panel.status, key.suit.empty() ? "Can't save a fit for this spacesuit." :
                key.helmet.empty() ? "Can't save a fit for this helmet." :
                !state.notice.empty() ? state.notice.c_str() : pending ? "Checking fit..." :
                dirty ? "Unsaved changes" : published ?
                    (state.baseline.scope == FitScope::Pair ? "Default fit for this helmet" : "Default fit for this suit") :
                pair ? "Your fit for this helmet" :
                automatic ? "Automatic fit" : "Your suit default");
            Label(panel.help, clipped ? "Drag the ring to move the clip." : "Drag the ring to move the helmet.");
            auto add = [&](int index, std::string_view label, bool enabled, int primary, int secondary = 0,
                           std::string_view value = {}) {
                auto& item = panel.controls[index];
                Label(item.label, label);
                Label(item.value, value);
                item.enabled = enabled;
                item.primary = primary;
                item.secondary = secondary;
            };
            add(0, dirty ? "Save or discard changes first" : "Choose helmet", !dirty, HelmetPicker::Open, 0, helmet);
            constexpr const char* names[]{ "Horizontal position", "Height", "Suit clearance" };
            for (int i = 0; i < 3; ++i)
                add(i+1, names[i], true, Backward + 2*i, Forward + 2*i, state.AxisValue(i));
            const bool canSave = dirty && key.Valid() && !pending;
            int next = 4;
            if (clipped) {
                add(next++, "Clip side", true, ClipLeft, ClipRight, state.draft.leftClip ? "Left" : "Right");
                add(next++, "Clip angle", true, AngleLess, AngleMore, state.AngleValue());
                add(next++, "Helmet tilt", true, TiltLess, TiltMore, state.TiltValue());
            }
            if (!pair) add(next++, "Save as suit default", canSave, SaveSuit);
            add(next++, "Save for this suit and helmet", canSave, SavePair);
            add(next++, "Discard changes", dirty, Discard);
            if (state.baseline.CanReset())
                add(next, state.confirming ? "Confirm removal" : pair ? "Remove helmet fit" : "Remove suit default",
                    !dirty, Remove);
        }
    }

    void HipPreview::PlaceThumbnail(RE::NiAVObject* root, unsigned index, const Fit::Thumbnail& target)
    {
        if (editor && index < editor->tiles.size()) editor->tiles[index].Place(root, target);
    }

    void HipPreview::Close()
    {
        if (preview) preview->Detach();
        preview.reset();
        editor.reset();
    }

    // Advanced maintenance opens the grid directly. No fitted helmet, clip
    // or fit draft is needed, even when stowed helmets are hidden.
    bool HipPreview::Rebuild(StarfieldRuntime& player, RE::NiAVObject* root, bool showUnowned, Fit::View& view,
        Fit::Panel& panel)
    {
        auto* actor = player.GetActor();
        auto* bone = root->GetObjectByName(RE::BSFixedString("C_Hips"));
        auto* hips = bone ? bone->GetAsNiNode() : nullptr;
        if (!actor || !hips) return false;
        if (!editor) {
            editor.emplace(showUnowned);
            const auto equip = player.StandaloneHelmetForm();
            const auto* armor = equip ? RE::TESForm::LookupByID<RE::TESObjectARMO>(equip) : nullptr;
            const char* name = armor ? armor->GetFullName() : nullptr;
            BuildCatalog(editor->picker, editor->assets, *actor, equip, name ? name : "");
            editor->picker.StartRebuild();
            if (editor->picker.rebuilding) editor->ShowProgress();
            else editor->cacheStatus = "No helmets found.";
        }
        editor->PollCapture();
        FrameHip(hips->world, view);
        DescribePicker(*editor, hips, *actor, panel);
        panel.picker.maintenance = true;
        panel.picker.busy = editor->picker.rebuilding;
        Label(panel.status, editor->cacheStatus);
        return true;
    }

    bool HipPreview::Edit(StarfieldRuntime& player, RE::NiAVObject* root, const LiveSettings& settings, const Fit::Input& input,
        Fit::View& view, Fit::Panel& panel, bool& saved)
    {
        auto* actor = player.GetActor();
        if (!actor) return false;
        if (!player.HasEquippedSpacesuitBody()) {
            Close();
            HipPreviewPanel::NoSuit(view, panel, root->world.translate.z);
            return true;
        }
        if (!settings.ShowStowedHelmet()) {
            Close();
            HipPreviewPanel::NoSuit(view, panel, root->world.translate.z);
            Label(panel.status, "Set Stowed helmet to Belt clip or Tucked to adjust fit.");
            return true;
        }
        if (preview && !Util::IsInSubtree(preview->m_bones[0].get(), root)) Close();
        Grip::CollectRuntimeFit();
        const auto equip = player.StandaloneHelmetForm();
        const auto replace = [&](std::uint32_t form) {
            HipPreview candidate;
            if (!candidate.Attach(player, root, settings.UseBeltClip(), form)) {
                candidate.Detach();
                return false;
            }
            if (preview) preview->Detach();
            preview.emplace(std::move(candidate));
            return true;
        };
        const auto target = editor ? editor->picker.SelectedForm() : equip;
        if (!preview || preview->m_form != target) {
            // An unsupported equipped helmet should not block browsing.
            if (!replace(target) && (editor || !target || !replace(0))) return false;
        } else if ((preview->m_pendingMeasure && *preview->m_pendingMeasure != Grip::CompletedSuitMeasures()) ||
                   (preview->m_pendingHelmet && *preview->m_pendingHelmet != Grip::CompletedFits())) {
            // The scene graph and instance appearance are unchanged. Only update placement.
            auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(target);
            const auto* suit = preview->m_suitForm ? RE::TESForm::LookupByID<RE::TESObjectARMO>(preview->m_suitForm) : nullptr;
            if (!armor || !preview->RefreshFit(player, root, armor, suit, bool(preview->m_clip))) return false;
        }
        if (!editor) {
            editor.emplace(settings.showUnownedHelmets);
            BuildCatalog(editor->picker, editor->assets, *actor, preview->m_form, preview->m_helmetName);
            if (preview->m_helmet) editor->Select(preview->m_key);
        }
        if (input.failedImage >= HelmetPicker::Choose) {
            const auto index = std::size_t(input.failedImage - HelmetPicker::Choose);
            if (index < editor->picker.items.size()) {
                const auto form = editor->picker.items[index].form;
                auto& asset = editor->assets[form];
                if (!asset.image.empty()) {
                    asset.image.clear();
                    asset.file.clear();
                    REX::WARN("[HipPreview] DDS load failed for {:08X}, using live model", form);
                    for (auto& tile : editor->tiles) if (tile.form == form) tile.Clear();
                }
            }
        }
        if (input.command >= HelmetPicker::Open) {
            auto& picker = editor->picker;
            editor->CancelCapture();
            const bool wasOpen = picker.open;
            const int index = picker.Request(input.command, editor->Dirty());
            editor->confirming = false;
            editor->notice.clear();
            if (index >= 0) {
                if (index == picker.selected || replace(picker.items[index].form)) {
                    REX::INFO("[HipPreview] previewing {:08X} owned={}", picker.items[index].form, picker.items[index].owned);
                    picker.selected = index;
                    editor->Select(preview->m_key);
                } else {
                    editor->notice = "Can't preview that helmet.";
                }
                picker.open = false;
            }
            // The collapsed card uses slot zero. Move its already-loaded
            // model between there and its grid slot on open, pick or Back.
            const int slot = picker.SelectedSlot();
            if (wasOpen != picker.open && slot > 0)
                std::swap(editor->tiles[0], editor->tiles[slot]);
        }
        editor->PollCapture();
        const auto& hips = preview->m_bones[0]->world;
        const bool clipped = bool(preview->m_clip);
        const auto frame = [&] {
            FrameHip(hips, view, clipped && editor->draft.leftClip);
            // Drag and camera must use the same width when zooming out.
            if (input.zoom < 1.F) view.width /= input.zoom;
        };
        frame();

        if (!preview->m_helmet) {
            DescribePicker(*editor, preview->m_bones[0]->GetAsNiNode(), *actor, panel);
            HipPreviewPanel::ChooseHelmet(panel, editor->picker, preview->m_suitName, editor->notice);
            return true;
        }
        const bool pending = preview->m_pendingMeasure || preview->m_pendingHelmet;
        if (!editor->picker.open && input.command < HelmetPicker::Open && (input.command || input.dx || input.dy)) {
            const auto& hip = hips.rotate;
            const bool wasLeft = editor->draft.leftClip;
            const auto tangent = HipOffsetCm({ 10, 0, 0 }, clipped && wasLeft);
            const float az = view.azimuth + input.orbit;
            const float direction = (hip[2].x*tangent[0] + hip[1].x*tangent[1])*std::sin(az)
                                  - (hip[2].y*tangent[0] + hip[1].y*tangent[1])*std::cos(az);
            editor->Adjust(input, direction, view.width, clipped);
            if (!pending || input.command == Discard) editor->Apply(input.command, preview->m_key, saved);
            if (wasLeft != editor->draft.leftClip) frame();
        }
        DescribePicker(*editor, preview->m_bones[0]->GetAsNiNode(), *actor, panel);
        Describe(panel, *editor, preview->m_key, preview->m_suitName, preview->m_helmetName, clipped, pending);
        if (editor->picker.open) return true; // The grid hides both the hip and its marker.
        return preview->Place(root, editor->draft, view);
    }

    bool HipPreview::Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped, std::uint32_t helmet)
    {
        using namespace RuntimeDetail;
        auto* actor = player.GetActor();
        if (!actor) return false;
        auto* bone = root->GetObjectByName(RE::BSFixedString("C_Hips"));
        auto* hips = bone ? bone->GetAsNiNode() : nullptr;
        if (!hips) return false;
        m_bones[0].reset(hips);
        auto* suitArmor = Grip::EquippedSuit(actor);
        m_suitName = suitArmor && suitArmor->GetFullName() ? suitArmor->GetFullName() : "Spacesuit";
        // A suit-only preview still supplies the camera and thumbnail parent.
        // The first successful choice replaces it with a fitted clone.
        if (!helmet) return true;
        auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(helmet);
        if (!armor) return false;
        const bool equipped = helmet == player.StandaloneHelmetForm();
        if (equipped && !player.EquippedHelmetCarriable()) return false;
        const auto* ground = armor->worldModels[0].model.c_str();
        if (!ground || !*ground || (!equipped && Grip::HasSkinnedGroundModel(ground))) return false;
        m_form = helmet;
        m_suitForm = suitArmor ? suitArmor->formID : 0;
        m_key = HipFitStore::Identify(m_suitForm, helmet);
        m_helmetName = armor->GetFullName() ? armor->GetFullName() : "Helmet";
        clipped = clipped && !StarfieldRuntime::s_resolvedProfiles.contains(helmet);
        if (!RefreshFit(player, root, armor, suitArmor, clipped)) return false;
        RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
        if (equipped) instance = player.m_equippedHelmetInstance;
        else if (editor) instance = editor->assets[helmet].instance;
        if (!Util::CreateEquippedHelmetVisual(armor, m_helmet)) return false;
        ApplyHelmetAppearance(m_helmet, *armor, instance.get(), *actor);
        m_helmet->name = "SuitProtocol_PreviewHelmet";
        m_clipRigCache.Reset();
        m_helmetRigCache.Reset();
        if (clipped) {
            if (!Util::CreateLooseModelVisual(kBeltTetherMeshPath, m_clip)) return false;
            m_clip->name = "SuitProtocol_PreviewClip";
            m_pivot.reset(m_clip->GetObjectByName(RE::BSFixedString("TetherPivot")));
            if (!m_pivot || !Util::AttachChild(hips, m_clip.get())) return false;
        }
        return Util::AttachChild(hips, m_helmet.get());
    }

    bool HipPreview::RefreshFit(StarfieldRuntime& player, RE::NiAVObject* root, RE::TESObjectARMO* armor,
        const RE::TESObjectARMO* suit, bool clipped)
    {
        auto* actor = player.GetActor();
        const auto& profile = player.ResolveProfile(armor->formID);
        if (!actor || !profile.SupportsProxy() || profile.stow.node != "C_Hips") return false;
        const bool inherited = !StarfieldRuntime::s_resolvedProfiles.contains(armor->formID);
        const auto* npc = actor->GetNPC();
        const auto completedFits = Grip::CompletedFits();
        const auto model = inherited ? StarfieldRuntime::ResolveModelFit(*actor, *armor, npc && npc->IsFemale(),
            StarfieldRuntime::ModelUse::kPreview) : StarfieldRuntime::HelmetModel{};
        if (model.disabled) return false;
        m_pendingHelmet.reset();
        m_pendingMeasure.reset();
        if (model.pending) m_pendingHelmet = completedFits;
        m_fit = model.fit;
        const auto* fit = model.Fit();
        if (clipped) {
            bool pending{};
            const auto completed = Grip::CompletedSuitMeasures();
            const auto shape = Grip::ResolveSuitHipProfile(actor, suit, &pending);
            if (pending) m_pendingMeasure = completed;
            m_base = SolveBeltTetherLayout(shape, Grip::CachedProfileForHelmet(armor, fit));
            // Bind both sides once. Switching sides swaps the active weights
            // without recreating the preview or remeasuring the suit.
            for (std::size_t i = 1; i < m_bones.size(); ++i) {
                if (m_bones[i]) continue;
                const std::string name{ BeltSkinBoneName(static_cast<BeltSkinBone>(i)) };
                m_bones[i].reset(root->GetObjectByName(RE::BSFixedString(name.c_str())));
            }
            REX::DEBUG("[HipPreview] suit={:08X} pending={} helmet={:08X}", m_suitForm, pending, armor->formID);
        } else {
            auto attachment = profile.stow;
            if (inherited) {
                if (const auto shift = Grip::HipClearanceOffset(armor, fit)) {
                    for (std::size_t i = 0; i < 3; ++i) attachment.position[i] += (*shift)[i];
                }
            }
            m_tucked = AlignHelmetPlacement(attachment, fit);
        }
        return true;
    }

    void HipPreview::Detach()
    {
        for (auto* model : { m_helmet.get(), m_clip.get() }) {
            if (model && model->parent) Util::DetachChild(model->parent, model);
        }
        m_clipRigCache.Reset();
        m_helmetRigCache.Reset();
    }

    bool HipPreview::Place(RE::NiAVObject* root, const HipFit& placement, Fit::View& view)
    {
        using namespace RuntimeDetail;
        ModelPlacement helmet = m_tucked;
        if (m_clip) {
            std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> bones{};
            for (std::size_t i = 0; i < m_bones.size(); ++i) {
                if (m_bones[i]) bones[i] = { PlacementFromTransform(m_bones[i]->world), true };
            }
            const auto pose = EvaluateHipPreview(m_base, bones, placement, m_fit ? &*m_fit : nullptr);
            m_clip->local = TransformFromPlacement(pose.clipInHips);
            m_pivot->local = TransformFromPlacement(pose.pivotInClip);
            const std::array<RE::NiAVObject*, 1> children{ m_pivot.get() };
            if (!Util::UpdateOwnedVisualSubtree(m_clip.get(), children, root, &m_clipRigCache)) return false;
            helmet = pose.helmetInHips;
        } else {
            ApplyHipOffset(helmet.translation, HipOffsetCm(placement.mm));
        }
        m_helmet->local = TransformFromPlacement(helmet);
        if (!Util::UpdateOwnedVisual(m_helmet.get(), root, &m_helmetRigCache)) return false;
        const auto& marker = (m_clip ? m_clip : m_helmet)->world.translate;
        view.marker = true;
        view.markerX = marker.x; view.markerY = marker.y; view.markerZ = marker.z;
        if (m_lastPlacement != placement) {
            m_lastPlacement = placement;
            const auto& mm = placement.mm;
            const auto& p = helmet.translation;
            REX::DEBUG("[HipPreview] mm=({},{},{}) clipped={} left={} angle={} tilt={} helmetInHips=({:.4f},{:.4f},{:.4f})",
                mm[0], mm[1], mm[2], bool(m_clip), placement.leftClip, placement.clipAngleDeg, placement.helmetTiltDeg, p[0], p[1], p[2]);
        }
        return true;
    }
}
