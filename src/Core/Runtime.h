#pragma once

#include "Core/Types.h"

#include <cstdint>
#include <string_view>

namespace SuitProtocol
{
	class IRuntime
	{
	public:
		virtual ~IRuntime() = default;

		[[nodiscard]] virtual bool VisualSealed() const = 0;
		virtual void SetVisualSealed(bool a_sealed) = 0;
		// Temporary scalp-hair visibility only; never changes equipped armor or head parts.
		virtual void SetHairSuppressed(bool a_suppressed) = 0;
		// Render-only scalp-hair opacity, eased to a_target over a_seconds.
		virtual void SetHairFade(float a_target, float a_seconds) = 0;
		// Render-only scalp-hair compression (0 relaxed, 1 fully compressed), eased
		// to a_target over a_seconds. Runtimes without support ignore it.
		virtual void SetHairCompression(float a_target, float a_seconds) = 0;

		[[nodiscard]] virtual std::int32_t StartTransition(
			const Request& a_request) = 0;
		[[nodiscard]] virtual std::int32_t StartHelmetHold() = 0;
		virtual void StopTransition(std::int32_t a_handle) = 0;

		virtual void SetStowedHelmetVisible(bool a_visible) = 0;
		virtual void BeginStowedHelmetHandoff() = 0;

		virtual void Notify(std::string_view a_message) = 0;
	};
}

