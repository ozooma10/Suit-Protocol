#include "Integration/HairVisibility.h"

#include "Core/HairGeometryNames.h"
#include "Core/HoodGeometryNames.h"
#include "Util/SceneGraph.h"
#include "Util/FrameProfiler.h"
#include "RE/B/BGSHeadPart.h"
#include "RE/T/TESNPC.h"
#include "RE/T/TESObjectARMA.h"
#include "RE/T/TESObjectARMO.h"

namespace SuitProtocol
{
	namespace
	{
		// 1.16.244 NiAVObject::flags +0x118, APP_CULLED. Read only here;
		// mutation must use the native setter to propagate to the renderer.
		constexpr std::uint64_t kAppCulled = 1ULL;
		constexpr auto kNativeCoverWait = std::chrono::milliseconds(1000);
		static_assert(offsetof(RE::NiAVObject, flags) == 0x118);
		// 1.16.244 ARMA loader MOD2/MOD3 -> this+0x90/0xB8. Header comments
		// still say 0x88; the compiled layout includes the corrected TESObject base.
		static_assert(offsetof(RE::TESObjectARMA, bipedModel) == 0x90);

		bool SetCulled(const RE::NiPointer<RE::NiAVObject>& a_object, bool a_culled)
		{
			return OSF::RE::SetAppCulled(a_object.get(), a_culled);
		}
	}

	void HairVisibility::SetSuppressed(bool a_suppressed)
	{
		if (_suppressed == a_suppressed) return;
		_suppressed = a_suppressed;
		_readModels = false;
		_reportedMatch = false;
		_readHoodModels = false;
		_reportedHoodMatch = false;
		REX::INFO("[Hair] temporary suppression {}", a_suppressed ? "begin" : "release");
		if (!a_suppressed) {
			const auto& timing = GetFrameProfiler().Zone(PerfZone::kHairUpdate);
			REX::INFO("[Hair] update cost since perf reset: calls={}, avg={:.3f} ms, max={:.3f} ms",
				timing.calls, timing.calls ? timing.totalMs / timing.calls : 0.0, timing.maxMs);
		}
	}

	void HairVisibility::SetFade(float a_target, float a_seconds, bool a_holdWhileCovered)
	{
		const float target = std::isfinite(a_target) ? std::clamp(a_target, 0.0F, 1.0F) : 1.0F;
		const double seconds = std::isfinite(a_seconds) ? std::clamp(static_cast<double>(a_seconds), 0.0, 5.0) : 0.0;
		if (target == _fadeTarget && (seconds > 0.0 || target == _fadeAlpha)) return;
		if (target < 1.0F && !HairModelFade::Supported()) {
			REX::WARN("[HairFade] renderer fade unavailable on this runtime; hair stays visible");
			return;
		}
		_fadeFrom = _fadeAlpha;
		_fadeTarget = target;
		_fadeSeconds = seconds;
		_fadeStart = std::chrono::steady_clock::now();
		_fadeLogged = false;
		// Restoring under a just-sealed helmet: wait for the native helmet to
		// hide the hair (then restore invisibly), or fade after a short bound.
		_holdForNative = target >= 1.0F && a_holdWhileCovered && _fadeAlpha < 1.0F;
		if (seconds <= 0.0 && !_holdForNative) _fadeAlpha = target;
		REX::INFO("[HairFade] fade {:.2f} -> {:.2f} over {:.3f} s{}", _fadeFrom, target, seconds,
			_holdForNative ? " after native helmet cover" : "");
	}

