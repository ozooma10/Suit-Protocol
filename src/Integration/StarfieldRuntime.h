#pragma once

#include "Config.h"
#include "Core/HelmetProfiles.h"
#include "Core/Runtime.h"
#include "Integration/OSFSceneAPI.h"

namespace SuitProtocol
{
	struct EnvironmentIdentity
	{
		std::uint32_t cellFormID{ 0 };
		std::uint32_t locationFormID{ 0 };
		std::uint32_t shipFormID{ 0 };

		bool operator==(const EnvironmentIdentity&) const = default;
	};

	struct EnvironmentProbe
	{
		EnvironmentIdentity identity;
		std::uint32_t       worldspaceFormID{ 0 };
		bool                playerPresent{ false };
		bool                cellAttached{ false };
		bool                cellInterior{ false };
		bool                cellExterior{ false };
		bool                usesPlanetGravity{ false };
		bool                locationNotSealed{ false };
		bool                shipNotSealed{ false };
		bool                shipInSpace{ false };
		std::optional<bool> breathablePlanetAtmosphere;
		float               vanillaHideValue{ 0.0F };

		[[nodiscard]] bool NotSealedEnvironment() const
		{
			return locationNotSealed || shipNotSealed;
		}
	};

	class StarfieldRuntime final : public IRuntime
	{
	public:
		StarfieldRuntime(const Settings& a_settings, bool a_gameVersionVerified);

		bool Initialize();
		[[nodiscard]] bool AnimationAvailable();
		[[nodiscard]] std::uint64_t RegisterSceneEventCallback(
			OSF::API::OSFSceneEventCallback a_callback, void* a_context,
			std::int32_t a_sceneFilter, std::int32_t a_eventMask);
		[[nodiscard]] bool UnregisterSceneEventCallback(std::uint64_t a_token);
		[[nodiscard]] bool IsLoading() const;
		[[nodiscard]] bool PlayerAvailableForTransition(
			std::int32_t a_ownSceneHandle,
			InterruptReason& a_reason);
		[[nodiscard]] EnvironmentIdentity ReadEnvironmentIdentity() const;
		[[nodiscard]] EnvironmentProbe ProbeEnvironment() const;
		void LogEnvironmentDiagnostics(const EnvironmentProbe& a_probe) const;

		[[nodiscard]] bool VisualSealed() const override;
		void SetVisualSealed(bool a_sealed) override;
		[[nodiscard]] std::int32_t StartTransition(
			TargetState a_target, AnimationStyle a_style, std::uint64_t a_generation) override;
		void StopTransition(std::int32_t a_handle) override;
		void SetStowedHelmetVisible(bool a_visible) override;

		// Backward-compatible, game-thread diagnostic commands. Production
		// animation props are owned by OSF; only the stow path is persistent.
		void ShowHandProxy();
		void AttachStowedProxy();
		void StashProxy();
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
			kStow,
			// Still attached to the stow node, hidden by a sub-pixel scale.
			// Measured 2026-07-30: scene-graph topology changes on this
			// subtree are the hitch — AttachChild ~72 ms fresh / ~145 ms on
			// reattach, DetachChild 35–45 ms — so hide/show must not touch
			// topology. A local-transform write is the proven cheap lever.
			kStashed
		};

		void LoadHelmetProfiles();
		void ResolveHelmetProfiles();
		// Cheap once-a-second stat of the profiles file; reloads and re-places a
		// live stow when it changed. See ReapplyProxyPlacement.
		void PollHelmetProfilesFile();
		[[nodiscard]] bool HelmetProfilesFileChanged(std::string& a_text);
		void ReapplyProxyPlacement();
		[[nodiscard]] RE::TESObjectARMO* ResolveEquippedHelmet() const;
		[[nodiscard]] std::uint32_t EquippedHelmetForm() const;
		[[nodiscard]] RE::NiPointer<RE::NiAVObject> ResolvePlayerRoot() const;
		[[nodiscard]] std::optional<std::uint32_t> ResolveProfileForm(
			std::string_view a_form) const;
		[[nodiscard]] const HelmetProfile& ResolveProfile(
			std::uint32_t a_formID) const;
		[[nodiscard]] bool EnsureProxy();
		[[nodiscard]] RE::NiNode* ResolveProxyTarget(
			const RE::NiPointer<RE::NiAVObject>& a_root,
			std::string_view a_node);
		[[nodiscard]] bool AttachProxy(
			ProxyLocation a_location, const ProxyAttachment& a_attachment);
		[[nodiscard]] bool DetachProxy();
		void ApplyTransform(
			RE::NiAVObject& a_object, const ProxyAttachment& a_attachment) const;
		void AcquireOSF();

		Settings                       _settings;
		bool                           _gameVersionVerified{ false };
		RE::ActorValueInfo*            _hideHelmetAV{ nullptr };
		RE::BGSKeyword*                _notSealedEnvironmentKeyword{ nullptr };
		RE::BGSConditionForm*          _breathableAtmosphereCondition{ nullptr };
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
		RE::NiPointer<RE::NiAVObject> _proxyTarget;
		std::string                   _proxyTargetName;
	};
}

