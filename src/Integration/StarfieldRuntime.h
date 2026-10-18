#pragma once

#include "Config.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetPresentation.h"
#include "Integration/HairVisibility.h"
#include "Integration/HairCompression.h"
#include "Integration/HairCompressProbe.h"
#include "Integration/HairHatProbe.h"

#include <chrono>
#include "Core/Runtime.h"
#include "Integration/OSFSceneAPI.h"

namespace SuitProtocol
{
	class StarfieldRuntime final : public IRuntime
	{
	public:
		StarfieldRuntime(const Settings& a_settings, bool a_gameVersionVerified);

		bool Initialize();
		[[nodiscard]] bool AnimationAvailable();
		[[nodiscard]] std::uint64_t RegisterSceneEventCallback(
			OSF::API::OSFSceneEventCallback a_callback, void* a_context,
			std::int32_t a_sceneFilter, std::int32_t a_eventMask);
		[[nodiscard]] bool EngineMutationBlocked() const noexcept;
		[[nodiscard]] bool IsLoading() const;
		[[nodiscard]] bool PlayerAvailableForTransition(
			std::int32_t a_ownSceneHandle,
			InterruptReason& a_reason);
		[[nodiscard]] EnvironmentIdentity ReadEnvironmentIdentity() const;
		[[nodiscard]] EnvironmentProbe ProbeEnvironment() const;
		void LogEnvironmentDiagnostics(const EnvironmentProbe& a_probe) const;

		[[nodiscard]] bool VisualSealed() const override;
		void RefreshHelmetPresentation();
		void MaintainHelmetPresentation();
		[[nodiscard]] std::optional<bool> VanillaSealed() const { return _vanillaSealed; }
		void SetVisualSealed(bool a_sealed) override;
		void SetHairSuppressed(bool a_suppressed) override;
		void SetHairFade(float a_target, float a_seconds) override;
		void SetHairCompression(float a_target, float a_seconds) override;
		void TickHairVisibility(bool a_loading);
		void ResetHairVisibilityForLoad();
		[[nodiscard]] std::int32_t StartTransition(
			const Request& a_request) override;
		[[nodiscard]] std::int32_t StartHelmetHold() override;
		void StopTransition(std::int32_t a_handle) override;
		void SetStowedHelmetVisible(bool a_visible) override;
		void BeginStowedHelmetHandoff() override;

		// Game-thread diagnostic command for clearing the persistent stow clone.
		void DestroyProxy();
		void Notify(std::string_view a_message) override;

		void TickProxyMaintenance(bool a_loading);
		void ApplySettings(const LiveSettings& a_live);
		void LogHelmetDiagnostics() const;
		[[nodiscard]] bool HasEquippedHelmet() const;
		// Frame-drain owner: refresh after equipment events or world/load changes.
		void InvalidateEquippedHelmet() { _equippedHelmet.reset(); }
		[[nodiscard]] std::uint32_t EquippedHelmetForm() const;
		// Automatic motion plays only for helmets with a fitted profile.
		[[nodiscard]] bool EquippedHelmetFitted() const;
		// Swimming and scripted-scene deferrals from the actor's own flag word.
		[[nodiscard]] DeferralReason ReadBodyDeferral() const;

	private:
		enum class ProxyLocation
		{
			kDetached,
			kStow,
			// Still attached to the stow node, hidden by a sub-pixel scale.
			// The 2026-07-30 guarded attach/detach timings included validation
			// overhead (~72/145 ms attach, 35–45 ms detach). Keep the accepted
			// transform-only hide/show path; native-only profiling now separates
			// engine cost from the wrapper's checks.
			kStashed
		};
		enum class StowHandoffPhase
		{
			kInactive,
			kPending,
			kActive
		};


		// A cosmetic preference/override value, or nullopt when the read faulted
		// because the engine was rebuilding the value's cache.
		[[nodiscard]] std::optional<float> ReadHideActorValue(
			RE::PlayerCharacter& a_player, RE::ActorValueInfo* a_value = nullptr) const;