	float HairVisibility::AdvanceFade()
	{
		if (_fadeAlpha == _fadeTarget) return _fadeAlpha;
		const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _fadeStart).count();
		const double t = _fadeSeconds > 0.0 ? std::clamp(elapsed / _fadeSeconds, 0.0, 1.0) : 1.0;
		const double eased = t * t * (3.0 - 2.0 * t); // smoothstep
		_fadeAlpha = t >= 1.0 ? _fadeTarget : static_cast<float>(_fadeFrom + (_fadeTarget - _fadeFrom) * eased);
		return _fadeAlpha;
	}

	bool HairVisibility::NativelyHidden(const RE::NiPointer<RE::NiAVObject>& a_object) const
	{
		if (!a_object || !OSF::RE::IsInSubtree(a_object.get(), _root.get())) return true;
		// Native helmet presentation culls the hair or one of its containers.
		// A bit this override owns is not native evidence.
		for (auto* node = a_object.get(); node; node = OSF::RE::GetParent(node)) {
			if ((node->flags & kAppCulled) && !(node == a_object.get() && _owned.Size())) return true;
			if (node == _root.get()) break;
		}
		return false;
	}

	void HairVisibility::ResetForLoad()
	{
		_fadeFrom = _fadeTarget = _fadeAlpha = 1.0F;
		_fadeSeconds = 0.0;
		_holdForNative = false;
		_suppressed = false;
		_resetPending = true;
		_readModels = false;
		_reportedMatch = false;
		_readHoodModels = false;
		_reportedHoodMatch = false;
	}

	void HairVisibility::HandOffToHelmet()
	{
		if (!_suppressed) return;
		// The real helmet is now being shown. Its native appearance update may
		// finish on a later frame: restoring the pre-equip *visible* hair here
		// would expose it in between. Keep the current fitted presentation and
		// retire only overrides on current targets. Replaced objects or parents
		// that stopped being exclusive still take normal restore/retry cleanup.
		auto hoodTargets = _hoodTargets;
		OSF::RE::AppendExclusiveParents(_root.get(), hoodTargets);
		const auto hair = _owned.RelinquishWhere([&](const auto& object) {
			return std::ranges::find(_targets, object) != _targets.end() &&
				OSF::RE::IsInSubtree(object.get(), _root.get());
		});
		const auto hood = _hoodOwned.RelinquishWhere([&](const auto& object) {
			return std::ranges::find(hoodTargets, object) != hoodTargets.end() &&
				OSF::RE::IsInSubtree(object.get(), _root.get());
		});
		REX::INFO("[Hair/Hood] native helmet handoff: kept {} hair and {} hood overrides without visibility restore", hair, hood);
		SetSuppressed(false);
		Restore();
	}

	void HairVisibility::Restore()
	{
		// Restore through the same native renderer-propagating setter used to
		// hide. Never write flags directly, or the renderer can retain the old
		// visibility even when APP_CULLED reads back as expected.
		// Rollback/removal cleanup: hide the temporary hood before exposing hair.
		// Successful equip uses HandOffToHelmet to retire current overrides first.
		RestoreHood();
		if (_fade.Active() || _fade.Size()) _fade.Restore(); // Re-key before any culling restore exposes hair.
		const auto restored = _owned.Restore(SetCulled);
		if (restored.attempted) REX::INFO("[Hair] native visibility restore {}/{} owned objects", restored.restored, restored.attempted);
		_targets.clear();
		_objects.clear();
		_root.reset();
	}

	void HairVisibility::RestoreHood()
	{
		const auto restored = _hoodOwned.Restore(SetCulled);
		if (restored.attempted) REX::INFO("[Hood] native visibility restore {}/{} owned objects", restored.restored, restored.attempted);
		_hoodTargets.clear();
		_hoodModelStems.clear();
		_hoodHelmet = nullptr;
		_readHoodModels = false;
		_reportedHoodMatch = false;
		_hoodRetryFrames = 0;
	}

	void HairVisibility::ReadHoodModels(RE::TESObjectARMO* a_helmet)
	{
		RestoreHood();
		_hoodHelmet = a_helmet;
		_readHoodModels = true;
		if (!a_helmet) return;
		// Use the current helmet's own addon models. Both sex variants are
		// considered; only the geometry actually fitted by the engine can match.
		for (const auto& entry : a_helmet->modelArray) {
			const auto* addon = entry.armorAddon;
			if (!addon) continue;
			for (unsigned sex = 0; sex < RE::SEXES::kTotal; ++sex) {
				const auto* path = addon->bipedModel[sex].model.c_str();
				if (!path || !IsHelmetHoodModel(path)) continue;
				auto stem = HairModelStem(path);
				if (std::ranges::find(_hoodModelStems, stem) == _hoodModelStems.end()) {
					REX::INFO("[Hood] helmet {:08X} addon {:08X} model '{}'", a_helmet->formID, addon->formID, path);
					_hoodModelStems.push_back(std::move(stem));
				}
			}
		}
		if (_hoodModelStems.empty()) REX::INFO("[Hood] helmet {:08X} has no recognized separate hood addon; hair timing retained", a_helmet->formID);
	}

	void HairVisibility::TickHood(bool a_topologyChanged)
	{
		if (_hoodModelStems.empty()) return;
		const auto detached = [&](const auto& object) { return !OSF::RE::IsInSubtree(object.get(), _root.get()); };
		const auto removed = std::erase_if(_hoodTargets, detached);
		if (removed) _hoodRetryFrames = 0;
		if (a_topologyChanged || (_hoodTargets.empty() && _hoodRetryFrames == 0)) {
			FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHoodLookup };
			const auto matches = [&](const auto& object) {
				const auto* name = object->name.c_str();
				return name && std::ranges::any_of(_hoodModelStems,
					[&](const auto& stem) { return IsHelmetHoodGeometry(name, stem); }) &&
					OSF::RE::IsInSubtree(object.get(), _root.get());
			};
			// Check facegen, then the actor root. The live Constellation cap is
			// under a separate ExportScene container, not the facegen branch.
			std::vector<RE::NiPointer<RE::NiAVObject>> matchesInTree;
			for (const auto& object : _objects) if (matches(object)) matchesInTree.push_back(object);
			if (matchesInTree.empty()) {
				std::vector<RE::NiPointer<RE::NiAVObject>> tree;
				if (OSF::RE::CollectObjects(_root.get(), tree)) {
					for (const auto& object : tree) if (matches(object)) matchesInTree.push_back(object);
				}
			}
			for (const auto& object : matchesInTree) {
				if (std::ranges::find(_hoodTargets, object) == _hoodTargets.end()) _hoodTargets.push_back(object);
			}
			_hoodRetryFrames = 6; // Missing streamed mesh: bounded retry, not a full walk every tick.
			if (!_reportedHoodMatch) {
				if (_hoodTargets.empty()) REX::WARN("[Hood] no fitted hood mesh found yet for helmet {:08X}; retrying", _hoodHelmet->formID);
				else REX::INFO("[Hood] matched {} fitted objects for helmet {:08X}", _hoodTargets.size(), _hoodHelmet->formID);
				_reportedHoodMatch = true;
			}
		} else if (_hoodRetryFrames) --_hoodRetryFrames;
		// Native helmet hiding culls the cap's ExportScene parent, leaving the
		// geometry's own bit clear. Reveal only ancestors whose entire child
		// list is selected hood geometry/containers. Revalidate this small
		// branch every tick so a newly shared container cannot expose a shell.
		auto visibilityTargets = _hoodTargets;
		OSF::RE::AppendExclusiveParents(_root.get(), visibilityTargets);
		const auto restored = _hoodOwned.RestoreWhere([&](const auto& object) {
			return std::ranges::find(visibilityTargets, object) == visibilityTargets.end();
		}, SetCulled);
		if (restored.attempted) REX::INFO("[Hood] changed-branch restore {}/{}", restored.restored, restored.attempted);
		for (const auto& object : visibilityTargets) {
			if (_hoodOwned.Apply(object, (object->flags & kAppCulled) != 0, false, SetCulled)) {
				REX::INFO("[Hood] native visibility show '{}'", object->name.c_str());
			}
		}
	}

	void HairVisibility::ReadHairModels(RE::TESNPC* a_npc)
	{
		_modelStems.clear();
		if (!a_npc) return;
		auto* faceNPC = a_npc->GetRootFaceNPC();
		if (!faceNPC) return;
		std::vector<RE::BGSHeadPart*> pending;
		{
			const auto parts = faceNPC->headParts.Lock();
			for (auto* part : *parts) {
				if (part && (part->type.get() == RE::BGSHeadPart::HeadPartType::kHair ||
					part->type.get() == RE::BGSHeadPart::HeadPartType::kExtraHair)) {
					pending.push_back(part);
				}
			}
		}
		std::vector<RE::BGSHeadPart*> seen;
		while (!pending.empty() && seen.size() < 128) {
			auto* part = pending.back();
			pending.pop_back();
			if (!part || std::ranges::find(seen, part) != seen.end()) continue;
			seen.push_back(part);
			// Extra parts can be typed Misc. Limit them to those reached from a
			// selected scalp part; never hide facial features through this path.
			const auto type = part->type.get();
			if (type != RE::BGSHeadPart::HeadPartType::kHair &&
				type != RE::BGSHeadPart::HeadPartType::kExtraHair &&
				type != RE::BGSHeadPart::HeadPartType::kMisc) continue;
			for (const auto* path : { part->model.c_str(), part->chargenModel.model.c_str() }) {
				if (!path || !*path) continue;
				auto stem = HairModelStem(path);
				if (!stem.empty() && std::ranges::find(_modelStems, stem) == _modelStems.end()) {
					_modelStems.push_back(std::move(stem));
				}
			}
			for (auto* extra : part->extraParts) {
				if (pending.size() < 128) pending.push_back(extra);
			}
		}
		_readModels = true;
	}

	void HairVisibility::Tick(const RE::NiPointer<RE::NiAVObject>& a_root, RE::TESNPC* a_npc,
		RE::TESObjectARMO* a_helmet)
	{
		// Caller must be in the verified engine frame drain, outside loading or
		// reset. A failed load may reuse the old root: restore it in that case.
		if (_resetPending) {
			if (a_root == _root) Restore();
			else {
				if (_owned.Size() || _hoodOwned.Size()) REX::INFO("[Hair/Hood] load discarded {} hair and {} hood retired-world overrides", _owned.Size(), _hoodOwned.Size());
				_owned.Discard(); // Retired world: release refs without writing flags.
				_hoodOwned.Discard();
				_fade.Discard(); // Releases only our renderer Model row.
				RestoreHood(); // Clears caches only, after discarding owned overrides.
				_targets.clear();
				_objects.clear();
				_root.reset();
			}
			_resetPending = false;
		}
		const bool fading = FadeWork();
		if (!_suppressed && !fading) {
			Restore();
			return;
		}
		if (_root != a_root) {
			Restore();
			_root = a_root;
			_readModels = false;
		}
		if (!_root) return;
		if (_suppressed && (!_readHoodModels || _hoodHelmet != a_helmet)) ReadHoodModels(a_helmet);
		if (!_readModels) {
			ReadHairModels(a_npc);
			_objects.clear(); // Retry matching if head-part data arrived late.
		}

		RE::NiAVObject* face{};
		{
			FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHairLookup };
			face = _root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
		}
		std::vector<RE::NiPointer<RE::NiAVObject>> objects;
		{
			FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHairSnapshot };
			if (!face || !OSF::RE::CollectObjects(face, objects)) {
				if (_suppressed) TickHood(false);
				return;
			}
		}
		const bool topologyChanged = objects != _objects;
		if (topologyChanged) {
			// Rebuild the scalp target list only when facegen topology changes.
			FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHairMatch };
			const auto restored = _owned.RestoreWhere([&](const auto& object) {
				return std::ranges::find(objects, object) == objects.end();
			}, SetCulled);
			if (restored.restored != restored.attempted) REX::WARN("[Hair] native restore rejected a replaced scalp object");
			_targets.clear();
			for (const auto& object : objects) {
				if (object.get() == face) continue;
				const auto* rawName = object->name.c_str();
				if (!rawName) continue;
				const std::string_view name{ rawName };
				if (IsScalpHairGeometry(name) || std::ranges::any_of(_modelStems,
					[&](const auto& stem) { return IsScalpHairGeometry(name, stem); })) {
					_targets.push_back(object);
				}
			}
			_objects = std::move(objects);
			// Replaced scalp geometry: re-key old objects home, rebind new ones below.
			if (_fade.Size()) _fade.Restore();
		}
		if (_suppressed) {
			for (const auto& object : _targets) {
				if (_owned.Apply(object, (object->flags & kAppCulled) != 0, true, SetCulled)) {
					REX::INFO("[Hair] native visibility hide '{}'", object->name.c_str());
				}
			}
		}
		if (fading) {
			// Restoring natively hidden hair is invisible: finish immediately.
			const bool hidden = _fadeTarget >= 1.0F && _fadeAlpha < 1.0F && !_targets.empty() &&
				std::ranges::all_of(_targets, [&](const auto& object) { return NativelyHidden(object); });
			if (_holdForNative && !hidden) {
				const auto now = std::chrono::steady_clock::now();
				if (now - _fadeStart < kNativeCoverWait) {
					_fadeFrom = _fadeAlpha; // Hold the current opacity.
				} else {
					REX::INFO("[HairFade] native helmet did not hide the hair; fading back in");
					_holdForNative = false;
					_fadeStart = now;
				}
			}
			auto alpha = _holdForNative && !hidden ? _fadeAlpha : AdvanceFade();
			if (hidden) {
				REX::INFO("[HairFade] scalp hair natively hidden; opacity restored without fade");
				_fadeAlpha = alpha = 1.0F;
				_holdForNative = false;
			}
			if (alpha >= 1.0F && _fadeTarget >= 1.0F) {
				if (_fade.Active() || _fade.Size()) {
					_fade.Restore();
					REX::INFO("[HairFade] opacity restored");
				}
			} else {
				std::size_t applied = 0;
				for (const auto& object : _targets) applied += _fade.Apply(object, alpha) ? 1 : 0;
				if (!_fadeLogged && _fadeAlpha == _fadeTarget) {
					REX::INFO("[HairFade] reached {:.2f} on {}/{} scalp objects", alpha, applied, _targets.size());
					_fadeLogged = true;
				}
			}
		}
		if (_suppressed) TickHood(topologyChanged); // Hair hides before the fitted hood is revealed.
		if (!_targets.empty() && !_reportedMatch) {
			REX::INFO("[Hair] matched {} scalp objects; {} visibility bits owned", _targets.size(), _owned.Size());
			for (const auto& object : _targets) REX::INFO("[Hair]   scalp '{}'", object->name.c_str());
			_reportedMatch = true;
		}
