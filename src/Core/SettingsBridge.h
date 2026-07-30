#pragma once

#include "Core/LiveSettings.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
	enum class UISettingApply : std::uint8_t
	{
		kApplied,     // value parsed and written into LiveSettings
		kIgnored,     // known key with nothing to apply (hotkeys.toggle)
		kUnknownKey,  // not a Suit Protocol setting key
		kBadValue     // key is ours, valueJson unusable
	};

	// Canonical string parsers. There is exactly one of each in the codebase,
	// and the option strings live only inside them. Empty on an unrecognized
	// value so every caller reports it instead of silently keeping the current
	// setting: a renamed schema option or a stale stored value is worth a log
	// line, not a silent no-op.
	[[nodiscard]] std::optional<AnimationStyle> ParseAnimationStyle(
		std::string_view a_value) noexcept;
	[[nodiscard]] std::optional<BehaviorMode> ParseBehaviorMode(
		std::string_view a_value) noexcept;

	// Applies ONE OSF UI SettingChangedFn delivery. a_valueJson is serialized
	// JSON ("true", "1", "1.0", "\"full\"", "\"\""). On any result other than
	// kApplied, a_settings is left untouched.
	[[nodiscard]] UISettingApply ApplyUISetting(
		std::string_view a_key,
		std::string_view a_valueJson,
		LiveSettings& a_settings) noexcept;

	// Every settings.json key that OSF UI now owns, in document order.
	// Shared by the schema-parity test and by the retired-key warning.
	[[nodiscard]] const std::vector<std::string>& RetiredSettingKeys();

	// Which retired keys are still present in an already-parsed settings.json
	// document. Empty for a clean file.
	[[nodiscard]] std::vector<std::string> FindRetiredSettingKeys(
		const nlohmann::json& a_root);
}
