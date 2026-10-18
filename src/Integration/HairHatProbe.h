#pragma once

#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE

#include "RE/N/NiAVObject.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace SuitProtocol
{
	// Probe-only: drives the authored "Hat" performance morph (channel 101 of
	// the engine's 104-channel perf morph table) through the player's
	// BSFaceGenAnimationData ("FAD" extra data), which holds two 104-float
	// channel arrays at +0x18 and +0x1B8. Reports where FAD lives, which
	// channels the engine rewrites each frame, and whether a Hat write persists.
	// Frame drain only. Not part of the normal plugin.
	class HairHatProbe
	{
	public:
		static constexpr std::uint32_t kChannels = 104;
		static constexpr std::uint32_t kHat = 101;
		static constexpr std::uint32_t kHideEar = 102;

		void Poll();
		// Scene-cue channel: ease Hat to a_target (0..1) over a_seconds.
		void SetTarget(float a_target, float a_seconds);
		void ResetForLoad(); // Intent only; the retired FAD is never written.
		void Tick(const RE::NiPointer<RE::NiAVObject>& a_root);

	private:
		using Weights = std::array<float, kChannels>;

		[[nodiscard]] bool Bind(const RE::NiPointer<RE::NiAVObject>& a_root);
		[[nodiscard]] float CurrentAmount();
		void Start(float a_target, float a_seconds);
		void Dump() const;
		void Sample();
		void Write(float a_amount);
		void Restore();
		void UseChannels(int a_arrays, std::vector<std::uint32_t> a_channels);

		RE::NiPointer<RE::NiAVObject>         _root;
		std::uintptr_t                        _fad{};       // Identity only; vtable rechecked each tick.
		std::uintptr_t                        _fadOwner{};  // Node whose extra data holds FAD.
		Weights                               _prevA{};
		Weights                               _prevB{};
		bool                                  _havePrev{ false };
		std::array<std::uint32_t, kChannels>  _changesA{};
		std::array<std::uint32_t, kChannels>  _changesB{};
		std::uint32_t                         _frames{};
		std::vector<std::pair<float, float>>  _originals; // Per driven channel: A, B.
		bool                                  _haveOriginal{ false };
		float                                 _writtenValue{};
		bool                                  _written{ false };
		std::uint32_t                         _persisted{};
		std::uint32_t                         _overwritten{};
		int                                   _arrays{ 3 }; // Bit 1: +0x18 (A), bit 2: +0x1B8 (B).
		std::vector<std::uint32_t>            _channels{ kHat }; // Cues drive Hat + HideEar.
		float                                 _from{};
		float                                 _target{};
		float                                 _amount{};
		double                                _seconds{};
		std::chrono::steady_clock::time_point _start{};
		std::chrono::steady_clock::time_point _sampleUntil{};
		std::chrono::steady_clock::time_point _nextReport{};
		bool                                  _active{ false };
		bool                                  _dumpRequested{ false };
		bool                                  _resetPending{ false };
	};
}

#endif
