#pragma once

#include "Core/HelmetProfiles.h"
#include "Integration/StudioHelmetPreviewAPI.h"

#include <cstdint>
#include <string>

namespace SuitProtocol
{
	struct ValidatedStudioPreviewSetup
	{
		ProxyAttachment stowed;
		ProxyAttachment handoff;
		std::uint32_t handoffHoldMs{};
		std::uint32_t handoffSettleMs{};
		std::uint32_t leaseMs{};
	};

	[[nodiscard]] bool ValidateStudioPreviewSetup(
		const Studio::Setup& a_setup, ValidatedStudioPreviewSetup& a_out,
		std::string& a_error) noexcept;
	[[nodiscard]] bool ValidateStudioPreviewLease(
		std::uint32_t a_leaseMs, std::string& a_error) noexcept;
}