#ifdef SUIT_PROTOCOL_HAIR_FADE_PROBE
		if (_probeControl == 1) {
			_fade.LogState();
			for (const auto& object : _targets) {
				REX::INFO("[HairFadeProbe] '{}' culled={} nativelyHidden={}", object->name.c_str(),
					(object->flags & kAppCulled) != 0, NativelyHidden(object));
			}
			_probeControl = 0;
		}
#endif
	}

#ifdef SUIT_PROTOCOL_HAIR_FADE_PROBE
	// Probe-only request channel. Each request is three numbers:
	// a new positive id, a mode, and a value.
	//   0: restore immediately          1 v: scalp-hair opacity v now
	//   3 s: fade out over s seconds    4 s: fade in over s seconds
	//   5: dump fade state
	void HairVisibility::PollProbe()
	{
		static auto next = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		if (now < next) return;
		next = now + std::chrono::milliseconds(100);
		static std::uint64_t previous{};
		std::ifstream input("Data/SFSE/Plugins/SuitProtocol/hair-fade-probe.txt");
		std::uint64_t request{};
		int mode{};
		float value{};
		if (!(input >> request >> mode >> value) || request == previous || !std::isfinite(value)) return;
		previous = request;
		REX::INFO("[HairFadeProbe] request {} mode {} value {:.3f}", request, mode, value);
		_readModels = false;
		_reportedMatch = false;
		switch (mode) {
		case 0: SetFade(1.0F, 0.0F); break;
		case 1: SetFade(value, 0.0F); break;
		case 3: SetFade(0.0F, value); break;
		case 4: SetFade(1.0F, value); break;
		case 5: _probeControl = 1; break;
		default: break;
		}
	}
#endif
}
