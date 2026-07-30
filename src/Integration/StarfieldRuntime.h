#pragma once

#include "Config.h"
#include "Core/HelmetProfiles.h"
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
		void SetStowedHelmetVisible(bool a_visible) override;

		// Backward-compatible, game-thread diagnostic commands. Production
		// animation props are owned by OSF; only the stow path is persistent.
		void ShowHandProxy();
		void AttachStowedProxy();
		void DestroyAllProxies();
		void PlaySealFeedback() override;
		void PlayUnsealFeedback() override;
		void Notify(std::string_view a_message) override;

		void TickProxyMaintenance();
		void ApplySettings(const LiveSettings& a_live);
		void LogHelmetDiagnostics() const;

	private:
		enum class ProxyLocation
		{
			kDestroyed,
			kHand,
			kStow
		};

		void LoadHelmetProfiles();
		void ResolveHelmetProfiles();
		// Cheap once-a-second stat of the profiles file; reloads and re-places a
		// live stow when it changed. See ReapplyProxyPlacement.
		void PollHelmetProfilesFile();
		[[nodiscard]] bool HelmetProfilesFileChanged(std::string& a_text);
		void ReapplyProxyPlacement();
		[[nodiscard]] RE::TESObjectARMO* ResolveEquippedHelmet() const;
		[[nodiscard]] RE::NiPointer<RE::NiAVObject> ResolvePlayerRoot() const;
		[[nodiscard]] std::optional<std::uint32_t> ResolveProfileForm(
			std::string_view a_form) const;
		[[nodiscard]] const HelmetProfile& ResolveProfile(
			std::uint32_t a_formID) const;
		[[nodiscard]] bool EnsureProxy();
		[[nodiscard]] bool AttachProxy(
			ProxyLocation a_location, const ProxyAttachment& a_attachment);
		[[nodiscard]] bool DetachProxy();
		void ApplyTransform(
			RE::NiAVObject& a_object, const ProxyAttachment& a_attachment) const;
		void ResetStowSpring();
		void TickStowSpring();
		void AcquireOSF();

		Settings                       _settings;
		RE::ActorValueInfo*            _hideHelmetAV{ nullptr };
		RE::BGSKeyword*                _spacesuitHelmetKeyword{ nullptr };
		RE::BGSKeyword*                _helmetKeyword{ nullptr };
		OSF::API::IOSFSceneAPI*        _osf{ nullptr };
		bool                           _lastVisualSealed{ true };
		bool                           _sceneGraphProxySupported{ false };
		bool                           _stowedHelmetDesired{ false };
		std::uint16_t                  _stowedRetryFrames{ 0 };
		std::uint32_t                  _stowedRetryHelmetForm{ 0 };
		HelmetProfileSet              _profiles;
		std::unordered_map<std::uint32_t, const HelmetProfile*> _resolvedProfiles;
		std::size_t                   _profilesHash{ 0 };
		bool                          _profilesFilePresent{ false };
		std::uint16_t                 _profilesPollCountdown{ 0 };
		RE::NiPointer<RE::NiAVObject> _proxy;
		RE::NiPointer<RE::NiAVObject> _proxyActorRoot;
		std::uint32_t                 _proxyHelmetForm{ 0 };
		ProxyLocation                 _proxyLocation{ ProxyLocation::kDestroyed };
		std::uint8_t                  _proxyTransformLogDelay{ 0 };
		ProxyAttachment               _stowRestAttachment;
		ProceduralSpring              _stowSpring;
		std::chrono::steady_clock::time_point _stowSpringTimestamp;
		bool                           _stowSpringClockInitialized{ false };
		// One-shot for the process, not per proxy: ResetStowSpring() must leave
		// it set or the bring-up line repeats on every fast travel and hitch.
		bool                           _stowSpringMotionConfirmed{ false };
	};
}

