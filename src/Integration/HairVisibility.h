#pragma once

#include "RE/N/NiAVObject.h"
#include "Core/TemporaryCullOverrides.h"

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
		void HandOffToHelmet(); // After native reveal: keep current visibility, retire our overrides.
		void ResetForLoad(); // Intent only; no scene-graph reads/writes or releases.
		void Tick(const RE::NiPointer<RE::NiAVObject>& a_root, RE::TESNPC* a_npc,
			RE::TESObjectARMO* a_helmet);
		[[nodiscard]] bool Suppressed() const { return _suppressed; }
		[[nodiscard]] bool HasWork() const { return _suppressed || _resetPending || _root || _owned.Size() || _hoodOwned.Size(); }
		[[nodiscard]] std::size_t OwnedCount() const { return _owned.Size(); }
		[[nodiscard]] std::size_t HoodOwnedCount() const { return _hoodOwned.Size(); }

	private:
		void Restore();
		void ReadHairModels(RE::TESNPC* a_npc);
		void RestoreHood();
		void ReadHoodModels(RE::TESObjectARMO* a_helmet);
		void TickHood(bool a_topologyChanged);
		bool _suppressed{ false };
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
