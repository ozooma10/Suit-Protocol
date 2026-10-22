#include "Integration/HelmetAudioOutput.h"
#include "Integration/OSFEngineAPI.h"

#include <utility>

namespace SuitProtocol
{
    void HelmetAudioOutput::Close(std::uint64_t& channel)
    {
        const auto owned = std::exchange(channel, 0);
        if (owned) {
            if (const auto* api = OSF::API::RequestEngineAPI()) api->CloseAudioChannel(owned);
        }
    }

    void HelmetAudioOutput::Play(HelmetSound sound)
    {
        const auto* api = OSF::API::RequestEngineAPI();
        if (!api) return;
        const char* spec{};
        switch (sound) {
        case HelmetSound::Seal: spec = "Sound/OSF/SuitProtocol/seal.wav"; break;
        case HelmetSound::Release: spec = "Sound/OSF/SuitProtocol/unseal.wav"; break;
        case HelmetSound::ReleaseTail: spec = "Sound/OSF/SuitProtocol/release.wav"; break;
        case HelmetSound::AirA: spec = "Sound/OSF/SuitProtocol/air_a.wav"; break;
        case HelmetSound::AirB: spec = "Sound/OSF/SuitProtocol/air_b.wav"; break;
        }
        auto& channel = sound == HelmetSound::AirA || sound == HelmetSound::AirB ? m_air : m_contact;
        if (!channel) {
            const OSF::API::AudioChannelOptions options{ .latestPending = 1, .maxAgeMs = 250 };
            channel = api->CreateAudioChannelWithOptions(&options);
        }
        const bool accepted = channel && api->PlayAudioChannel(channel, spec);
        REX::DEBUG("[HelmetAudio] {} accepted={}", spec, accepted);
        // Revoked/rejected channels are forgotten; no immediate retry or backlog.
        if (!accepted) Close(channel);
    }

    void HelmetAudioOutput::StopAir() { Close(m_air); }
    void HelmetAudioOutput::StopAll() { Close(m_contact); StopAir(); }
}
