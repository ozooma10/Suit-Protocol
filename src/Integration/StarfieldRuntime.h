#pragma once

#include "Config.h"
#include "Core/Runtime.h"
#include "Integration/OSFSceneAPI.h"

namespace SuitProtocol
{
	class StarfieldRuntime final : public IRuntime
	{
	public:
		explicit StarfieldRuntime(const Settings& a_settings);

		bool Initialize();
		[[nodiscard]] bool AnimationAvailable();

		[[nodiscard]] bool VisualSealed() const override;
		void SetVisualSealed(bool a_sealed) override;
		[[nodiscard]] std::uint32_t EquippedHelmetForm() const override;
		[[nodiscard]] bool FlashlightEnabled() const override;
		void RestoreFlashlight(bool a_enabled) override;
		[[nodiscard]] std::int32_t StartTransition(
			TargetState a_target, AnimationStyle a_style, std::uint64_t a_generation) override;
		void StopTransition(std::int32_t a_handle) override;
		void ShowHandProxy() override;
		void AttachStowedProxy() override;
		void CleanupTransientProxy() override;
		void DestroyAllProxies() override;
		void PlaySealFeedback() override;
		void PlayUnsealFeedback() override;
		void Notify(std::string_view a_message) override;

	private:
		void AcquireOSF();

		Settings                       _settings;
		RE::ActorValueInfo*            _hideHelmetAV{ nullptr };
		OSF::API::IOSFSceneAPI*        _osf{ nullptr };
		bool                           _lastVisualSealed{ true };
	};
}

