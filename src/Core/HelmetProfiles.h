#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
	enum class HelmetProfileKind
	{
		kStandard,
		kCompact,
		kOversized,
		kIntegrated,
		kUnsupported
	};

	struct ProxyAttachment
	{
		std::string          node;
		std::array<float, 3> position{ 0.0F, 0.0F, 0.0F };
		std::array<float, 3> rotation{ 0.0F, 0.0F, 0.0F };
		float                scale{ 1.0F };
	};

	[[nodiscard]] bool ValidateProxyAttachment(
		const ProxyAttachment& a_attachment, std::string& a_error,
		std::string_view a_label = "attachment") noexcept;

	struct HelmetProfile
	{
		std::string       form;
		HelmetProfileKind kind{ HelmetProfileKind::kStandard };
		ProxyAttachment   stow{
			.node = "C_Hips",
			.position = { 0.168112F, 0.234543F, -0.108735F },
			.rotation = { 180.F,-90.F,0.F },
			.scale = 1.0F
		};
		ProxyAttachment   handoff{ stow };
		std::uint32_t     handoffHoldMs{ 0 };
		std::uint32_t     handoffSettleMs{ 0 };

		[[nodiscard]] bool SupportsProxy() const noexcept
		{
			return kind != HelmetProfileKind::kIntegrated &&
			       kind != HelmetProfileKind::kUnsupported;
		}
	};

	// The shipped `default` block was fitted to the vanilla Constellation Space
	// Helmet only. Any other helmet needs its own `profiles` entry before
	// automatic motion plays; until then it gets the vanilla instant swap.
	// Broad helmet fitting will widen this.
	inline constexpr std::uint32_t kDefaultProfileFittedHelmet{ 0x001E2B17 };

	[[nodiscard]] inline bool HasFittedProfile(
		std::uint32_t a_formID, const HelmetProfile* a_explicitProfile) noexcept
	{
		if (a_explicitProfile) {
			return a_explicitProfile->SupportsProxy();
		}
		return a_formID == kDefaultProfileFittedHelmet;
	}

	class HelmetProfileSet
	{
	public:
		[[nodiscard]] bool Load(
			const std::filesystem::path& a_path, std::string& a_error);
		[[nodiscard]] bool Load(std::istream& a_input, std::string& a_error);

		[[nodiscard]] const std::vector<HelmetProfile>& Profiles() const noexcept
		{
			return _profiles;
		}

		// Placement used by every helmet without its own `profiles` entry, i.e.
		// by all of them on a stock install. Starts as Default() and is replaced
		// by the file's optional root `default` block, which is what makes stow
		// tuning a text edit instead of a rebuild.
		[[nodiscard]] const HelmetProfile& Fallback() const noexcept
		{
			return _fallback;
		}

		[[nodiscard]] static const HelmetProfile& Default() noexcept;
		[[nodiscard]] static std::string_view KindName(HelmetProfileKind a_kind) noexcept;

	private:
		std::vector<HelmetProfile> _profiles;
		HelmetProfile              _fallback;
	};
}
