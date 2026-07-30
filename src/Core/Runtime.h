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

		[[nodiscard]] virtual std::uint32_t EquippedHelmetForm() const = 0;
		[[nodiscard]] virtual bool FlashlightEnabled() const = 0;
		virtual void RestoreFlashlight(bool a_enabled) = 0;

		[[nodiscard]] virtual std::int32_t StartTransition(
			TargetState a_target, AnimationStyle a_style, std::uint64_t a_generation) = 0;
		virtual void StopTransition(std::int32_t a_handle) = 0;

		virtual void ShowHandProxy() = 0;
		virtual void AttachStowedProxy() = 0;
		virtual void CleanupTransientProxy() = 0;
		virtual void DestroyAllProxies() = 0;

		virtual void PlaySealFeedback() = 0;
		virtual void PlayUnsealFeedback() = 0;
		virtual void Notify(std::string_view a_message) = 0;
	};
}

