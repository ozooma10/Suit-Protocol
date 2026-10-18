#include "Integration/StarfieldRuntime.h"
#include "Integration/PresentationPersistence.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"

#include <bit>

namespace SuitProtocol
{
	namespace
	{
		constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;
		constexpr RE::TESFormID kForceHideHelmetActorValueFormID = 0x000B120D;
		constexpr RE::TESFormID kHelmetHideConditionFormID = 0x000B1208;
		// 1.16.244 TESCondition evaluator, RVA E467CF, follows item+8.
		// CommonLib's incomplete TESConditionItem declares next at +0.
		RE::TESConditionItem* NextCondition(const RE::TESConditionItem* item)
		{
			std::uintptr_t next{};
			return item && OSF::RE::GraphRead::Pointer(
				reinterpret_cast<std::uintptr_t>(item) + 8, next) ?
				reinterpret_cast<RE::TESConditionItem*>(next) : nullptr;
		}
		// The native evaluator copies through params+68 (RVA E478E1).
		// CommonLib's 0x68 declaration omits the final eight bytes. All extra
		// forms/count/flags are zero here; keep its owning reference members.
		struct ConditionContext244
		{
			RE::ConditionCheckParams params{};
			std::uint64_t tail{};
		};
		static_assert(sizeof(ConditionContext244) == 0x70);

		bool MatchesCondition(const RE::TESConditionItem* item, std::uint16_t function,
			RE::TESFormID argument, float comparison = 0.0F)
		{
			const auto address = reinterpret_cast<std::uintptr_t>(item);
			std::uint32_t functionID{}, flags{}, comparisonBits{};
			std::uintptr_t parameter{};
			return item && OSF::RE::GraphRead::U32(address + 0x20, functionID) &&
				(functionID & 0xFFFF) == function &&
				OSF::RE::GraphRead::U32(address + 0x10, comparisonBits) &&
				comparisonBits == std::bit_cast<std::uint32_t>(comparison) &&
				OSF::RE::GraphRead::U32(address + 0x38, flags) && (flags & 0xFFFF) == 0 &&
				OSF::RE::GraphRead::Pointer(address + 0x28, parameter) &&
				parameter == reinterpret_cast<std::uintptr_t>(RE::TESForm::LookupByID(argument));
		}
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
		// ActorValueOwner::GetActorValue (vslot 1) on 1.16.244, RVA 0x19776F0.
		// For a cached actor value, which includes the render-only hide value,
		// its fast path reads this chain without a lock:
		//   info+0x15C bit 4 = cached; info+0x168 = int32 slot (negative: none);
		//   owner+0x1B8 -> +0x58 -> +0x40 -> { float value; u8 dirty; }[slot].
		// An equipment change on a worker thread can rebuild that cache while
		// the frame drain reads it. The 2026-10-16 crash faulted at
		// Starfield.exe+197775F on the entry array during a helmet+weapon equip.
		// The same reads go through SEH here; a fault keeps the last state.
		constexpr std::uintptr_t kGetActorValueRVA = 0x19776F0;
		constexpr std::uintptr_t kActorValueInfoFlags = 0x15C;
		constexpr std::uint32_t  kActorValueCachedFlag = 1U << 4;
		constexpr std::uintptr_t kActorValueInfoCacheSlot = 0x168;
		constexpr std::uintptr_t kOwnerCacheHolder = 0x1B8;
		constexpr std::uintptr_t kHolderCache = 0x58;
		constexpr std::uintptr_t kCacheEntries = 0x40;
		constexpr std::uintptr_t kCacheEntrySize = 8;
		constexpr std::uintptr_t kCacheEntryDirty = 4;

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

		[[nodiscard]] float LerpDegrees(float a_from, float a_to, float a_t)
		{
			return a_from + std::remainder(a_to - a_from, 360.0F) * a_t;
		}

