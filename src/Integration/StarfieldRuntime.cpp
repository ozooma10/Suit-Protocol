#include "Integration/StarfieldRuntime.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"

namespace SuitProtocol
{
	namespace
	{
		constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;
		constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U);
		constexpr std::string_view kSpacesuitHelmetKeywordEditorID =
			"ArmorTypeSpacesuitHelmet";
		constexpr std::string_view kHelmetKeywordEditorID = "ArmorTypeHelmet";
		constexpr std::string_view kNotSealedEnvironmentKeywordEditorID =
			"ENV_Loc_NotSealedEnvironment";
		constexpr RE::TESFormID kBreathableAtmosphereConditionFormID =
			0x0020E1D9;
		constexpr std::string_view kBreathableAtmosphereConditionEditorID =
			"ENV_CND_NotSealedLocationDoorScript_BreathableAtmosphere";
		// Starfield 1.16.244: RVA 0x00B4E650. Recovered from the registered
		// Papyrus GetCurrentLocation native and verified against versionlib.
		constexpr std::uint64_t kGetCurrentLocationID{ 63412 };
		constexpr float kDegreesToRadians = 0.01745329251994329577F;
		// ~1s at 60fps. A stat call is cheap, but not cheap enough to run on
		// every frame of a game that also has to render.
		constexpr std::uint16_t kProfilesPollFrames = 60;
		// Hidden-stow scale: sub-pixel at any distance, but far enough from
		// zero that nothing in the engine divides by a degenerate scale.
		constexpr float kStashedProxyScale = 0.0001F;

		RE::ActorValueInfo* LookupActorValue(std::string_view a_editorID)
		{
			const std::string editorID{ a_editorID };
			return RE::TESForm::LookupByEditorID<RE::ActorValueInfo>(
				RE::BSFixedString(editorID.c_str()));
		}