		void LoadHelmetProfiles();
		void ResolveHelmetProfiles();
		// Opt-in content poll; reloads and re-places a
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
		[[nodiscard]] bool EnsureProxy(bool a_loading = false);
		void AttachStowedProxy(bool a_loading = false);
		void StashProxy();
		void TickStowHandoff(bool a_loading = false);
		void CancelStowHandoff();
		void ClearProxyBinding();
		[[nodiscard]] RE::NiNode* ResolveProxyTarget(
			const RE::NiPointer<RE::NiAVObject>& a_root,
			std::string_view a_node);
		[[nodiscard]] bool AttachProxy(
			const ProxyAttachment& a_attachment, bool a_loading = false);
		[[nodiscard]] bool DetachProxy();
		[[nodiscard]] bool DetachProxyForRebind();
		void ApplyTransform(
			RE::NiAVObject& a_object, const ProxyAttachment& a_attachment) const;
		void AcquireOSF();

		[[nodiscard]] std::int32_t StartPlayerScene(const std::string& a_scene);
		Settings                       _settings;
		bool                           _gameVersionVerified{ false };
		RE::ActorValueInfo*            _hideHelmetAV{ nullptr };
		RE::ActorValueInfo*            _forceHideHelmetAV{ nullptr };
		RE::BGSConditionForm*          _helmetHideCondition{ nullptr };
		RE::TESConditionItem*          _helmetBreathableItem{ nullptr };
		RE::TESConditionItem*          _helmetHazardItem{ nullptr };
		HelmetPresentation             _presentation;
		HelmetPresentation::Values     _presentationValues;
		std::optional<bool>             _vanillaSealed;
		bool                           _canHideHelmet{ false };
		bool                           _observedVisualSealed{ true };
		std::uint32_t                  _presentationEpoch{};
		RE::BGSKeyword*                _notSealedEnvironmentKeyword{ nullptr };
		RE::BGSConditionForm*          _breathableAtmosphereCondition{ nullptr };
		RE::BGSKeyword*                _spacesuitHelmetKeyword{ nullptr };
		RE::BGSKeyword*                _helmetKeyword{ nullptr };
		// Engaged nullptr means a completed scan found no helmet.
		mutable std::optional<RE::TESObjectARMO*> _equippedHelmet;
		OSF::API::IOSFSceneAPI*        _osf{ nullptr };
		bool                           _lastVisualSealed{ true };
		// Cached-value fast path: 0 unchecked, 1 matches 1.16.244, -1 disabled.
		mutable std::int8_t            _hideValueFastPath{ 0 };
		mutable std::uint32_t          _hideValueFaults{ 0 };
		HairVisibility                 _hairVisibility;
		HairCompression                _hairCompression;
#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE
		HairCompressProbe              _hairCompressProbe;
		HairHatProbe                   _hairHatProbe;
#endif
		bool                           _sceneGraphProxySupported{ false };
		bool                           _stowedHelmetDesired{ false };
		std::uint16_t                  _stowedRetryFrames{ 0 };
		std::uint32_t                  _stowedRetryHelmetForm{ 0 };
		StowHandoffPhase              _stowHandoffPhase{ StowHandoffPhase::kInactive };
		std::chrono::steady_clock::time_point _stowHandoffStarted{};
		HelmetProfileSet              _profiles;
		std::unordered_map<std::uint32_t, const HelmetProfile*> _resolvedProfiles;
		std::size_t                   _profilesHash{ 0 };
		bool                          _profilesFilePresent{ false };
		std::uint16_t                 _profilesPollCountdown{ 0 };
		RE::NiPointer<RE::NiAVObject> _proxy;
		RE::NiPointer<RE::NiAVObject> _proxyActorRoot;
		std::uint32_t                 _proxyHelmetForm{ 0 };
		ProxyLocation                 _proxyLocation{ ProxyLocation::kDetached };
		RE::NiPointer<RE::NiAVObject> _proxyTarget;
		std::string                   _proxyTargetName;
	};
}