		[[nodiscard]] ProxyAttachment InterpolateAttachment(
			const ProxyAttachment& a_from, const ProxyAttachment& a_to, float a_t)
		{
			ProxyAttachment result = a_from;
			for (std::size_t i = 0; i < result.position.size(); ++i) {
				result.position[i] = std::lerp(a_from.position[i], a_to.position[i], a_t);
				result.rotation[i] = LerpDegrees(
					a_from.rotation[i], a_to.rotation[i], a_t);
			}
			result.scale = std::lerp(a_from.scale, a_to.scale, a_t);
			return result;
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
		_forceHideHelmetAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID);
		_helmetHideCondition = RE::TESForm::LookupByID<RE::BGSConditionForm>(kHelmetHideConditionFormID);
		if (!_forceHideHelmetAV || !_helmetHideCondition) {
			REX::ERROR("[Runtime] vanilla helmet presentation forms missing");
			return false;
		}
		const auto* preferenceItem = _helmetHideCondition->conditions.head;
		_helmetBreathableItem = NextCondition(preferenceItem);
		_helmetHazardItem = NextCondition(_helmetBreathableItem);
		if (!MatchesCondition(preferenceItem, 14, kVanillaHideHelmetActorValueFormID, 1.0F) ||
			!MatchesCondition(_helmetBreathableItem, 837, 0xB1205) ||
			!MatchesCondition(_helmetHazardItem, 837, 0x11F365) || NextCondition(_helmetHazardItem)) {
			REX::ERROR("[Runtime] unsupported native helmet condition layout; presentation disabled");
			return false;
		}
		REX::INFO("[Runtime] vanilla helmet preference/environment conditions verified");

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
			std::string sceneGraphStatus;
			_sceneGraphProxySupported = OSF::RE::EnsureResolved(&sceneGraphStatus);
			if (_sceneGraphProxySupported) {
				REX::INFO("[Proxy] verified scene-graph API: {}", sceneGraphStatus);
			} else if (_settings.helmetProxyEnabled) {
				REX::ERROR("[Proxy] disabled: {}", sceneGraphStatus);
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
		CancelStowHandoff();
		if (!_proxy || _proxyLocation == ProxyLocation::kDetached) {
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
			DestroyProxy();
			return;
		}

		if (_proxyLocation == ProxyLocation::kStashed) {
			// Hidden in place; the next show applies the reloaded transform
			// (or reparents if the stow node changed).
			return;
		}

		(void) AttachProxy(profile.stow);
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

	bool StarfieldRuntime::EngineMutationBlocked() const noexcept
	{
		auto* main = RE::Main::GetSingleton();
		return !main || main->quitGame || main->resetGame;
	}

	bool StarfieldRuntime::IsLoading() const
	{
		return EngineMutationBlocked() ||
			!RE::PlayerCharacter::GetSingleton() || IsMenuOpen("LoadingMenu");
	}

	bool StarfieldRuntime::PlayerAvailableForTransition(
		std::int32_t a_ownSceneHandle, InterruptReason& a_reason)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		// Door travel uses FaderMenu while the old cell can still be current.
		// Treat that interval as unavailable for presentation, without treating
		// a screen fade as a world reset or dropping the committed helmet state.
		if (!player || IsLoading() || IsMenuOpen("FaderMenu") || !ResolvePlayerRoot()) {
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
		// 1.16.244 Papyrus IsWeaponDrawn (RVA 1FD1490) reads actor+FC:
		// (actorState2 & 7) >= 3. The AI alert flag misses a drawn weapon
		// held at rest, allowing helmet motion while the player holds a gun.
		if ((player->actorState2 & 7U) >= 3U || process->middleHigh->aimingTarget) {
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
			result.vanillaHideValue =
				ReadHideActorValue(*player).value_or(_lastVisualSealed ? 0.0F : 1.0F);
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
			ConditionContext244 context;
			context.params.actionRef.reset(player);
			result.breathablePlanetAtmosphere =
				_breathableAtmosphereCondition->conditions.head->IsTrue(context.params);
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
			"vanillaHidePreferenceAV={:.3f} visual={} policy={} canHide={} forceHide={}",
			a_probe.shipInSpace,
			a_probe.vanillaHideValue,
			VisualSealed() ? "SEALED" : "UNSEALED",
			_vanillaSealed ? (*_vanillaSealed ? "SEALED" : "UNSEALED") : "UNAVAILABLE",
			_canHideHelmet, _presentationValues.forceHide);
	}

	bool StarfieldRuntime::VisualSealed() const
	{
		return _vanillaSealed ? _observedVisualSealed : _lastVisualSealed;
	}

	void StarfieldRuntime::RefreshHelmetPresentation()
	{
		_vanillaSealed.reset();
		if (EngineMutationBlocked()) return;
		std::uint32_t snapshot{};
		if (PresentationPersistence::TakeLoaded(snapshot, _presentationEpoch)) {
			_presentation.Restore(snapshot);
			REX::INFO("[Presentation] restored cosmetic ownership {:#x}", snapshot);
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !_hideHelmetAV || !_forceHideHelmetAV) return;
		const auto preference = ReadHideActorValue(*player);
		const auto force = ReadHideActorValue(*player, _forceHideHelmetAV);
		if (!preference || !force) return;

		// Verified Starfield.esm B1208: GetValue(B120B)==1 AND
		// EvaluateConditionForm(B1205)==0 AND EvaluateConditionForm(11F365)==0.
		// The last two items delegate the FULL sealed/atmosphere/hazard rules.
		// Evaluate those independently of the preference we temporarily hold.
		ConditionContext244 context;
		context.params.actionRef.reset(player);
		_canHideHelmet = _helmetBreathableItem->IsTrue(context.params) && _helmetHazardItem->IsTrue(context.params);
		_presentationValues = { *preference >= 0.5F, *force >= 0.5F };
		_presentation.Observe(_presentationValues);
		_vanillaSealed = _presentation.VanillaSealed(_canHideHelmet);
		_observedVisualSealed = !_presentationValues.forceHide &&
			!(_presentationValues.hideInBreathable && _canHideHelmet);
		(void) PresentationPersistence::Publish(_presentation.Snapshot(), _presentationEpoch);
	}

	void StarfieldRuntime::MaintainHelmetPresentation()
	{
		if (_vanillaSealed) SetVisualSealed(_lastVisualSealed);
	}

	std::optional<float> StarfieldRuntime::ReadHideActorValue(
		RE::PlayerCharacter& a_player, RE::ActorValueInfo* a_value) const
	{
		if (!a_value) a_value = _hideHelmetAV;
		namespace Read = OSF::RE::GraphRead;
		auto* owner = static_cast<RE::ActorValueOwner*>(&a_player);
		const auto ownerAddress = reinterpret_cast<std::uintptr_t>(owner);
		const auto info = reinterpret_cast<std::uintptr_t>(a_value);

		if (_hideValueFastPath == 0) {
			// Trust the offsets only where vslot 1 is the verified function.
			std::uintptr_t vtable{};
			std::uintptr_t function{};
			const bool verified = _gameVersionVerified &&
				Read::Pointer(ownerAddress, vtable) &&
				Read::Pointer(vtable + sizeof(void*), function) &&
				function == REL::Offset(kGetActorValueRVA).address();
			_hideValueFastPath = verified ? 1 : -1;
			REX::INFO("[Runtime] guarded hide-value read {}",
				verified ? "verified" : "unavailable; using the engine accessor");
		}

		if (_hideValueFastPath > 0) {
			std::uint32_t flags{};
			std::uint32_t slot{};
			std::uintptr_t holder{};
			std::uintptr_t cache{};
			std::uintptr_t entries{};
			std::uint32_t valueBits{};
			std::uint32_t dirtyWord{};
			const auto fault = [&]() -> std::optional<float> {
				if (_hideValueFaults++ == 0) {
					REX::WARN(
						"[Runtime] hide-helmet value cache was being rebuilt; "
						"kept the last presentation state");
				}
				return std::nullopt;
			};

			if (!Read::U32(info + kActorValueInfoFlags, flags) ||
				!Read::U32(info + kActorValueInfoCacheSlot, slot) ||
				!Read::Pointer(ownerAddress + kOwnerCacheHolder, holder)) {
				return fault();
			}
			const auto index = static_cast<std::int32_t>(slot);
			if ((flags & kActorValueCachedFlag) != 0 && holder != 0 && index >= 0) {
				if (!Read::Pointer(holder + kHolderCache, cache)) {
					return fault();
				}
				if (cache != 0) {
					const auto entry = static_cast<std::uintptr_t>(index) * kCacheEntrySize;
					if (!Read::Pointer(cache + kCacheEntries, entries) || entries == 0 ||
						!Read::U32(entries + entry, valueBits) ||
						!Read::U32(entries + entry + kCacheEntryDirty, dirtyWord)) {
						return fault();
					}
					const auto value = std::bit_cast<float>(valueBits);
					if ((dirtyWord & 0xFF) == 0) {
						// A rebuilt array can briefly hold anything; the hide
						// value is only ever 0 or 1.
						if (!std::isfinite(value) || value < -0.01F || value > 1.01F) {
							return fault();
						}
						return value;
					}
				}
			}
			// Not cached, or marked dirty: the engine recomputes it, exactly
			// as vanilla's own callers do.
		}
		return owner->GetActorValue(*a_value);
	}

	bool StarfieldRuntime::HasEquippedHelmet() const
	{
		return ResolveEquippedHelmet() != nullptr;
	}

	void StarfieldRuntime::SetVisualSealed(bool a_sealed)
	{
		if (EngineMutationBlocked() || !_vanillaSealed) {
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !_hideHelmetAV) {
			_lastVisualSealed = a_sealed;
			return;
		}
		// Quit/reset can begin while this task is already in flight. Recheck at
		// the final engine-call boundary.
		if (EngineMutationBlocked()) {
			return;
		}
		const auto previousOwnership = _presentation.Snapshot();
		const auto values = _presentation.Present(a_sealed, _canHideHelmet);
		// Publish before writes, so a save during the cue retains their ownership.
		if (!PresentationPersistence::Publish(HelmetPresentation::WriteSnapshot(
			previousOwnership, _presentation.Snapshot()), _presentationEpoch)) return;
		const bool wroteValues = values.hideInBreathable != _presentationValues.hideInBreathable ||
			values.forceHide != _presentationValues.forceHide;
		if (values.hideInBreathable != _presentationValues.hideInBreathable) {
			player->SetActorValue(*_hideHelmetAV, values.hideInBreathable ? 1.0F : 0.0F);
		}
		if (EngineMutationBlocked()) return;
		if (values.forceHide != _presentationValues.forceHide) {
			player->SetActorValue(*_forceHideHelmetAV, values.forceHide ? 1.0F : 0.0F);
		}
		_presentationValues = values;
		(void) PresentationPersistence::Publish(_presentation.Snapshot(), _presentationEpoch);
		_observedVisualSealed = !values.forceHide && !(values.hideInBreathable && _canHideHelmet);
		const bool changed = _lastVisualSealed != a_sealed;
		_lastVisualSealed = a_sealed;
		if (changed) REX::DEBUG("[Runtime] helmet presentation -> {}", a_sealed ? "SEALED" : "UNSEALED");
		// Catch synchronous hair exposure during the actor-value handoff.
		if ((changed || wroteValues) && (_hairVisibility.Suppressed() || _hairVisibility.FadeAlpha() < 1.0F)) {
			TickHairVisibility(false);
			// The new native helmet state owns scalp/hood visibility. Do not
			// restore the saved helmet-off appearance while that update settles.
			// Idle maintenance must not consume the pre-commit hair cue window.
			if (changed && a_sealed && !EngineMutationBlocked()) _hairVisibility.HandOffToHelmet();
		}
	}

	void StarfieldRuntime::SetHairSuppressed(bool a_suppressed)
	{
		_hairVisibility.SetSuppressed(a_suppressed);
		TickHairVisibility(false);
	}

	void StarfieldRuntime::SetHairFade(float a_target, float a_seconds)
	{
		// A restore requested while the helmet is presented sealed waits for
		// the native helmet to cover the hair instead of fading it in visibly.
		_hairVisibility.SetFade(a_target, a_seconds, _lastVisualSealed);
		TickHairVisibility(false);
	}

	void StarfieldRuntime::SetHairCompression(float a_target, float a_seconds)
	{
		_hairCompression.SetTarget(a_target, a_seconds);
	}

	void StarfieldRuntime::ResetHairVisibilityForLoad()
	{
		_hairVisibility.ResetForLoad();
		_hairCompression.ResetForLoad();
#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE
		_hairCompressProbe.ResetForLoad();
		_hairHatProbe.ResetForLoad();
#endif
	}

	void StarfieldRuntime::TickHairVisibility(bool a_loading)
	{
#ifdef SUIT_PROTOCOL_HAIR_FADE_PROBE
		if (!EngineMutationBlocked() && !a_loading && !IsLoading()) _hairVisibility.PollProbe();
#endif
#ifdef SUIT_PROTOCOL_HAIR_COMPRESS_PROBE
		if (a_loading || IsLoading()) {
			_hairCompressProbe.ResetForLoad();
			_hairHatProbe.ResetForLoad();
		} else if (!EngineMutationBlocked() && _sceneGraphProxySupported) {
			_hairCompressProbe.Poll();
			_hairHatProbe.Poll();
			if (auto root = ResolvePlayerRoot()) {
				_hairCompressProbe.Tick(root);
				_hairHatProbe.Tick(root);
			}
		}
#endif
		if (!_hairVisibility.HasWork() && !_hairCompression.HasWork()) return;
		FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHairUpdate };
		if (EngineMutationBlocked()) return;
		if (a_loading || IsLoading()) {
			_hairVisibility.ResetForLoad();
			_hairCompression.ResetForLoad();
			return;
		}
		if (!_sceneGraphProxySupported) return;
		auto root = ResolvePlayerRoot();
		_hairCompression.Tick(root);
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!root || !player || EngineMutationBlocked()) return;
		_hairVisibility.Tick(root, player->GetNPC(), ResolveEquippedHelmet());
	}

