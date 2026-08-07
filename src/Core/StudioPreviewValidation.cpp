#include "Core/StudioPreviewValidation.h"

#include <algorithm>
#include <cstring>

namespace SuitProtocol
{
	namespace
	{
		[[nodiscard]] bool ConvertAttachment(
			const Studio::Attachment& a_source, ProxyAttachment& a_out,
			std::string& a_error, std::string_view a_label) noexcept
		{
			const auto* terminator = static_cast<const char*>(
				std::memchr(a_source.node, '\0', sizeof(a_source.node)));
			if (!terminator) {
				a_error = std::string{ a_label } + " node is not null-terminated";
				return false;
			}
			a_out.node.assign(a_source.node, terminator);
			std::copy_n(a_source.position, 3, a_out.position.begin());
			std::copy_n(a_source.rotation, 3, a_out.rotation.begin());
			a_out.scale = a_source.scale;
			return ValidateProxyAttachment(a_out, a_error, a_label);
		}
	}

	bool ValidateStudioPreviewLease(
		std::uint32_t a_leaseMs, std::string& a_error) noexcept
	{
		if (a_leaseMs < 1000 || a_leaseMs > 30000) {
			a_error = "Studio helmet-preview lease must be in [1000, 30000] ms";
			return false;
		}
		return true;
	}

	bool ValidateStudioPreviewSetup(
		const Studio::Setup& a_setup, ValidatedStudioPreviewSetup& a_out,
		std::string& a_error) noexcept
	{
		ValidatedStudioPreviewSetup parsed;
		if (!ConvertAttachment(a_setup.stowed, parsed.stowed, a_error, "stowed attachment") ||
			!ConvertAttachment(a_setup.handoff, parsed.handoff, a_error, "handoff attachment")) {
			return false;
		}
		if (a_setup.handoffHoldMs > 5000 || a_setup.handoffSettleMs > 5000) {
			a_error = "Studio handoff timing must be in [0, 5000] ms";
			return false;
		}
		if (!ValidateStudioPreviewLease(a_setup.leaseMs, a_error)) {
			return false;
		}
		parsed.handoffHoldMs = a_setup.handoffHoldMs;
		parsed.handoffSettleMs = a_setup.handoffSettleMs;
		parsed.leaseMs = a_setup.leaseMs;
		a_out = std::move(parsed);
		return true;
	}
}