		[[nodiscard]] bool IsMenuOpen(const char* a_name)
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::BSFixedString(a_name));
		}

		[[nodiscard]] const char* FormEditorID(const RE::TESForm* a_form)
		{
			const char* editorID = a_form ? a_form->GetFormEditorID() : nullptr;
			return editorID && *editorID ? editorID : "<none>";
		}

		[[nodiscard]] RE::BGSLocation* ResolveCurrentLocation(
			RE::TESObjectREFR* a_reference)
		{
			if (!a_reference) {
				return nullptr;
			}

			// The current CommonLibSF PlayerCharacter layout places its declared
			// location member over unrelated runtime data. Calling the engine
			// accessor avoids interpreting that data as a BGSLocation pointer.
			using func_t = decltype(&RE::TESObjectREFR::GetCurrentLocation);
			static REL::Relocation<func_t> func{
				REL::ID(kGetCurrentLocationID)
			};
			return func(a_reference);
		}

		[[nodiscard]] bool HasKeywordInLocationHierarchy(
			RE::BGSLocation* a_location, RE::BGSKeyword* a_keyword)
		{
			if (!a_keyword) {
				return false;
			}

			// Location parent chains are expected to be shallow. The cap also
			// protects diagnostics/classification from malformed mod data.
			for (std::uint8_t depth = 0; a_location && depth < 32; ++depth) {
				if (a_location->HasKeyword(a_keyword)) {
					return true;
				}
				auto* parent = a_location->parentLocation.get();
				if (parent == a_location) {
					break;
				}
				a_location = parent;
			}
			return false;
		}

		[[nodiscard]] bool EqualNoCase(
			std::string_view a_lhs, std::string_view a_rhs)
		{
			if (a_lhs.size() != a_rhs.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_lhs.size(); ++i) {
				const auto lhs = static_cast<unsigned char>(a_lhs[i]);
				const auto rhs = static_cast<unsigned char>(a_rhs[i]);
				if (std::tolower(lhs) != std::tolower(rhs)) {
					return false;
				}
			}
			return true;
		}

		[[nodiscard]] std::optional<std::uint32_t> ParseHex(
			std::string_view a_value)
		{
			if (a_value.starts_with("0x") || a_value.starts_with("0X")) {
				a_value.remove_prefix(2);
			}
			if (a_value.empty()) {
				return std::nullopt;
			}
			std::uint32_t result{};
			const auto [end, error] = std::from_chars(
				a_value.data(), a_value.data() + a_value.size(), result, 16);
			if (error != std::errc{} || end != a_value.data() + a_value.size()) {
				return std::nullopt;
			}
			return result;
		}

		[[nodiscard]] RE::NiMatrix3 RotationFromRadians(
			const std::array<float, 3>& a_rotation)
		{
			const float x = a_rotation[0];
			const float y = a_rotation[1];
			const float z = a_rotation[2];
			const float sx = std::sin(x);
			const float cx = std::cos(x);
			const float sy = std::sin(y);
			const float cy = std::cos(y);
			const float sz = std::sin(z);
			const float cz = std::cos(z);

			const RE::NiMatrix3 rotateX{
				1.0F, 0.0F, 0.0F, 0.0F,
				0.0F, cx, -sx, 0.0F,
				0.0F, sx, cx, 0.0F
			};
			const RE::NiMatrix3 rotateY{
				cy, 0.0F, sy, 0.0F,
				0.0F, 1.0F, 0.0F, 0.0F,
				-sy, 0.0F, cy, 0.0F
			};
			const RE::NiMatrix3 rotateZ{
				cz, -sz, 0.0F, 0.0F,
				sz, cz, 0.0F, 0.0F,
				0.0F, 0.0F, 1.0F, 0.0F
			};
			return rotateZ * rotateY * rotateX;
		}

		// Authored XYZ degrees, in the authoring tool's sense of them.
		//
		// RotationFromRadians builds the textbook right-handed Rz*Ry*Rx for
		// column vectors, and the log confirms that exact matrix reaches
		// local.rotate - but the engine renders its INVERSE. Proven in game
		// 2026-07-30: identity is indistinguishable between Studio and the game,
		// while an authored Rx(+90) needed Rx(-90) in the file to match Studio's
		// Rx(+90). Transposing (= inverting, for a pure rotation) is what makes
		// an authored angle mean the same thing on both sides.
		[[nodiscard]] RE::NiMatrix3 RotationFromDegrees(
			const std::array<float, 3>& a_rotation)
		{
			return RotationFromRadians({
				a_rotation[0] * kDegreesToRadians,
				a_rotation[1] * kDegreesToRadians,
				a_rotation[2] * kDegreesToRadians
			}).Transpose();
		}

		void LogTransform(
			std::string_view a_label, const RE::NiTransform& a_transform)
		{
			REX::INFO(
				"[Proxy] transform {}: T ({:.6f}, {:.6f}, {:.6f}) S {:.6f} "
				"R [{:.6f}, {:.6f}, {:.6f}; {:.6f}, {:.6f}, {:.6f}; "
				"{:.6f}, {:.6f}, {:.6f}]",
				a_label,
				a_transform.translate.x,
				a_transform.translate.y,
				a_transform.translate.z,
				a_transform.scale,
				a_transform.rotate[0].x,
				a_transform.rotate[0].y,
				a_transform.rotate[0].z,
				a_transform.rotate[1].x,
				a_transform.rotate[1].y,
				a_transform.rotate[1].z,
				a_transform.rotate[2].x,
				a_transform.rotate[2].y,
				a_transform.rotate[2].z);
		}
	}

	StarfieldRuntime::StarfieldRuntime(
		const Settings& a_settings, bool a_gameVersionVerified) :
		_settings(a_settings),
		_gameVersionVerified(a_gameVersionVerified)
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

		_spacesuitHelmetKeyword =
			RE::TESForm::LookupByEditorID<RE::BGSKeyword>(
				RE::BSFixedString(kSpacesuitHelmetKeywordEditorID.data()));
		_helmetKeyword =
			RE::TESForm::LookupByEditorID<RE::BGSKeyword>(
				RE::BSFixedString(kHelmetKeywordEditorID.data()));
		if (!_spacesuitHelmetKeyword && !_helmetKeyword) {
			REX::WARN("[Runtime] helmet keywords were not found; equipped-helmet detection will use biped slots only");
		} else {
			REX::INFO("[Runtime] helmet keywords resolved: spacesuit={}, generic={}",
				_spacesuitHelmetKeyword != nullptr, _helmetKeyword != nullptr);
		}

		_notSealedEnvironmentKeyword =
			RE::TESForm::LookupByEditorID<RE::BGSKeyword>(RE::BSFixedString(
				kNotSealedEnvironmentKeywordEditorID.data()));
		_breathableAtmosphereCondition =
			RE::TESForm::LookupByEditorID<RE::BGSConditionForm>(RE::BSFixedString(
				kBreathableAtmosphereConditionEditorID.data()));
		if (!_breathableAtmosphereCondition) {
			// CNDF records are not consistently present in the runtime editor-ID
			// index. This Starfield.esm FormID is the verified outer condition
			// whose single CTDA delegates to the complete atmosphere test.
			_breathableAtmosphereCondition =
				RE::TESForm::LookupByID<RE::BGSConditionForm>(
					kBreathableAtmosphereConditionFormID);
		}
		if (!_notSealedEnvironmentKeyword || !_breathableAtmosphereCondition) {
			REX::WARN(
				"[Environment] vanilla forms incomplete: not-sealed keyword={} atmosphere condition={}",
				_notSealedEnvironmentKeyword != nullptr,
				_breathableAtmosphereCondition != nullptr);
		} else {
			REX::INFO(
				"[Environment] vanilla not-sealed keyword {:08X} and atmosphere condition {:08X} resolved",
				_notSealedEnvironmentKeyword->formID,
				_breathableAtmosphereCondition->formID);
		}

		if (_gameVersionVerified) {
			std::string sceneGraphError;
			_sceneGraphProxySupported = OSF::RE::EnsureResolved(&sceneGraphError);
			if (_sceneGraphProxySupported) {
				REX::INFO("[Proxy] verified scene-graph API: {}", OSF::RE::StatusText());
			} else if (_settings.helmetProxyEnabled) {
				REX::ERROR("[Proxy] disabled: {}", sceneGraphError);
			}
		} else if (_settings.helmetProxyEnabled) {
			REX::WARN(
				"[Proxy] disabled on an unverified game version; address-library IDs were not resolved");
		}

		LoadHelmetProfiles();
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

	std::uint64_t StarfieldRuntime::RegisterSceneEventCallback(
		OSF::API::OSFSceneEventCallback a_callback, void* a_context,
		std::int32_t a_sceneFilter, std::int32_t a_eventMask)
	{
		AcquireOSF();
		return _osf ? _osf->RegisterSceneEventCallback(
			a_callback, a_context, a_sceneFilter, a_eventMask) : 0;
	}

	bool StarfieldRuntime::UnregisterSceneEventCallback(std::uint64_t a_token)
	{
		return _osf && _osf->UnregisterSceneEventCallback(a_token);
	}

	void StarfieldRuntime::LoadHelmetProfiles()
	{
		_resolvedProfiles.clear();
		if (!_settings.helmetProxyEnabled) {
			REX::INFO("[Proxy] helmet proxy support disabled by settings");
			return;
		}
		if (!_sceneGraphProxySupported) {
			REX::WARN("[Proxy] helmet proxy support is unavailable on this runtime");
			return;
		}

		// Unconditional: the baseline the hot-reload poll compares against has to
		// exist even when this load fails, or a file that never becomes valid
		// would re-report its parse error once a second forever.
		std::string text;
		(void) HelmetProfilesFileChanged(text);

		std::string error;
		if (!_profiles.Load(_settings.helmetProfilesFile, error)) {
			REX::WARN("[Proxy] profile file '{}' was not loaded: {}; using standard fallback",
				_settings.helmetProfilesFile, error);
			return;
		}

		ResolveHelmetProfiles();
		if (_settings.helmetProfilesHotReload) {
			REX::INFO("[Proxy] watching '{}' for live edits",
				_settings.helmetProfilesFile);
		}
	}

	void StarfieldRuntime::ResolveHelmetProfiles()
	{
		_resolvedProfiles.clear();
		for (const auto& profile : _profiles.Profiles()) {
			const auto formID = ResolveProfileForm(profile.form);
			if (!formID) {
				REX::WARN("[Proxy] profile form '{}' could not be resolved", profile.form);
				continue;
			}
			if (_resolvedProfiles.contains(*formID)) {
				REX::WARN("[Proxy] multiple entries resolve to {:08X}; last profile wins",
					*formID);
			}
			_resolvedProfiles[*formID] = std::addressof(profile);
			REX::INFO("[Proxy] profile '{}' ({}) -> {:08X}", profile.form,
				HelmetProfileSet::KindName(profile.kind), *formID);
		}
		const auto& fallback = _profiles.Fallback();
		REX::INFO("[Proxy] loaded {} profile(s), resolved {}; fallback stow '{}' pos ({:.6f}, {:.6f}, {:.6f}) rot ({:.3f}, {:.3f}, {:.3f}) scale {:.3f}",
			_profiles.Profiles().size(), _resolvedProfiles.size(),
			fallback.stow.node,
			fallback.stow.position[0], fallback.stow.position[1],
			fallback.stow.position[2],
			fallback.stow.rotation[0], fallback.stow.rotation[1],
			fallback.stow.rotation[2], fallback.stow.scale);
	}

	// Reads the profiles file and reports whether its CONTENT differs from the
	// last read. Content, not the write timestamp: a mod manager's virtual
	// filesystem does not always report a faithful mtime, and an editor can
	// touch the file several times per save - the log showed three writes inside
	// 1.2s for one edit. Hashing the bytes makes a reload mean "the values
	// actually changed" and costs one read of a sub-kilobyte file per second.
	bool StarfieldRuntime::HelmetProfilesFileChanged(std::string& a_text)
	{
		a_text.clear();
		std::ifstream input{
			std::filesystem::path{ _settings.helmetProfilesFile }, std::ios::binary
		};
		const bool present = static_cast<bool>(input);
		if (present) {
			a_text.assign(
				std::istreambuf_iterator<char>{ input },
				std::istreambuf_iterator<char>{});
		}

		const std::size_t hash = present ?
			std::hash<std::string>{}(a_text) : 0;
		const bool changed =
			present != _profilesFilePresent || hash != _profilesHash;
		_profilesFilePresent = present;
		_profilesHash = hash;
		return changed;
	}

	void StarfieldRuntime::PollHelmetProfilesFile()
	{
		if (!_settings.helmetProfilesHotReload || !_settings.helmetProxyEnabled ||
		    !_sceneGraphProxySupported) {
			return;
		}
		if (_profilesPollCountdown > 0) {
			--_profilesPollCountdown;
			return;
		}
		_profilesPollCountdown = kProfilesPollFrames;

		// Covers the once-a-second file read plus any resulting reload; the
		// skipped countdown frames above stay unmeasured on purpose.
		FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kProfilesPoll };
		std::string text;
		if (!HelmetProfilesFileChanged(text)) {
			return;
		}
		if (!_profilesFilePresent) {
			REX::WARN("[Proxy] profile file '{}' disappeared; keeping the loaded profiles",
				_settings.helmetProfilesFile);
			return;
		}

		// The hash is already updated, so a save caught mid-write reports its
		// parse error exactly once and the next save is picked up normally. The
		// previous profiles stay live meanwhile: HelmetProfileSet::Load leaves
		// itself untouched when it fails, so the pointers in _resolvedProfiles
		// stay valid.
		std::istringstream input{ text };
		std::string        error;
		if (!_profiles.Load(input, error)) {
			REX::WARN("[Proxy] live reload of '{}' failed: {}; keeping the previous profiles",
				_settings.helmetProfilesFile, error);
			return;
		}

		ResolveHelmetProfiles();
		ReapplyProxyPlacement();
	}

	// Moves an already-attached proxy onto the placement the freshly loaded
	// profiles describe, so an edit shows up without re-equipping the helmet.
	void StarfieldRuntime::ReapplyProxyPlacement()
	{
		if (!_proxy || _proxyLocation == ProxyLocation::kDestroyed) {
			// A stow the previous profile refused (integrated/unsupported) may be
			// allowed now: let maintenance retry on the next frame instead of
			// after the remainder of a 300-frame backoff.
			_stowedRetryFrames = 0;
			return;
		}

		const auto& profile = ResolveProfile(_proxyHelmetForm);
		if (!profile.SupportsProxy()) {
			REX::INFO("[Proxy] reloaded profile for {:08X} no longer creates a proxy",
				_proxyHelmetForm);
			DestroyAllProxies();
			return;
		}

		if (_proxyLocation == ProxyLocation::kStashed) {
			// Hidden in place; the next show applies the reloaded transform
			// (or reparents if the stow node changed).
			return;
		}

		const auto location = _proxyLocation;
		(void) AttachProxy(location, location == ProxyLocation::kHand ?
			profile.hand : profile.stow);
	}

	std::optional<std::uint32_t> StarfieldRuntime::ResolveProfileForm(
		std::string_view a_form) const
	{
		if (const auto separator = a_form.find('|'); separator != std::string_view::npos) {
			const std::string_view plugin = a_form.substr(0, separator);
			const auto localID = ParseHex(a_form.substr(separator + 1));
			auto* dataHandler = RE::TESDataHandler::GetSingleton();
			if (!localID || plugin.empty() || !dataHandler) {
				return std::nullopt;
			}

			for (auto* file : dataHandler->files) {
				if (!file || !EqualNoCase(file->fileName, plugin)) {
					continue;
				}
				// The current CommonLibSF TESFile layout exposes only the regular
				// compile index. Medium/light plugin sub-indices need a later layout.
				if (file->compileIndex >= 0xFE) {
					REX::WARN("[Proxy] profile '{}' uses a medium/light plugin; use an editor ID or full runtime FormID",
						a_form);
					return std::nullopt;
				}
				const std::uint32_t formID =
					(static_cast<std::uint32_t>(file->compileIndex) << 24U) |
					(*localID & 0x00FFFFFFU);
				return RE::TESForm::LookupByID<RE::TESObjectARMO>(formID) ?
					std::optional{ formID } : std::nullopt;
			}
			return std::nullopt;
		}

		if (const auto formID = ParseHex(a_form)) {
			if (RE::TESForm::LookupByID<RE::TESObjectARMO>(*formID)) {
				return formID;
			}
		}

		const std::string editorID{ a_form };
		if (auto* armor = RE::TESForm::LookupByEditorID<RE::TESObjectARMO>(
				RE::BSFixedString(editorID.c_str()))) {
			return armor->formID;
		}
		return std::nullopt;
	}

	bool StarfieldRuntime::AnimationAvailable()
	{
		AcquireOSF();
		return _osf && _osf->IsReady();
	}
	bool StarfieldRuntime::IsLoading() const
	{
		return !RE::PlayerCharacter::GetSingleton() || IsMenuOpen("LoadingMenu");
	}

	bool StarfieldRuntime::PlayerAvailableForTransition(
		std::int32_t a_ownSceneHandle, InterruptReason& a_reason)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || IsLoading() || !ResolvePlayerRoot()) {
			a_reason = InterruptReason::kLoading;
			return false;
		}

		if (IsMenuOpen("DialogueMenu")) {
			a_reason = InterruptReason::kDialogue;
			return false;
		}
		auto* main = RE::Main::GetSingleton();
		if ((main && main->isGameMenuPaused) || IsMenuOpen("Console") ||
			IsMenuOpen("PhotoModeMenu")) {
			a_reason = InterruptReason::kMenu;
			return false;
		}

		if (player->IsDead()) {
			a_reason = InterruptReason::kExternalScene;
			return false;
		}
		if (player->combatController) {
			a_reason = InterruptReason::kCombat;
			return false;
		}

		auto* process = player->currentProcess;
		if (!process || !process->high || !process->middleHigh) {
			a_reason = InterruptReason::kLoading;
			return false;
		}
		if (process->high->dialoguewithPlayer) {
			a_reason = InterruptReason::kDialogue;
			return false;
		}
		if (process->middleHigh->currentFurniture ||
			process->middleHigh->occupiedFurniture) {
			a_reason = InterruptReason::kFurniture;
			return false;
		}
		if (process->high->weaponAlertDrawn || process->middleHigh->aimingTarget) {
			a_reason = InterruptReason::kWeaponDrawn;
			return false;
		}

		AcquireOSF();
		if (_osf && _osf->IsReady()) {
			const auto scene = _osf->GetSceneForActor(player);
			if (scene != 0 && scene != a_ownSceneHandle) {
				a_reason = InterruptReason::kExternalScene;
				return false;
			}
		}

		return true;
	}


	EnvironmentIdentity StarfieldRuntime::ReadEnvironmentIdentity() const
	{
		EnvironmentIdentity result;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return result;
		}

		auto* ship = player->GetSpaceship(false);
		auto* location = ResolveCurrentLocation(player);
		result.cellFormID = player->parentCell ? player->parentCell->formID : 0;
		result.locationFormID = location ? location->formID : 0;
		result.shipFormID = ship ? ship->formID : 0;
		return result;
	}

	EnvironmentProbe StarfieldRuntime::ProbeEnvironment() const
	{
		EnvironmentProbe result;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return result;
		}

		result.playerPresent = true;
		auto* cell = player->parentCell;
		auto* location = ResolveCurrentLocation(player);
		auto* ship = player->GetSpaceship(false);
		result.identity = {
			.cellFormID = cell ? cell->formID : 0,
			.locationFormID = location ? location->formID : 0,
			.shipFormID = ship ? ship->formID : 0
		};

		if (cell) {
			result.cellAttached = cell->IsAttached();
			result.cellInterior = cell->IsInterior();
			result.cellExterior = cell->IsExterior();
			result.usesPlanetGravity = cell->UsesPlanetGravity();
			result.worldspaceFormID =
				cell->cellWorldspace ? cell->cellWorldspace->formID : 0;
		}

		if (_hideHelmetAV) {
			result.vanillaHideValue = player->GetActorValue(*_hideHelmetAV);
		}
		result.locationNotSealed = HasKeywordInLocationHierarchy(
			location, _notSealedEnvironmentKeyword);

		if (ship) {
			result.shipNotSealed =
				_notSealedEnvironmentKeyword &&
				ship->HasKeyword(_notSealedEnvironmentKeyword);
			result.shipInSpace = ship->IsInSpace(true);
		}

		// Bethesda uses this same condition form to decide whether an exterior
		// door's location needs ENV_Loc_NotSealedEnvironment. Its negative
		// result only proves exposure in an exterior cell; a sealed interior on
		// an airless planet remains deliberately UNKNOWN unless another signal
		// confirms it. Starfield.esm form 0x20E1D9 has one outer CTDA, which
		// delegates the complete atmosphere test to
		// ENV_CND_InBreathableAtmosphere_Any (0x23C7B8), so evaluating the head
		// evaluates the complete outer condition form.
		if (result.cellExterior && _breathableAtmosphereCondition &&
			_breathableAtmosphereCondition->conditions.head) {
			RE::ConditionCheckParams params{};
			params.actionRef.reset(player);
			result.breathablePlanetAtmosphere =
				_breathableAtmosphereCondition->conditions.head->IsTrue(params);
		}

		return result;
	}

	void StarfieldRuntime::LogEnvironmentDiagnostics(
		const EnvironmentProbe& a_probe) const
	{
		auto* cell = a_probe.identity.cellFormID ?
			RE::TESForm::LookupByID<RE::TESObjectCELL>(
				a_probe.identity.cellFormID) : nullptr;
		auto* location = a_probe.identity.locationFormID ?
			RE::TESForm::LookupByID<RE::BGSLocation>(
				a_probe.identity.locationFormID) : nullptr;
		auto* worldspace = a_probe.worldspaceFormID ?
			RE::TESForm::LookupByID<RE::TESWorldSpace>(
				a_probe.worldspaceFormID) : nullptr;
		auto* ship = a_probe.identity.shipFormID ?
			RE::TESForm::LookupByID<RE::TESObjectREFR>(
				a_probe.identity.shipFormID) : nullptr;
		const char* atmosphere = a_probe.breathablePlanetAtmosphere ?
			(*a_probe.breathablePlanetAtmosphere ?
				"BREATHABLE" : "NOT_BREATHABLE") :
			"UNAVAILABLE";

		REX::INFO(
			"[EnvironmentProbe] player={} cell={:08X} '{}' location={:08X} '{}' "
			"worldspace={:08X} '{}' ship={:08X} '{}'",
			a_probe.playerPresent,
			a_probe.identity.cellFormID, FormEditorID(cell),
			a_probe.identity.locationFormID, FormEditorID(location),
			a_probe.worldspaceFormID, FormEditorID(worldspace),
			a_probe.identity.shipFormID, FormEditorID(ship));
		REX::INFO(
			"[EnvironmentProbe] cell attached={} interior={} exterior={} "
			"planetGravity={} atmosphere={} locationNotSealed={} "
			"shipNotSealed={}",
			a_probe.cellAttached,
			a_probe.cellInterior,
			a_probe.cellExterior,
			a_probe.usesPlanetGravity,
			atmosphere,
			a_probe.locationNotSealed,
			a_probe.shipNotSealed);
		REX::INFO(
			"[EnvironmentProbe] ship inSpace={} "
			"vanillaHideAV={:.3f} visual={}",
			a_probe.shipInSpace,
			a_probe.vanillaHideValue,
			a_probe.vanillaHideValue < 0.5F ? "SEALED" : "UNSEALED");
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

	RE::TESObjectARMO* StarfieldRuntime::ResolveEquippedHelmet() const
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return nullptr;
		}

		RE::TESObjectARMO* result{};
		player->ForEachEquippedItem([&](const RE::BGSInventoryItem& a_item) {
			auto* armor = a_item.object ? a_item.object->As<RE::TESObjectARMO>() : nullptr;
			if (!armor) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			const bool occupiesHelmetSlot =
				([&] {
					std::uint32_t slots = armor->bipedModelData.bipedObjectSlots;
					for (const auto& entry : armor->modelArray) {
						if (entry.armorAddon) {
							slots |= entry.armorAddon->bipedModelData.bipedObjectSlots;
						}
					}
					return slots;
				}() & kHelmetSlotMask) != 0;
			const bool hasHelmetKeyword =
				(_spacesuitHelmetKeyword &&
					armor->HasKeyword(_spacesuitHelmetKeyword)) ||
				(_helmetKeyword && armor->HasKeyword(_helmetKeyword));
			if (!occupiesHelmetSlot && !hasHelmetKeyword) {
				return RE::BSContainer::ForEachResult::kContinue;
			}
			result = armor;
			return RE::BSContainer::ForEachResult::kStop;
		});
		return result;
	}

	std::uint32_t StarfieldRuntime::EquippedHelmetForm() const
	{
		const auto* helmet = ResolveEquippedHelmet();
		return helmet ? helmet->formID : 0;
	}

	RE::NiPointer<RE::NiAVObject> StarfieldRuntime::ResolvePlayerRoot() const
	{
		RE::NiPointer<RE::NiAVObject> root;
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			const auto loaded = player->loadedData.LockRead();
			if (*loaded) {
				root = (*loaded)->data3D;
			}
		}
		return root;
	}

	const HelmetProfile& StarfieldRuntime::ResolveProfile(
		std::uint32_t a_formID) const
	{
		const auto it = _resolvedProfiles.find(a_formID);
		// Fallback(), not Default(): the loaded file's `default` block is what
		// every helmet without its own entry uses, and on a stock install that
		// is every helmet.
		return it != _resolvedProfiles.end() ? *it->second : _profiles.Fallback();
	}

	bool StarfieldRuntime::EnsureProxy()
	{
		if (!_settings.helmetProxyEnabled || !_sceneGraphProxySupported) {
			return false;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* helmet = ResolveEquippedHelmet();
		const auto root = ResolvePlayerRoot();
		if (!player || !helmet || !root) {
			REX::WARN("[Proxy] cannot create proxy: player, equipped helmet, or player 3D is unavailable");
			return false;
		}

		if (_proxy && _proxyHelmetForm == helmet->formID &&
		    _proxyActorRoot.get() == root.get()) {
			return true;
		}
		DestroyAllProxies();
		if (_proxy) {
			REX::ERROR("[Proxy] previous proxy could not be released; refusing to replace it");
			return false;
		}

		const auto& profile = ResolveProfile(helmet->formID);
		if (!profile.SupportsProxy()) {
			REX::INFO("[Proxy] helmet {:08X} profile '{}' does not create a proxy",
				helmet->formID, HelmetProfileSet::KindName(profile.kind));
			return false;
		}

		RE::NiPointer<RE::NiAVObject> clone;
		std::string cloneError;
		bool cloned{};
		{
			// The Clone3D path can synchronously touch model data, making it
			// the prime hitch suspect on the seal/unseal edge.
			FrameProfiler::Scope scope{
				GetFrameProfiler(), PerfZone::kProxyClone };
			cloned = OSF::RE::CreateEquippedHelmetVisual(
				player, helmet, clone, &cloneError);
		}
		if (!cloned) {
			REX::WARN("[Proxy] helmet {:08X} visual creation failed: {}",
				helmet->formID, cloneError);
			return false;
		}

		clone->name = "SuitProtocol_HelmetProxy";
		_proxy = std::move(clone);
		_proxyActorRoot = root;
		_proxyHelmetForm = helmet->formID;
		_proxyLocation = ProxyLocation::kDestroyed;
		REX::INFO("[Proxy] cloned helmet {:08X} '{}' using {} profile",
			helmet->formID, helmet->GetFormEditorID(),
			HelmetProfileSet::KindName(profile.kind));
		return true;
	}

	void StarfieldRuntime::ApplyTransform(
		RE::NiAVObject& a_object, const ProxyAttachment& a_attachment) const
	{
		a_object.local.translate = {
			a_attachment.position[0],
			a_attachment.position[1],
			a_attachment.position[2]
		};
		a_object.local.rotate = RotationFromDegrees(a_attachment.rotation);
		a_object.local.scale = a_attachment.scale;
	}

	bool StarfieldRuntime::DetachProxy()
	{
		if (!_proxy) {
			return true;
		}
		auto* parent = OSF::RE::GetParent(_proxy.get());
		if (!parent) {
			return true;
		}

		FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kProxyDetach };
		std::string error;
		if (!OSF::RE::DetachChild(parent, _proxy.get(), &error)) {
			REX::ERROR("[Proxy] DetachChild failed: {}", error);
			return false;
		}
		return true;
	}

	RE::NiNode* StarfieldRuntime::ResolveProxyTarget(
		const RE::NiPointer<RE::NiAVObject>& a_root, std::string_view a_node)
	{
		if (!a_root) {
			return nullptr;
		}
		if (_proxyTarget && _proxyTargetName == a_node) {
			return _proxyTarget->GetAsNiNode();
		}

		FrameProfiler::Scope scope{
			GetFrameProfiler(), PerfZone::kProxyTargetLookup };
		RE::NiNode* targetNode{};
		if (a_node == "$ActorRoot") {
			targetNode = a_root->GetAsNiNode();
		} else {
			const std::string node{ a_node };
			const RE::BSFixedString nodeName{ node.c_str() };
			auto* targetObject = a_root->GetObjectByName(nodeName);
			targetNode = targetObject ? targetObject->GetAsNiNode() : nullptr;
		}

		if (targetNode) {
			_proxyTarget = RE::NiPointer<RE::NiAVObject>{ targetNode };
		} else {
			_proxyTarget.reset();
		}
		_proxyTargetName = targetNode ? std::string{ a_node } : std::string{};
		return targetNode;
	}

	bool StarfieldRuntime::AttachProxy(
		ProxyLocation a_location, const ProxyAttachment& a_attachment)
	{
		if (!_proxy && !EnsureProxy()) {
			return false;
		}
		const auto root = ResolvePlayerRoot();
		if (!root || root.get() != _proxyActorRoot.get()) {
			REX::WARN("[Proxy] player 3D changed before attachment");
			DestroyAllProxies();
			return false;
		}

		auto* targetNode = ResolveProxyTarget(root, a_attachment.node);
		if (!targetNode) {
			REX::WARN("[Proxy] target node '{}' was not found or is not attachable",
				a_attachment.node);
			return false;
		}

		auto* currentParent = OSF::RE::GetParent(_proxy.get());
		if (currentParent != targetNode) {
			ApplyTransform(*_proxy, a_attachment);

			std::string error;
			bool attached{};
			{
				FrameProfiler::Scope scope{
					GetFrameProfiler(), PerfZone::kProxyAttach };
				attached = currentParent ?
					OSF::RE::Reparent(_proxy.get(), targetNode, &error) :
					OSF::RE::AttachChild(targetNode, _proxy.get(), &error);
			}
			if (!attached) {
				REX::ERROR("[Proxy] {}('{}') failed: {}",
					currentParent ? "Reparent" : "AttachChild",
					a_attachment.node, error);
				// Do not retain a detached or ambiguously parented clone. A null
				// proxy makes maintenance recreate and retry it on a later frame.
				DestroyAllProxies();
				return false;
			}
			if (OSF::RE::GetParent(_proxy.get()) != targetNode) {
				REX::ERROR("[Proxy] verified attachment to '{}' did not retain the expected parent",
					a_attachment.node);
				DestroyAllProxies();
				return false;
			}
		} else {
			ApplyTransform(*_proxy, a_attachment);
		}

		_proxyLocation = a_location;
		REX::DEBUG("[Proxy] helmet {:08X} placed on '{}' at ({:.3f}, {:.3f}, {:.3f}), scale {:.3f}",
			_proxyHelmetForm, a_attachment.node,
			a_attachment.position[0], a_attachment.position[1], a_attachment.position[2],
			a_attachment.scale);
		return true;
	}

	std::int32_t StarfieldRuntime::StartTransition(
		TargetState a_target, AnimationStyle, std::uint64_t)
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
		options.lockPlayerMode = 0;
		std::copy_n("none", 5, options.camera);
		// Suit Protocol has one animated presentation: the authored scene at
		// normal speed. Legacy "quick" requests are normalized by Protocol, and
		// this hard pin prevents stale settings from accelerating playback.
		options.speed = 1.0f;
		options.blendIn = 0.25f;

		RE::Actor* actors[]{ player };
		const char* scene = a_target == TargetState::kSealed ?
			_settings.sealScene.c_str() : _settings.unsealScene.c_str();
		std::int32_t handle{};
		{
			FrameProfiler::Scope scope{
				GetFrameProfiler(), PerfZone::kSceneStart };
			handle = _osf->StartScene(actors, 1, scene, options);
		}
		REX::INFO("[Runtime] OSF scene '{}' -> handle {:#010x}", scene, handle);
		return handle;
	}

	void StarfieldRuntime::StopTransition(std::int32_t a_handle)
	{
		if (_osf && a_handle != 0) {
			FrameProfiler::Scope scope{
				GetFrameProfiler(), PerfZone::kSceneStop };
			_osf->StopScene(a_handle);
		}
	}

	void StarfieldRuntime::SetStowedHelmetVisible(bool a_visible)
	{
		const bool alreadyResolved = a_visible ?
			(_proxy && _proxyLocation == ProxyLocation::kStow) :
			(!_proxy || _proxyLocation == ProxyLocation::kDestroyed ||
			 _proxyLocation == ProxyLocation::kStashed);
		if (_stowedHelmetDesired == a_visible && alreadyResolved) {
			return;
		}

		_stowedHelmetDesired = a_visible;
		_stowedRetryFrames = 0;
		if (!a_visible) {
			StashProxy();
			return;
		}

		// A parentless clone is completed by staged maintenance. A normal
		// stashed show stays synchronous so the authored cue remains exact,
		// but it is only a transform write on the already-cached parent.
		if (_proxy && _proxyLocation == ProxyLocation::kStashed) {
			AttachStowedProxy();
		}
	}

	void StarfieldRuntime::ShowHandProxy()
	{
		if (!EnsureProxy()) {
			return;
		}
		const auto& profile = ResolveProfile(_proxyHelmetForm);
		(void) AttachProxy(ProxyLocation::kHand, profile.hand);
	}

	void StarfieldRuntime::AttachStowedProxy()
	{
		if (!EnsureProxy()) {
			return;
		}
		const auto& profile = ResolveProfile(_proxyHelmetForm);
		(void) AttachProxy(ProxyLocation::kStow, profile.stow);
	}

	// Hides the stow without touching scene-graph topology. Detach looked
	// like the natural hide lever but measured as the hitch itself
	// (2026-07-30: DetachChild 35–45 ms, reattach 145 ms — every topology
	// change on this subtree is expensive, not just the first). There is no
	// verified cull-flag contract on this runtime, so hidden means "attached
	// with sub-pixel scale": smaller than a pixel at any distance, nonzero to
	// stay clear of degenerate-scale math. Showing again is AttachProxy's
	// same-parent branch, which rewrites the full profile transform.
	// Maintenance still destroys a stashed clone on equipment or player-3D
	// changes, exactly like a visible one.
	void StarfieldRuntime::StashProxy()
	{
		if (!_proxy || _proxyLocation == ProxyLocation::kStashed) {
			return;
		}
		if (_proxyLocation == ProxyLocation::kDestroyed) {
			// A clone that never attached is not in the scene graph; there
			// is nothing to hide.
			return;
		}
		_proxy->local.scale = kStashedProxyScale;
		_proxyLocation = ProxyLocation::kStashed;
		REX::DEBUG("[Proxy] stashed helmet {:08X} in place (scale {})",
			_proxyHelmetForm, kStashedProxyScale);
	}

	void StarfieldRuntime::DestroyAllProxies()
	{
		if (_proxy) {
			if (!DetachProxy()) {
				REX::ERROR("[Proxy] retaining ownership because detach failed");
				return;
			}
			REX::DEBUG("[Proxy] destroying owned helmet proxy {:08X}",
				_proxyHelmetForm);
		}
		_proxy.reset();
		_proxyActorRoot.reset();
		_proxyTarget.reset();
		_proxyTargetName.clear();
		_proxyHelmetForm = 0;
		_proxyLocation = ProxyLocation::kDestroyed;
	}

	void StarfieldRuntime::TickProxyMaintenance()
	{
		PollHelmetProfilesFile();

		if (!_proxy) {
			// Pre-warm in stages instead of cloning, resolving a skeleton node,
			// and changing topology in one game-thread frame. The engine calls
			// remain synchronous, but their costs no longer compound into the
			// 132 ms reconciliation frame observed in the live profiler.
			if (!_settings.helmetProxyEnabled || !_sceneGraphProxySupported) {
				return;
			}
			const auto helmetForm = EquippedHelmetForm();
			if (helmetForm != _stowedRetryHelmetForm) {
				_stowedRetryHelmetForm = helmetForm;
				_stowedRetryFrames = 0;
			}
			if (helmetForm == 0 ||
			    !ResolveProfile(helmetForm).SupportsProxy()) {
				return;
			}
			if (_stowedRetryFrames > 0) {
				--_stowedRetryFrames;
				return;
			}
			if (!EnsureProxy()) {
				// Retry transient 3D/load failures without logging every frame.
				_stowedRetryFrames = 300;
			}
			return;
		}

		const auto root = ResolvePlayerRoot();
		const auto helmetForm = EquippedHelmetForm();
		if (!root || root.get() != _proxyActorRoot.get() ||
		    helmetForm != _proxyHelmetForm) {
			REX::INFO("[Proxy] invalidated by {}{}",
				(!root || root.get() != _proxyActorRoot.get()) ? "player 3D change" : "",
				(helmetForm != _proxyHelmetForm) ? "equipment change" : "");
			DestroyAllProxies();
			// Never compound detach with clone/attach in this frame. Maintenance
			// starts the replacement pipeline on a later tick.
			_stowedRetryHelmetForm = helmetForm;
			_stowedRetryFrames = 0;
			return;
		}

		const auto& profile = ResolveProfile(_proxyHelmetForm);
		if (_proxyLocation == ProxyLocation::kDestroyed) {
			if (_stowedRetryFrames > 0) {
				--_stowedRetryFrames;
				return;
			}
			if (!_proxyTarget || _proxyTargetName != profile.stow.node) {
				if (!ResolveProxyTarget(root, profile.stow.node)) {
					REX::WARN("[Proxy] stow target '{}' was not found or is not attachable",
						profile.stow.node);
					_stowedRetryFrames = 60;
				}
				return;
			}

			AttachStowedProxy();
			if (!_proxy) {
				_stowedRetryFrames = 60;
				return;
			}
			if (!_stowedHelmetDesired) {
				StashProxy();
			}
			return;
		}

		// Stable show/hide requests are idempotent. In particular, Finish()
		// reasserting the stow after the authored resume cue does no work.
		if (_stowedHelmetDesired) {
			if (_proxyLocation != ProxyLocation::kStow) {
				AttachStowedProxy();
			}
		} else if (_proxyLocation != ProxyLocation::kStashed) {
			StashProxy();
		}
	}

	// Live-apply of the OSF-UI-owned subset. Most fields are read per use and
	// need nothing but the assignment; one is edge-triggered and would leave
	// the stow visibly wrong without explicit handling.
	void StarfieldRuntime::ApplySettings(const LiveSettings& a_live)
	{
		const bool proxyWas = _settings.helmetProxyEnabled;

		// Assigns only the OSF-UI-owned subset; the four load-time strings
		// resolved at Initialize() are untouched by construction.
		static_cast<LiveSettings&>(_settings) = a_live;

		if (!proxyWas && _settings.helmetProxyEnabled) {
			// LoadHelmetProfiles() early-returns while the proxy is disabled,
			// so _resolvedProfiles is empty and every helmet would silently
			// fall back to the default placement instead of its authored
			// offsets. Populate it now.
			LoadHelmetProfiles();
		} else if (proxyWas && !_settings.helmetProxyEnabled) {
			DestroyAllProxies();
			_stowedRetryFrames = 0;
			// _stowedHelmetDesired is deliberately KEPT so re-enabling the
			// proxy restores the stow without a reconcile. EnsureProxy()
			// already refuses while the flag is off, so the maintenance retry
			// path stays inert meanwhile.
		}
	}

	void StarfieldRuntime::LogHelmetDiagnostics() const
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		std::size_t equippedArmorCount{};
		if (player) {
			player->ForEachEquippedItem([&](const RE::BGSInventoryItem& a_item) {
				auto* armor =
					a_item.object ? a_item.object->As<RE::TESObjectARMO>() : nullptr;
				if (!armor) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				++equippedArmorCount;
				std::uint32_t addonSlots{};
				for (const auto& entry : armor->modelArray) {
					if (entry.armorAddon) {
						addonSlots |= entry.armorAddon->bipedModelData.bipedObjectSlots;
					}
				}
				const bool spacesuitKeyword =
					_spacesuitHelmetKeyword &&
					armor->HasKeyword(_spacesuitHelmetKeyword);
				const bool genericHelmetKeyword =
					_helmetKeyword && armor->HasKeyword(_helmetKeyword);
				REX::INFO("[Proxy] diagnostic: equipped ARMO {:08X} '{}', base slots {:#010x}, addon slots {:#010x}, spacesuit keyword {}, generic helmet keyword {}",
					armor->formID, armor->GetFormEditorID(),
					armor->bipedModelData.bipedObjectSlots, addonSlots,
					spacesuitKeyword, genericHelmetKeyword);
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		if (equippedArmorCount == 0) {
			REX::INFO("[Proxy] diagnostic: no equipped ARMO records were found");
		}

		auto* helmet = ResolveEquippedHelmet();
		if (!helmet) {
			REX::INFO("[Proxy] diagnostic: no equipped helmet matched slots or keywords");
			return;
		}

		const auto& profile = ResolveProfile(helmet->formID);
		const bool customProfile = _resolvedProfiles.contains(helmet->formID);
		REX::INFO("[Proxy] diagnostic: helmet {:08X} '{}', slots {:#010x}, {} {} profile",
			helmet->formID, helmet->GetFormEditorID(),
			helmet->bipedModelData.bipedObjectSlots,
			customProfile ? "custom" : "fallback",
			HelmetProfileSet::KindName(profile.kind));
		REX::INFO("[Proxy] hand node '{}' pos ({:.3f}, {:.3f}, {:.3f}) rot ({:.1f}, {:.1f}, {:.1f}) scale {:.3f}",
			profile.hand.node,
			profile.hand.position[0], profile.hand.position[1], profile.hand.position[2],
			profile.hand.rotation[0], profile.hand.rotation[1], profile.hand.rotation[2],
			profile.hand.scale);
		REX::INFO("[Proxy] stow node '{}' pos ({:.3f}, {:.3f}, {:.3f}) rot ({:.1f}, {:.1f}, {:.1f}) scale {:.3f}",
			profile.stow.node,
			profile.stow.position[0], profile.stow.position[1], profile.stow.position[2],
			profile.stow.rotation[0], profile.stow.rotation[1], profile.stow.rotation[2],
			profile.stow.scale);

		for (const auto& entry : helmet->modelArray) {
			const auto* addon = entry.armorAddon;
			if (!addon) {
				continue;
			}
			REX::INFO("[Proxy] ARMA {:08X} '{}' slots {:#010x}; model[0]='{}', model[1]='{}'",
				addon->formID, addon->GetFormEditorID(),
				addon->bipedModelData.bipedObjectSlots,
				addon->bipedModel[0].model.c_str(), addon->bipedModel[1].model.c_str());
		}
		const char* location = "destroyed";
		switch (_proxyLocation) {
		case ProxyLocation::kHand:
			location = "hand";
			break;
		case ProxyLocation::kStow:
			location = "stow";
			break;
		case ProxyLocation::kStashed:
			location = "stashed";
			break;
		case ProxyLocation::kDestroyed:
			break;
		}
		REX::INFO("[Proxy] diagnostic: proxy={} location={} desiredVisible={} cachedTarget='{}'",
			_proxy ? "present" : "absent", location, _stowedHelmetDesired,
			_proxyTargetName);
		if (!_proxy) {
			return;
		}

		auto* parent = OSF::RE::GetParent(_proxy.get());
		if (!parent || !_proxyActorRoot) {
			REX::WARN("[Proxy] transform diagnostic could not resolve parent/root");
			return;
		}

		const auto parentFromRoot =
			_proxyActorRoot->world.Inverse() * parent->world;
		const auto proxyFromRoot =
			_proxyActorRoot->world.Inverse() * _proxy->world;
		const auto computedProxyFromRoot = parentFromRoot * _proxy->local;

		LogTransform("actor root world", _proxyActorRoot->world);
		LogTransform("attachment parent local", parent->local);
		LogTransform("attachment parent from root", parentFromRoot);
		LogTransform("proxy local", _proxy->local);
		LogTransform("proxy world", _proxy->world);
		LogTransform("proxy from root", proxyFromRoot);
		LogTransform("computed proxy from root", computedProxyFromRoot);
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
