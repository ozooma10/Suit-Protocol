#pragma once
#include <array>
#include <memory>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace SuitProtocol::Grip
{
using Json = nlohmann::json;
using Hand = std::array<double, 21>;
struct Adjustment
{
    std::array<Hand, 2> hands{};
    std::array<double, 2> liftClearanceMm{};
};
struct Sample
{
    std::array<double, 4> rotation{};
    std::array<double, 3> position{};
};
struct Motion
{
    // Local rotations in library output order: biceps, forearm and wrist on each side.
    // The optional prefix ends at F49, where the ordinary grip takes over.
    std::vector<std::array<std::array<double, 4>, 6>> visorReach;
    std::vector<std::array<Sample, 27>> frames;
    void Apply(float seconds, float *const *slots, unsigned count) const noexcept;
};
std::shared_ptr<const Motion> Prepare(const Json &library, const std::string &preset, const Adjustment &edit, bool female = false);
const std::array<std::string, 21> &Channels();
Adjustment ReadAdjustment(const Json &file);
Json WriteAdjustment(const Adjustment &edit);
} // namespace SuitProtocol::Grip
