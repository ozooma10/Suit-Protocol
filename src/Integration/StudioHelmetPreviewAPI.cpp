#include "Integration/StudioHelmetPreviewAPI.h"

#include "RuntimeService.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace
{
	void CopyError(const std::string& a_error, char* a_buffer, std::size_t a_size)
	{
		if (!a_buffer || a_size == 0) return;
		const auto count = (std::min)(a_error.size(), a_size - 1);
		std::memcpy(a_buffer, a_error.data(), count);
		a_buffer[count] = '\0';
	}

	bool Begin(const SuitProtocol::Studio::Setup* a_setup, char* a_error, std::size_t a_size)
	{
		std::string error;
		if (!a_setup || a_setup->size != sizeof(SuitProtocol::Studio::Setup)) {
			error = "Suit Protocol received an incompatible helmet-preview setup";
			CopyError(error, a_error, a_size);
			return false;
		}
		const bool result = SuitProtocol::RuntimeService::GetSingleton()
			.BeginStudioHelmetPreview(*a_setup, error);
		CopyError(error, a_error, a_size);
		return result;
	}

	bool Apply(SuitProtocol::Studio::HelmetState a_state, char* a_error, std::size_t a_size)
	{
		std::string error;
		const bool result = SuitProtocol::RuntimeService::GetSingleton()
			.ApplyStudioHelmetState(a_state, error);
		CopyError(error, a_error, a_size);
		return result;
	}

	bool Renew(std::uint32_t a_leaseMs, char* a_error, std::size_t a_size)
	{
		std::string error;
		const bool result = SuitProtocol::RuntimeService::GetSingleton()
			.RenewStudioHelmetPreview(a_leaseMs, error);
		CopyError(error, a_error, a_size);
		return result;
	}

	void Stop()
	{
		SuitProtocol::RuntimeService::GetSingleton().StopStudioHelmetPreview();
	}

	const SuitProtocol::Studio::HelmetPreviewAPI kAPI{
		.version = SuitProtocol::Studio::kHelmetPreviewAPIVersion,
		.Begin = Begin,
		.ApplyState = Apply,
		.Renew = Renew,
		.Stop = Stop
	};
}

extern "C" __declspec(dllexport) const SuitProtocol::Studio::HelmetPreviewAPI*
SuitProtocol_RequestStudioHelmetPreviewAPI(std::uint32_t a_version)
{
	return a_version == SuitProtocol::Studio::kHelmetPreviewAPIVersion ? &kAPI : nullptr;
}
