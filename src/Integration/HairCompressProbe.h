#pragma once

#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE

#include "RE/N/NiAVObject.h"
#include "RE/N/NiTransform.h"

#include <chrono>
#include <string>
#include <vector>

namespace RE { class BGSModelNode; }

namespace SuitProtocol
{
	// Probe-only: compresses scalp hair by scaling the player's faceBone_*
	// scalp bones (the bones vanilla *_facebones.nif hair is skinned to) in
	// the actor rig's local buffer, and reports whether those writes persist,
	// reach the world buffer, and drive the hair geometry's skin.
	// Frame drain only. Not part of the normal plugin.
	class HairCompressProbe
	{
	public:
		void Poll();
		// Scene-cue channel: ease compression to a_target (0..1) over a_seconds.
		void SetTarget(float a_target, float a_seconds);
		void ResetForLoad(); // Intent only; the retired rig is never written.
		void Tick(const RE::NiPointer<RE::NiAVObject>& a_root);

	private:
		struct Bone
		{
			std::string     name;
			float           fullScale{ 1.0F }; // Scale multiplier at amount 1.
			std::uint16_t   rigIndex{ 0xFFFF };
			RE::NiAVObject* node{};            // Identity only, owned by the retained root.
			RE::NiTransform rest{};
			RE::NiTransform written{};
			bool            haveWritten{ false };
			std::uint32_t   persisted{};
			std::uint32_t   overwritten{};
			float           restWorldScale{ 1.0F };
		};

		[[nodiscard]] bool Bind(const RE::NiPointer<RE::NiAVObject>& a_root);
		void DumpSkins(const RE::NiPointer<RE::NiAVObject>& a_root) const;
		void Write(float a_amount);
		void RestoreRest();
		void Release();
		[[nodiscard]] float CurrentAmount();
		void Start(float a_target, float a_seconds);

		std::vector<Bone>                 _bones;
		std::vector<std::pair<std::string, float>> _profile;
		RE::NiPointer<RE::NiAVObject>     _root;
		RE::BGSModelNode*                 _modelNode{}; // Identity only.
		RE::NiTransform*                  _localData{};
		RE::NiTransform*                  _worldData{};
		std::uint16_t                     _rigCount{};
		float                             _from{ 0.0F };
		float                             _target{ 0.0F };
		float                             _amount{ 0.0F };
		double                            _seconds{};
		std::chrono::steady_clock::time_point _start{};
		std::chrono::steady_clock::time_point _nextReport{};
		bool                              _active{ false };
		bool                              _dumpRequested{ false };
		bool                              _resetPending{ false };
	};
}

#endif
