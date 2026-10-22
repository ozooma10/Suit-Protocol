#pragma once

#include "Core/HelmetAudio.h"
#include <cstdint>

namespace SuitProtocol
{
    class HelmetAudioOutput final : public IHelmetAudio
    {
    public:
        ~HelmetAudioOutput() override { StopAll(); }
        void Play(HelmetSound sound) override;
        void StopAir() override;
        void StopAll() override;

    private:
        static void Close(std::uint64_t& channel);
        std::uint64_t m_contact{};
        std::uint64_t m_air{};
    };
}
