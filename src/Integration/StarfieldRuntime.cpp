#include "Integration/StarfieldRuntime.h"

#include "RE/B/BSScriptUtil.h"

namespace SuitProtocol
{
	namespace
	{
		constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;

		RE::ActorValueInfo* LookupActorValue(std::string_view a_editorID)
		{
			const std::string editorID{ a_editorID };
			return RE::TESForm::LookupByEditorID<RE::ActorValueInfo>(
				RE::BSFixedString(editorID.c_str()));
		}
	}

	StarfieldRuntime::StarfieldRuntime(const Settings& a_settings) :
		_settings(a_settings)
	{}

	bool StarfieldRuntime::Initialize()
	{
		_hideHelmetAV = LookupActorValue(_settings.hideHelmetActorValue);

		if (!_hideHelmetAV &&
			!_settings.hideHelmetActorValue.ends_with("_AV")) {
			const std::string canonicalEditorID =
				_settings.hideHelmetActorValue + "_AV";
			_hideHelmetAV = LookupActorValue(canonicalEditorID);
			if (_hideHelmetAV) {
				REX::WARN(
					"[Runtime] actor value '{}' was not found; resolved canonical '{}' instead",
					_settings.hideHelmetActorValue, canonicalEditorID);
			}
		}

		if (!_hideHelmetAV) {
			_hideHelmetAV =
				RE::TESForm::LookupByID<RE::ActorValueInfo>(
					kVanillaHideHelmetActorValueFormID);
			if (_hideHelmetAV) {
				REX::WARN(
					"[Runtime] actor-value editor-ID lookup failed; using vanilla FormID {:08X}",
					kVanillaHideHelmetActorValueFormID);
			}
		}

		if (!_hideHelmetAV) {
			REX::ERROR("[Runtime] actor value '{}' was not found; helmet rendering is unavailable",
				_settings.hideHelmetActorValue);
			return false;
		}
		AcquireOSF();
		_lastVisualSealed = VisualSealed();
		REX::INFO("[Runtime] render-only helmet actor value resolved to {:08X}",
			_hideHelmetAV->formID);
		return true;
	}

	void StarfieldRuntime::AcquireOSF()
	{
		if (!_osf) {
			_osf = OSF::API::RequestSceneAPI();
			if (_osf) {
				REX::INFO("[Runtime] OSF Animation native scene API connected (ABI {:#x})",
					_osf->GetInterfaceVersion());
			}
		}
	}

	bool StarfieldRuntime::AnimationAvailable()
	{
		AcquireOSF();
		return _osf && _osf->IsReady();
	}

	bool StarfieldRuntime::VisualSealed() const
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !_hideHelmetAV) {
			return _lastVisualSealed;
		}
		// Zero means vanilla should show the equipped helmet; one is the breathable
		// cosmetic-hide request. Equipment itself is never removed.
		return player->GetActorValue(*_hideHelmetAV) < 0.5f;
	}

	void StarfieldRuntime::SetVisualSealed(bool a_sealed)
	{
		if (_lastVisualSealed == a_sealed && VisualSealed() == a_sealed) {
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !_hideHelmetAV) {
			_lastVisualSealed = a_sealed;
			return;
		}
		player->SetActorValue(*_hideHelmetAV, a_sealed ? 0.0f : 1.0f);
		_lastVisualSealed = a_sealed;
		REX::DEBUG("[Runtime] helmet presentation -> {}", a_sealed ? "SEALED" : "UNSEALED");
	}

	std::uint32_t StarfieldRuntime::EquippedHelmetForm() const
	{
		// Runtime proxy extraction is intentionally isolated behind this seam. Until
		// the mesh feasibility spike lands, no inventory object is fabricated.
		return 0;
	}

	bool StarfieldRuntime::FlashlightEnabled() const
	{
		// The actor-value presentation seam does not deliberately touch the light.
		// A verified engine getter/setter can replace this no-op snapshot later.
		return false;
	}

	void StarfieldRuntime::RestoreFlashlight(bool)
	{}

	std::int32_t StarfieldRuntime::StartTransition(
		TargetState a_target, AnimationStyle a_style, std::uint64_t)
	{
		AcquireOSF();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!_osf || !_osf->IsReady() || !player) {
			return 0;
		}

		OSF::API::OSFStartOptions options;
		options.stripMode = 0;
		options.fadeMode = 0;
		options.inPlaceMode = 1;
		options.playerControlMode = 0;
		options.lockPlayerMode =
			(a_style == AnimationStyle::kFull && _settings.lockPlayerForFullAnimation) ? 1 : 0;
		options.speed = a_style == AnimationStyle::kQuick ?
			_settings.quickAnimationSpeed : _settings.fullAnimationSpeed;
		options.blendIn = a_style == AnimationStyle::kQuick ? 0.1f : 0.25f;

		RE::Actor* actors[]{ player };
		const char* scene = a_target == TargetState::kSealed ?
			_settings.sealScene.c_str() : _settings.unsealScene.c_str();
		const auto handle = _osf->StartScene(actors, 1, scene, options);
		REX::INFO("[Runtime] OSF scene '{}' -> handle {:#010x}", scene, handle);
		return handle;
	}

	void StarfieldRuntime::StopTransition(std::int32_t a_handle)
	{
		if (_osf && a_handle != 0) {
			_osf->StopScene(a_handle);
		}
	}

	void StarfieldRuntime::ShowHandProxy()
	{
		REX::TRACE("[Proxy] show-hand cue (proxy spike not enabled)");
	}

	void StarfieldRuntime::AttachStowedProxy()
	{
		REX::TRACE("[Proxy] attach-stow cue (proxy spike not enabled)");
	}

	void StarfieldRuntime::CleanupTransientProxy()
	{
		REX::TRACE("[Proxy] transient cleanup");
	}

	void StarfieldRuntime::DestroyAllProxies()
	{
		REX::TRACE("[Proxy] destroy all owned proxies");
	}

	void StarfieldRuntime::PlaySealFeedback()
	{
		REX::DEBUG("[Feedback] seal cue");
	}

	void StarfieldRuntime::PlayUnsealFeedback()
	{
		REX::DEBUG("[Feedback] unseal cue");
	}

	void StarfieldRuntime::Notify(std::string_view a_message)
	{
		auto* game = RE::GameVM::GetSingleton();
		auto* vm = game ? game->GetVM() : nullptr;
		if (!vm) {
			return;
		}
		const std::string message{ a_message };
		vm->DispatchStaticCall(
			"Debug", "Notification",
			[&](RE::BSScrapArray<RE::BSScript::Variable>& a_args) {
				a_args.clear();
				a_args.resize(1);
				RE::BSScript::PackVariable(
					a_args[0], RE::BSFixedString(message.c_str()));
				return true;
			},
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
	}
}

