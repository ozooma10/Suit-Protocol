#pragma once

#include <array>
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

	struct HelmetProfile
	{
		std::string       form;
		HelmetProfileKind kind{ HelmetProfileKind::kStandard };
		ProxyAttachment   hand{
			.node = "R_Wrist",
			.rotation = { 0.0F, -90.0F, 0.0F }
		};
		ProxyAttachment   stow{
			.node = "C_Hips",
			.position = { 0.128F, 0.1025F, -0.0065F },
			.rotation = { -52.9F, 15.0F, 94.45F },
			.scale = 0.915F
		};

		[[nodiscard]] bool SupportsProxy() const noexcept
		{
			return kind != HelmetProfileKind::kIntegrated &&
			       kind != HelmetProfileKind::kUnsupported;
		}
	};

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

		[[nodiscard]] static const HelmetProfile& Default() noexcept;
		[[nodiscard]] static std::string_view KindName(HelmetProfileKind a_kind) noexcept;

	private:
		std::vector<HelmetProfile> _profiles;
	};
}
