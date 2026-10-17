#pragma once

#include "RE/N/NiAVObject.h"
#include "Core/TemporaryCullOverrides.h"
#include "Integration/HairModelFade.h"

#include <chrono>

#include <string>
#include <vector>

namespace RE { class TESNPC; class TESObjectARMO; }

namespace SuitProtocol
{
	// Render-only, frame-drain-owned override. Strong refs bind the saved bits to
	// exact objects, not names that might resolve to a replacement after loading.
	class HairVisibility
	{
	public:
		void SetSuppressed(bool a_suppressed);
		// Render-only scalp-hair opacity, eased from the current value to
		// a_target over a_seconds (0 = immediate). Hair already hidden by the
		// native helmet restores to 1 immediately, since that is invisible.
		void SetFade(float a_target, float a_seconds, bool a_holdWhileCovered = false);
#ifdef SUIT_PROTOCOL_HAIR_FADE_PROBE
		void PollProbe();
#endif
		void HandOffToHelmet(); // After native reveal: keep current visibility, retire our overrides.
		void ResetForLoad(); // Intent only; no scene-graph reads/writes or releases.
		void Tick(const RE::NiPointer<RE::NiAVObject>& a_root, RE::TESNPC* a_npc,
			RE::TESObjectARMO* a_helmet);
		[[nodiscard]] bool Suppressed() const { return _suppressed; }
		[[nodiscard]] bool HasWork() const { return _suppressed || FadeWork() || _resetPending || _root || _owned.Size() || _hoodOwned.Size(); }
		[[nodiscard]] float FadeAlpha() const { return _fadeAlpha; }
		[[nodiscard]] std::size_t OwnedCount() const { return _owned.Size(); }
		[[nodiscard]] std::size_t HoodOwnedCount() const { return _hoodOwned.Size(); }

	private:
		[[nodiscard]] bool FadeWork() const { return _fadeTarget < 1.0F || _fadeAlpha < 1.0F || _fade.Active(); }
		float AdvanceFade();
		[[nodiscard]] bool NativelyHidden(const RE::NiPointer<RE::NiAVObject>& a_object) const;
		void Restore();
		void ReadHairModels(RE::TESNPC* a_npc);
		void RestoreHood();
		void ReadHoodModels(RE::TESObjectARMO* a_helmet);
		void TickHood(bool a_topologyChanged);
		bool _suppressed{ false };
		HairModelFade _fade;
		float _fadeFrom{ 1.0F };
		float _fadeTarget{ 1.0F };
		float _fadeAlpha{ 1.0F };
		double _fadeSeconds{};
		std::chrono::steady_clock::time_point _fadeStart{};
		bool _fadeLogged{ false };
		bool _holdForNative{ false };
#ifdef SUIT_PROTOCOL_HAIR_FADE_PROBE
		int _probeControl{}; // 0 none, 1 dump requested
#endif
		bool _resetPending{ false };
		bool _readModels{ false };
		bool _reportedMatch{ false };
		RE::NiPointer<RE::NiAVObject> _root;
		std::vector<RE::NiPointer<RE::NiAVObject>> _objects;
		std::vector<RE::NiPointer<RE::NiAVObject>> _targets;
		TemporaryCullOverrides<RE::NiPointer<RE::NiAVObject>> _owned;
		std::vector<std::string> _modelStems;
		TemporaryCullOverrides<RE::NiPointer<RE::NiAVObject>> _hoodOwned;
		std::vector<RE::NiPointer<RE::NiAVObject>> _hoodTargets;
		std::vector<std::string> _hoodModelStems;
		RE::TESObjectARMO* _hoodHelmet{}; // Identity only; read models from current argument.
		bool _readHoodModels{ false };
		bool _reportedHoodMatch{ false };
		unsigned _hoodRetryFrames{};
	};
}
