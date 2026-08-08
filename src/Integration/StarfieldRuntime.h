#pragma once

#include "Config.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/OverlayRouteFlow.h"
#include "Core/StudioPreviewValidation.h"

#include <chrono>
#include "Core/Runtime.h"
#include "Integration/OSFOverlayAPI.h"
#include "Integration/OSFSceneAPI.h"
#include "Integration/StudioHelmetPreviewAPI.h"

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
		[[nodiscard]] std::uint64_t RegisterOverlayEventCallback(
			OSF::API::OSFOverlayCallback a_callback, void* a_context);
		[[nodiscard]] OverlayRouteEffect ConsumeOverlayEvent(
			const OSF::API::OSFOverlayEvent& a_event, double a_nowSeconds);
		[[nodiscard]] OverlayRouteEffect TickOverlayRoute(double a_nowSeconds);
		[[nodiscard]] bool EngineMutationBlocked() const noexcept;
		[[nodiscard]] bool IsLoading() const;
		[[nodiscard]] bool PlayerAvailableForTransition(
			std::int32_t a_ownSceneHandle,
			InterruptReason& a_reason,
			bool a_allowSceneSuspension = false);
		[[nodiscard]] EnvironmentIdentity ReadEnvironmentIdentity() const;
		[[nodiscard]] EnvironmentProbe ProbeEnvironment() const;
		void LogEnvironmentDiagnostics(const EnvironmentProbe& a_probe) const;

		[[nodiscard]] bool VisualSealed() const override;
		void SetVisualSealed(bool a_sealed) override;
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
		[[nodiscard]] std::uint32_t EquippedHelmetForm() const;
		[[nodiscard]] bool StowedHelmetDesired() const noexcept;
		void SetStudioAttachments(const ValidatedStudioPreviewSetup& a_setup);
		void ClearStudioAttachments();

	private:
		enum class ProxyLocation
		{
			kDetached,
			kStow,
			// Still attached to the stow node, hidden by a sub-pixel scale.
			// Measured 2026-07-30: scene-graph topology changes on this
			// subtree are the hitch — AttachChild ~72 ms fresh / ~145 ms on
			// reattach, DetachChild 35–45 ms — so hide/show must not touch
			// topology. A local-transform write is the proven cheap lever.
			kStashed
		};
		enum class StowHandoffPhase
		{
			kInactive,
			kPending,
			kActive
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

		[[nodiscard]] std::int32_t StartOverlayRoute(
			OverlayRouteIntent a_intent, std::string_view a_initialStation,
			std::string_view a_destination);
		void RetireOverlayRoute(std::int32_t a_handle, bool a_notifyOSF);
		[[nodiscard]] std::int32_t StartPlayerScene(const std::string& a_scene);
		Settings                       _settings;
		bool                           _gameVersionVerified{ false };
		RE::ActorValueInfo*            _hideHelmetAV{ nullptr };
		RE::BGSKeyword*                _notSealedEnvironmentKeyword{ nullptr };
		RE::BGSConditionForm*          _breathableAtmosphereCondition{ nullptr };
		RE::BGSKeyword*                _spacesuitHelmetKeyword{ nullptr };
		RE::BGSKeyword*                _helmetKeyword{ nullptr };
		OSF::API::IOSFSceneAPI*        _osf{ nullptr };
		OSF::API::IOSFOverlayAPI*      _overlay{ nullptr };
		std::uint64_t                  _overlayOwner{};
		std::uint16_t                  _overlayOwnerRetryFrames{};
		std::uint64_t                  _overlayRequestToken{ 1 };
		OverlayRouteFlow               _overlayFlow;
		std::uint16_t                  _overlayRetirementRetryFrames{};
		bool                           _lastVisualSealed{ true };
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
		std::optional<ProxyAttachment> _studioStowOverride;
		std::optional<ProxyAttachment> _studioHandoffOverride;
		std::uint32_t                  _studioHandoffHoldMs{};
		std::uint32_t                  _studioHandoffSettleMs{};
	};
}

