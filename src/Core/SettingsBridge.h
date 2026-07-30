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
		kApplied,
		kIgnored,
		kUnknownKey,
		kBadValue
	};

	[[nodiscard]] std::optional<AnimationStyle> ParseAnimationStyle(
		std::string_view a_value) noexcept;
	[[nodiscard]] std::optional<BehaviorMode> ParseBehaviorMode(
		std::string_view a_value) noexcept;

	[[nodiscard]] UISettingApply ApplyUISetting(
		std::string_view a_key,
		std::string_view a_valueJson,
		LiveSettings& a_settings) noexcept;

	[[nodiscard]] const std::vector<std::string>& RetiredSettingKeys();
	[[nodiscard]] std::vector<std::string> FindRetiredSettingKeys(
		const nlohmann::json& a_root);
}
