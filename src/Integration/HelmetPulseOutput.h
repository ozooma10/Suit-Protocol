#pragma once

#include "Core/HelmetPulse.h"

namespace SuitProtocol
{
    // Owns one retained native instance, never the shared IMAD or cross-fade chain.
    // Called on the same serialized runtime drain as committed presentation.
    class HelmetPulseOutput final : public IHelmetPulse
    {
    public:
        ~HelmetPulseOutput() override { Stop(); }
        bool Start(float strength) override;
        void SetStrength(float strength) override;
        void Stop() override;

    private:
        void* m_instance{};
    };
}
