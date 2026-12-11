#pragma once

#include <array>
#include <cstdint>
#include <limits>

namespace SuitProtocol
{
    // Pure per-menu delivery/probe state machine for HelmetVisorHUD.
    // - Allows a short initial probe backoff window so SFSE HUD mods that inject
    //   OnSuitProtocolHelmetState after MenuOpenCloseEvent still connect.
    // - Caps consecutive invoke failures with backoff so a broken callback never
    //   loops GFxInvoke every frame.
    struct VisorHUDMenuState
    {
        static constexpr std::array<double, 3> kInitialProbeDelaysSec{ 0.10, 0.50, 2.00 };
        static constexpr std::uint8_t kMaxInitialProbes = static_cast<std::uint8_t>(kInitialProbeDelaysSec.size() + 1U);
        static constexpr std::uint8_t kMaxInvokeFailures = 3U;
        static constexpr double kInvokeRetryDelaySec = 0.25;

        std::uintptr_t lastMenuAddr{};
        std::uint32_t seenGeneration{};
        bool lastEquipped{};
        bool lastSealed{};
        bool hasDelivered{};
        bool probed{};
        bool supported{};
        std::uint8_t probeAttempts{};
        std::uint8_t invokeFailures{};
        double nextProbeAt{ -std::numeric_limits<double>::infinity() };
        double nextInvokeAt{ -std::numeric_limits<double>::infinity() };

        void Reset(std::uint32_t generation) noexcept
        {
            lastMenuAddr = 0;
            seenGeneration = generation;
            hasDelivered = false;
            probed = false;
            supported = false;
            probeAttempts = 0;
            invokeFailures = 0;
            nextProbeAt = -std::numeric_limits<double>::infinity();
            nextInvokeAt = -std::numeric_limits<double>::infinity();
        }

        [[nodiscard]] bool ProbeExhausted() const noexcept
        {
            return probed && !supported && probeAttempts >= kMaxInitialProbes;
        }

        [[nodiscard]] bool InvokeExhausted() const noexcept
        {
            return supported && invokeFailures >= kMaxInvokeFailures;
        }

        [[nodiscard]] bool ShouldSkipPoll(double now, std::uint32_t gen, bool equipped, bool sealed,
            bool force, bool hintsSeeded, bool openHint) const noexcept
        {
            if (force || seenGeneration != gen) return false;
            if (hasDelivered && lastEquipped == equipped && lastSealed == sealed) return true;
            if (probed && !supported) {
                return probeAttempts >= kMaxInitialProbes || now < nextProbeAt;
            }
            if (probed && supported) {
                if (invokeFailures >= kMaxInvokeFailures) return true;
                if (invokeFailures > 0 && now < nextInvokeAt) return true;
            }
            if (hintsSeeded && !openHint && !lastMenuAddr && !probed && !hasDelivered) return true;
            return false;
        }

        [[nodiscard]] bool NeedsProbe(std::uintptr_t menuAddr, std::uint32_t gen, double now, bool force) const noexcept
        {
            if (!probed || lastMenuAddr != menuAddr || seenGeneration != gen) return true;
            if (supported) return false;
            if (force) return true;
            return probeAttempts < kMaxInitialProbes && now >= nextProbeAt;
        }

        void RecordProbe(std::uintptr_t menuAddr, std::uint32_t gen, bool found, double now) noexcept
        {
            const bool resetIdentity = !probed || lastMenuAddr != menuAddr || seenGeneration != gen;
            if (resetIdentity) {
                lastMenuAddr = menuAddr;
                seenGeneration = gen;
                probed = true;
                hasDelivered = false;
                probeAttempts = 0;
                invokeFailures = 0;
                nextInvokeAt = -std::numeric_limits<double>::infinity();
            }
            supported = found;
            if (found) {
                nextProbeAt = -std::numeric_limits<double>::infinity();
                return;
            }
            if (probeAttempts < kMaxInitialProbes) {
                const std::size_t delayIndex = probeAttempts;
                ++probeAttempts;
                nextProbeAt = delayIndex < kInitialProbeDelaysSec.size()
                    ? now + kInitialProbeDelaysSec[delayIndex]
                    : std::numeric_limits<double>::infinity();
            }
        }

        [[nodiscard]] bool ShouldInvoke(bool equipped, bool sealed, double now, bool force) const noexcept
        {
            if (!supported) return false;
            if (!force && hasDelivered && lastEquipped == equipped && lastSealed == sealed) return false;
            if (!force && invokeFailures >= kMaxInvokeFailures) return false;
            if (!force && invokeFailures > 0 && now < nextInvokeAt) return false;
            return true;
        }

        void RecordInvoke(bool invoked, bool equipped, bool sealed, double now) noexcept
        {
            if (invoked) {
                lastEquipped = equipped;
                lastSealed = sealed;
                hasDelivered = true;
                invokeFailures = 0;
                nextInvokeAt = -std::numeric_limits<double>::infinity();
                return;
            }
            if (invokeFailures < kMaxInvokeFailures) {
                ++invokeFailures;
            }
            nextInvokeAt = invokeFailures < kMaxInvokeFailures
                ? now + kInvokeRetryDelaySec
                : std::numeric_limits<double>::infinity();
        }
    };
}
