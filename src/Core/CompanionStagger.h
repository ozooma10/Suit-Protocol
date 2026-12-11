#pragma once

#include "Core/PacingPolicy.h"
#include "Core/Types.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace SuitProtocol
{
    struct FollowerProximity
    {
        std::uint32_t actorID{};
        float distanceM{};
        bool inLineOfSight{};
    };

    inline void SortFollowersByProximity(std::vector<FollowerProximity>& ranked)
    {
        // Closest follower reacts first; slight line-of-sight advantage (0.6 m) breaks near ties
        // in favor of companions standing in front of the player. Quantizing to 0.1 mm yields a
        // strict weak ordering (no epsilon intransitivity) while keeping float LOS ties exact.
        const auto key = [](const FollowerProximity& f) noexcept {
            const double d = std::isfinite(f.distanceM)
                ? std::clamp(static_cast<double>(f.distanceM), 0.0, 1.0e6)
                : 1.0e6;
            const auto bucket = static_cast<std::int64_t>(
                std::llround((d - (f.inLineOfSight ? 0.6 : 0.0)) * 10000.0));
            return std::tuple{ bucket, !f.inLineOfSight, f.actorID };
        };
        std::ranges::sort(ranked, [&](const FollowerProximity& a, const FollowerProximity& b) {
            return key(a) < key(b);
        });
    }

    // Separate matching automatic motions in the same cell using proximity-ordered organic stagger.
    // Each deadline is fixed at the player's scene start, so a held pose cannot extend it.
    // Confirmed exposure (!breathable) always bypasses stagger in AutoPolicy.
    class CompanionStagger
    {
    public:
        [[nodiscard]] bool NeedsProximitySample(const Status& player, bool automaticMode = true) const noexcept
        {
            return automaticMode && player.active && player.sceneHandle != 0 && player.sceneHandle != m_scene;
        }

        void Observe(double now,
                     std::uint32_t cell,
                     const Status& player,
                     bool automaticMode = true,
                     std::span<const FollowerProximity> followers = {})
        {
            if (!automaticMode || !player.active || !player.sceneHandle) {
                m_scene = 0;
                return;
            }
            if (player.sceneHandle == m_scene) return;
            ++m_eventSeq;
            m_scene = player.sceneHandle;
            m_cell = cell;
            m_target = player.active->target;
            m_startedAt = now;
            m_deadlines.clear();
            m_ranks.clear();

            if (!followers.empty()) {
                m_rankedScratch.assign(followers.begin(), followers.end());
                SortFollowersByProximity(m_rankedScratch);
                std::size_t rank = 0;
                for (const auto& entry : m_rankedScratch) {
                    if (!entry.actorID || m_deadlines.contains(entry.actorID)) continue;
                    m_ranks.emplace(entry.actorID, rank);
                    m_deadlines.emplace(entry.actorID, now + CompanionStaggerDelaySeconds(rank, entry.actorID, m_eventSeq));
                    ++rank;
                }
            }
            m_defaultUntil = now + CompanionStaggerDelaySeconds(0, 0, m_eventSeq);
        }

        double Until(std::uint32_t cell, TargetState target, std::uint32_t actorID = 0) const
        {
            if (!cell || cell != m_cell || target != m_target) return 0.0;
            if (actorID != 0) {
                if (const auto it = m_deadlines.find(actorID); it != m_deadlines.end()) return it->second;
                return m_startedAt + CompanionStaggerDelaySeconds(m_deadlines.size(), actorID, m_eventSeq);
            }
            return m_defaultUntil;
        }

        std::optional<std::size_t> RankOf(std::uint32_t actorID) const
        {
            if (const auto it = m_ranks.find(actorID); it != m_ranks.end()) return it->second;
            return std::nullopt;
        }

        void Reset()
        {
            m_scene = 0;
            m_cell = 0;
            m_target = TargetState::Unsealed;
            m_startedAt = 0.0;
            m_defaultUntil = 0.0;
            m_deadlines.clear();
            m_ranks.clear();
        }

    private:
        std::int32_t m_scene{};
        std::uint32_t m_cell{};
        TargetState m_target{ TargetState::Unsealed };
        double m_startedAt{};
        double m_defaultUntil{};
        std::uint64_t m_eventSeq{};
        std::unordered_map<std::uint32_t, double> m_deadlines;
        std::unordered_map<std::uint32_t, std::size_t> m_ranks;
        std::vector<FollowerProximity> m_rankedScratch;
    };

    // One follower mirrors the latest manual command, after the player's motion
    // actually starts. Reversing the toggle replaces any outstanding delay.
    class ManualCompanionFollow
    {
    public:
        void Queue(Request request)
        {
            m_request = request;
            m_startAfter.reset();
        }

        std::optional<Request> TakeReady(double now,
                                         const Status& player,
                                         const Status& companion,
                                         std::size_t rank = 0,
                                         std::uint32_t actorID = 0)
        {
            if (!m_request) return {};
            const auto target = m_request->target;
            if (player.desired != target || companion.desired == target) {
                Reset();
                return {};
            }
            // Countermand a follower's pending or active motion immediately.
            // Otherwise wait while the player is blocked, then stagger the start.
            if (!companion.active && !companion.pending) {
                if (player.pending) return {};
                if (!m_request->instant) {
                    if (!m_startAfter) {
                        ++m_eventSeq;
                        m_startAfter = now + ManualFollowDelaySeconds(rank, actorID, m_eventSeq);
                    }
                    if (now < *m_startAfter) return {};
                }
            }
            return std::exchange(m_request, std::nullopt);
        }

        void Reset() { m_request.reset(); m_startAfter.reset(); }
        bool Pending() const { return m_request.has_value(); }
        bool NeedsRank() const noexcept { return m_request.has_value() && !m_request->instant && !m_startAfter.has_value(); }

    private:
        std::optional<Request> m_request;
        std::optional<double> m_startAfter;
        std::uint64_t m_eventSeq{};
    };
}