	RE::TESObjectARMO* StarfieldRuntime::ResolveEquippedHelmet() const
	{
		if (_equippedHelmet) return *_equippedHelmet;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return nullptr;
		}

		FrameProfiler::Scope scope{ GetFrameProfiler(), PerfZone::kHelmetInventoryScan };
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
		_equippedHelmet = result;
		return result;
	}

	std::uint32_t StarfieldRuntime::EquippedHelmetForm() const
	{
		const auto* helmet = ResolveEquippedHelmet();
		return helmet ? helmet->formID : 0;
	}

	bool StarfieldRuntime::EquippedHelmetFitted() const
	{
		const auto* helmet = ResolveEquippedHelmet();
		if (!helmet) {
			return false;
		}
		const auto it = _resolvedProfiles.find(helmet->formID);
		return HasFittedProfile(helmet->formID,
			it != _resolvedProfiles.end() ? it->second : nullptr);
	}

	DeferralReason StarfieldRuntime::ReadBodyDeferral() const
	{
		const auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return DeferralReason::kLoading;
		}
		// Same verified boolBits word that IsDead() reads; plain bit tests,
		// no relocation. Both bits still need in-game confirmation.
		if (player->boolBits.all(RE::Actor::BOOL_BITS::kSwimming)) {
			return DeferralReason::kSwimming;
		}
		if (player->boolBits.all(RE::Actor::BOOL_BITS::kHasSceneExtra)) {
			return DeferralReason::kScriptedScene;
		}
		return DeferralReason::kNone;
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

	bool StarfieldRuntime::EnsureProxy(bool a_loading)
	{
		if (!_settings.helmetProxyEnabled || !_sceneGraphProxySupported) {
			return false;
		}
		auto* helmet = ResolveEquippedHelmet();
		if (!helmet) {
			REX::WARN("[Proxy] cannot create proxy: equipped helmet is unavailable");
			return false;
		}

		if (_proxy && _proxyHelmetForm == helmet->formID) {
			return true;
		}
		DestroyProxy();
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
		auto& profiler = GetFrameProfiler();
		const double cloneBefore = profiler.Zone(PerfZone::kProxyClone).totalMs;
		const double nativeBefore = profiler.Zone(PerfZone::kProxyCloneNative).totalMs;
		{
			// The Clone3D path can synchronously touch model data, making it
			// the prime hitch suspect on the seal/unseal edge.
			FrameProfiler::Scope scope{
				GetFrameProfiler(), PerfZone::kProxyClone };
			cloned = OSF::RE::CreateEquippedHelmetVisual(
				helmet, clone, &cloneError);
		}
		if (!cloned) {
			REX::WARN("[Proxy] helmet {:08X} visual creation failed: {}",
				helmet->formID, cloneError);
			return false;
		}

		clone->name = "SuitProtocol_HelmetProxy";
		_proxy = std::move(clone);
		_proxyHelmetForm = helmet->formID;
		// Clone3D(nullptr, ...) is independent of the player's current 3D. Keep
		// the owned clone unbound until a live root is available for attachment.
		ClearProxyBinding();
		REX::INFO("[Proxy] cloned helmet {:08X} '{}' using {} profile during {} (total {:.3f} ms, native {:.3f} ms)",
			helmet->formID, helmet->GetFormEditorID(),
			HelmetProfileSet::KindName(profile.kind),
			a_loading ? "loading" : "gameplay",
			profiler.Zone(PerfZone::kProxyClone).totalMs - cloneBefore,
			profiler.Zone(PerfZone::kProxyCloneNative).totalMs - nativeBefore);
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

	void StarfieldRuntime::ClearProxyBinding()
	{
		_proxyActorRoot.reset();
		_proxyTarget.reset();
		_proxyTargetName.clear();
		_proxyLocation = ProxyLocation::kDetached;
	}

	bool StarfieldRuntime::DetachProxyForRebind()
	{
		if (!_proxy) {
			return true;
		}
		if (!DetachProxy()) {
			return false;
		}
		// Suit Protocol still owns the unparented clone. Only the attachment
		// belongs to the retired player 3D, so a same-helmet regeneration does
		// not need another synchronous Clone3D call.
		ClearProxyBinding();
		if (_stowHandoffPhase == StowHandoffPhase::kActive) {
			_stowHandoffPhase = StowHandoffPhase::kPending;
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
		const ProxyAttachment& a_attachment, bool a_loading)
	{
		if (!_proxy && !EnsureProxy(a_loading)) {
			return false;
		}
		const auto root = ResolvePlayerRoot();
		if (!root) {
			REX::WARN("[Proxy] player 3D unavailable before attachment");
			(void) DetachProxyForRebind();
			return false;
		}
		if (_proxyActorRoot && root.get() != _proxyActorRoot.get()) {
			REX::INFO("[Proxy] rebinding owned helmet clone to regenerated player 3D");
			if (!DetachProxyForRebind()) {
				return false;
			}
		}
		_proxyActorRoot = root;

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
			auto& profiler = GetFrameProfiler();
			const double attachBefore = profiler.Zone(PerfZone::kProxyAttach).totalMs;
			const double nativeBefore = profiler.Zone(PerfZone::kProxyAttachNative).totalMs +
				profiler.Zone(PerfZone::kProxyDetachNative).totalMs;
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
				DestroyProxy();
				return false;
			}
			if (OSF::RE::GetParent(_proxy.get()) != targetNode) {
				REX::ERROR("[Proxy] verified attachment to '{}' did not retain the expected parent",
					a_attachment.node);
				DestroyProxy();
				return false;
			}
			REX::INFO("[Proxy] topology attached helmet {:08X} to '{}' during {} (total {:.3f} ms, native {:.3f} ms)",
				_proxyHelmetForm, a_attachment.node,
				a_loading ? "loading" : "gameplay",
				profiler.Zone(PerfZone::kProxyAttach).totalMs - attachBefore,
				profiler.Zone(PerfZone::kProxyAttachNative).totalMs +
					profiler.Zone(PerfZone::kProxyDetachNative).totalMs - nativeBefore);
		} else {
			ApplyTransform(*_proxy, a_attachment);
		}

		_proxyLocation = ProxyLocation::kStow;
		REX::DEBUG("[Proxy] helmet {:08X} placed on '{}' at ({:.3f}, {:.3f}, {:.3f}), scale {:.3f}",
			_proxyHelmetForm, a_attachment.node,
			a_attachment.position[0], a_attachment.position[1], a_attachment.position[2],
			a_attachment.scale);
		return true;
	}

	std::int32_t StarfieldRuntime::StartPlayerScene(const std::string& a_scene)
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
		options.speed = 1.0f;
		options.blendIn = 0.25f;

		RE::Actor* actors[]{ player };
		std::int32_t handle{};
		{
			FrameProfiler::Scope scope{
				GetFrameProfiler(), PerfZone::kSceneStart };
			handle = _osf->StartScene(actors, 1, a_scene.c_str(), options);
		}
		REX::INFO("[Runtime] OSF scene '{}' -> handle {:#010x}", a_scene, handle);
		return handle;
	}

	std::int32_t StarfieldRuntime::StartTransition(
		const Request& a_request)
	{
		if (a_request.target == TargetState::kSealed) {
			return StartPlayerScene(a_request.fromHelmetHold ?
				_settings.sealFromHoldScene : _settings.sealScene);
		}

		if (!a_request.sceneOverride.empty()) {
			return StartPlayerScene(a_request.sceneOverride);
		}

		if (a_request.reason != RequestReason::kManual) {
			return StartPlayerScene(_settings.unsealScene);
		}

		return StartPlayerScene(_settings.unsealHoldScene);
	}

	std::int32_t StarfieldRuntime::StartHelmetHold()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !ResolveEquippedHelmet()) {
			REX::INFO("[Runtime] helmet hold unavailable: no equipped helmet");
			return 0;
		}

		return StartPlayerScene(_settings.helmetHoldScene);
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
			(!_proxy || _proxyLocation == ProxyLocation::kDetached ||
			 _proxyLocation == ProxyLocation::kStashed);
		if (_stowedHelmetDesired == a_visible && alreadyResolved) {
			return;
		}

		_stowedHelmetDesired = a_visible;
		_stowedRetryFrames = 0;
		if (!a_visible) {
			StashProxy();
			CancelStowHandoff();
			return;
		}

		// A parentless clone is completed by staged maintenance. A normal
		// stashed show stays synchronous so the authored cue remains exact,
		// but it is only a transform write on the already-cached parent.
		if (_proxy && _proxyLocation == ProxyLocation::kStashed) {
			AttachStowedProxy();
		}
	}

	void StarfieldRuntime::BeginStowedHelmetHandoff()
	{
		_stowedHelmetDesired = true;
		_stowedRetryFrames = 0;
		_stowHandoffPhase = StowHandoffPhase::kPending;
		TickStowHandoff();
	}

	void StarfieldRuntime::AttachStowedProxy(bool a_loading)
	{
		if (!EnsureProxy(a_loading)) {
			return;
		}
		const auto& profile = ResolveProfile(_proxyHelmetForm);
		(void) AttachProxy(profile.stow, a_loading);
	}

	void StarfieldRuntime::TickStowHandoff(bool a_loading)
	{
		if (_stowHandoffPhase == StowHandoffPhase::kInactive ||
		    !_stowedHelmetDesired) {
			return;
		}

		if (!_proxy && !EnsureProxy(a_loading)) {
			return;
		}
		const auto& profile = ResolveProfile(_proxyHelmetForm);
		const auto& handoff = profile.handoff;
		const auto& stow = profile.stow;
		const auto holdMilliseconds = profile.handoffHoldMs;
		const auto settleMilliseconds = profile.handoffSettleMs;
		if (handoff.node != stow.node || (holdMilliseconds == 0 && settleMilliseconds == 0)) {
			if (handoff.node != stow.node) {
				REX::WARN("[Proxy] handoff node '{}' differs from stow node '{}'; using immediate stow",
					handoff.node, stow.node);
			}
			CancelStowHandoff();
			(void) AttachProxy(stow, a_loading);
			return;
		}

		if (_stowHandoffPhase == StowHandoffPhase::kPending) {
			if (!AttachProxy(handoff, a_loading)) {
				return;
			}
			_stowHandoffStarted = std::chrono::steady_clock::now();
			_stowHandoffPhase = StowHandoffPhase::kActive;
			return;
		}
		if (_proxyLocation != ProxyLocation::kStow) {
			_stowHandoffPhase = StowHandoffPhase::kPending;
			return;
		}

		const float elapsedMs = std::chrono::duration<float, std::milli>(
			std::chrono::steady_clock::now() - _stowHandoffStarted).count();
		if (elapsedMs < static_cast<float>(holdMilliseconds)) {
			return;
		}
		const float settleMs = static_cast<float>(settleMilliseconds);
		if (settleMs <= 0.0F || elapsedMs >= holdMilliseconds + settleMs) {
			CancelStowHandoff();
			(void) AttachProxy(stow, a_loading);
			return;
		}

		const float linear = (elapsedMs - holdMilliseconds) / settleMs;
		const float eased = linear * linear * (3.0F - 2.0F * linear);
		ApplyTransform(*_proxy, InterpolateAttachment(
			handoff, stow, eased));
	}

	void StarfieldRuntime::CancelStowHandoff()
	{
		_stowHandoffPhase = StowHandoffPhase::kInactive;
	}

	// Hides the stow without touching scene-graph topology. Detach looked
	// like the natural hide lever but its guarded wrapper measured as a hitch
	// (2026-07-30: DetachChild 35–45 ms, reattach 145 ms — every topology
	// operation on this subtree was expensive, not just the first). Those
	// timings included per-field VirtualQuery validation; native-only profiling
	// now separates the two. Keep the accepted hide/show behavior unchanged:
	// "attached with sub-pixel scale", smaller than a pixel at any distance, nonzero to
	// stay clear of degenerate-scale math. Showing again is AttachProxy's
	// same-parent branch, which rewrites the full profile transform.
	// Equipment changes destroy it; player-3D regeneration detaches and rebinds
	// the same owned clone.
	void StarfieldRuntime::StashProxy()
	{
		if (!_proxy || _proxyLocation == ProxyLocation::kStashed) {
			return;
		}
		if (_proxyLocation == ProxyLocation::kDetached) {
			// A clone that never attached is not in the scene graph; there
			// is nothing to hide.
			return;
		}
		_proxy->local.scale = kStashedProxyScale;
		_proxyLocation = ProxyLocation::kStashed;
		REX::DEBUG("[Proxy] stashed helmet {:08X} in place (scale {})",
			_proxyHelmetForm, kStashedProxyScale);
	}

	void StarfieldRuntime::DestroyProxy()
	{
		CancelStowHandoff();
		if (_proxy) {
			if (!DetachProxy()) {
				REX::ERROR("[Proxy] retaining ownership because detach failed");
				return;
			}
			REX::DEBUG("[Proxy] destroying owned helmet proxy {:08X}",
				_proxyHelmetForm);
		}
		_proxy.reset();
		ClearProxyBinding();
		_proxyHelmetForm = 0;
	}

	void StarfieldRuntime::TickProxyMaintenance(bool a_loading)
	{
		PollHelmetProfilesFile();

		if (!_proxy) {
			// Clone independently of player 3D so loading can pay this cost as soon
			// as inventory is ready. Target lookup and topology attachment remain
			// staged on later game-thread ticks when a live root exists.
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
			if (!EnsureProxy(a_loading)) {
				// Loading can expose the form before its model is ready. Retry there
				// soon enough to keep the work behind the loading screen; throttle
				// ordinary gameplay failures more heavily to avoid log spam.
				_stowedRetryFrames = a_loading ? 30 : 300;
			}
			return;
		}

		const auto root = ResolvePlayerRoot();
		const auto helmetForm = EquippedHelmetForm();
		if (helmetForm != _proxyHelmetForm) {
			REX::INFO("[Proxy] invalidated by equipment change");
			DestroyProxy();
			_stowedRetryHelmetForm = helmetForm;
			_stowedRetryFrames = 0;
			return;
		}
		if (_proxyActorRoot &&
		    (!root || root.get() != _proxyActorRoot.get())) {
			REX::INFO("[Proxy] invalidated by player 3D change; retaining owned clone");
			if (!DetachProxyForRebind()) {
				return;
			}
			// Never compound detach with lookup/attach in this frame. The same
			// clone resumes its preparation pipeline on a later game-thread tick.
			_stowedRetryHelmetForm = helmetForm;
			_stowedRetryFrames = 0;
			return;
		}
		if (!root) {
			// A loading tick may already have cloned the inventory model while the
			// replacement actor root is not ready. Retain it until that root exists.
			return;
		}
		if (!_proxyActorRoot) {
			// Bind the target cache to this exact root before skeleton lookup.
			_proxyActorRoot = root;
		}

		const auto& profile = ResolveProfile(_proxyHelmetForm);
		const bool useHandoff = _stowHandoffPhase != StowHandoffPhase::kInactive &&
			profile.handoff.node == profile.stow.node &&
			(profile.handoffHoldMs > 0 || profile.handoffSettleMs > 0);
		const auto& requestedAttachment = useHandoff ?
			profile.handoff : profile.stow;
		if (_proxyLocation == ProxyLocation::kDetached) {
			if (_stowedRetryFrames > 0) {
				--_stowedRetryFrames;
				return;
			}
			if (!_proxyTarget || _proxyTargetName != requestedAttachment.node) {
				if (!ResolveProxyTarget(root, requestedAttachment.node)) {
					REX::WARN("[Proxy] stow target '{}' was not found or is not attachable",
						requestedAttachment.node);
					_stowedRetryFrames = 60;
				}
				return;
			}

			if (_stowHandoffPhase != StowHandoffPhase::kInactive) {
				TickStowHandoff(a_loading);
			} else {
				AttachStowedProxy(a_loading);
			}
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
		if (_stowedHelmetDesired &&
		    _stowHandoffPhase != StowHandoffPhase::kInactive) {
			TickStowHandoff(a_loading);
		} else if (_stowedHelmetDesired && _proxyLocation != ProxyLocation::kStow) {
			AttachStowedProxy(a_loading);
		} else if (!_stowedHelmetDesired &&
		           _proxyLocation != ProxyLocation::kStashed) {
			StashProxy();
		}
	}

	// Live-apply of the OSF-Settings-owned subset. Most fields are read per use and
	// need nothing but the assignment; one is edge-triggered and would leave
	// the stow visibly wrong without explicit handling.
	void StarfieldRuntime::ApplySettings(const LiveSettings& a_live)
	{
		const bool proxyWas = _settings.helmetProxyEnabled;

		// Assigns only the OSF-Settings-owned subset; the four load-time strings
		// resolved at Initialize() are untouched by construction.
		static_cast<LiveSettings&>(_settings) = a_live;

		if (!proxyWas && _settings.helmetProxyEnabled) {
			// LoadHelmetProfiles() early-returns while the proxy is disabled,
			// so _resolvedProfiles is empty and every helmet would silently
			// fall back to the default placement instead of its authored
			// offsets. Populate it now.
			LoadHelmetProfiles();
		} else if (proxyWas && !_settings.helmetProxyEnabled) {
			DestroyProxy();
			_stowedRetryFrames = 0;
			// _stowedHelmetDesired is deliberately KEPT so re-enabling the
			// proxy restores the stow without a reconcile. EnsureProxy()
			// already refuses while the flag is off, so the maintenance retry
			// path stays inert meanwhile.
		}
	}

	void StarfieldRuntime::LogHelmetDiagnostics() const
	{
		REX::INFO("[Hair] diagnostic: suppression={} retainedVisibilityBits={} hoodVisibilityOverrides={}",
			_hairVisibility.Suppressed(), _hairVisibility.OwnedCount(), _hairVisibility.HoodOwnedCount());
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
		const char* location = "detached";
		switch (_proxyLocation) {
		case ProxyLocation::kStow:
			location = "stow";
			break;
		case ProxyLocation::kStashed:
			location = "stashed";
			break;
		case ProxyLocation::kDetached:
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
