#pragma once

#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Studio
{
	constexpr std::uint32_t kHelmetPreviewAPIVersion = 1;

	enum class HelmetState : std::uint32_t
	{
		kEquipped = 0,
		kHeld = 1,
		kStowed = 2
	};

	struct Attachment
	{
		char  node[64]{};
		float position[3]{};
		float rotation[3]{};
		float scale{ 1.0F };
	};

	struct Setup
	{
		std::uint32_t size{ sizeof(Setup) };
		Attachment    stowed;
		Attachment    handoff;
		std::uint32_t handoffHoldMs{};
		std::uint32_t handoffSettleMs{};
		std::uint32_t leaseMs{ 30000 };
	};

	struct HelmetPreviewAPI
	{
		// Calls may originate on any native thread. Suit Protocol marshals their
		// engine mutations to the game main thread before returning.
		std::uint32_t version;
		bool (*Begin)(const Setup*, char*, std::size_t);
		bool (*ApplyState)(HelmetState, char*, std::size_t);
		bool (*Renew)(std::uint32_t, char*, std::size_t);
		void (*Stop)();
	};
}

extern "C" __declspec(dllexport) const SuitProtocol::Studio::HelmetPreviewAPI*
SuitProtocol_RequestStudioHelmetPreviewAPI(std::uint32_t a_version);
