#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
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
enum class EquipClip : unsigned { Lin, Heller };
struct EquipFrame
{
    std::array<std::array<double, 4>, 6> arms{};
    std::array<double, 3> carrierPosition{};
    std::array<bool, 2> active{};
};
struct Motion
{
    // Local rotations in library output order: biceps, forearm and wrist on each side.
    // The optional prefix ends at F49, where the ordinary grip takes over.
    std::vector<std::array<std::array<double, 4>, 6>> visorReach;
    std::vector<std::array<Sample, 27>> frames;
    std::array<Sample, 2> crown; // F63 wrists in carried helmet space.
    std::array<std::vector<EquipFrame>, 2> equip;
    void Apply(float seconds, float *const *slots, unsigned count) const noexcept;
    void ApplyEquip(EquipClip clip, float seconds, float *const *slots, unsigned count) const noexcept;
};
std::shared_ptr<const Motion> Prepare(const Json &library, const std::string &preset, const Adjustment &edit, bool female = false);
struct FirstPersonClipTemplate
{
    Json reference;
    std::vector<std::uint8_t> animation;
    explicit FirstPersonClipTemplate(const std::filesystem::path& path);
};
std::vector<std::uint8_t> FitFirstPersonClip(const Motion& motion, const Json& reference,
    std::vector<std::uint8_t> af, bool equip);
const std::array<std::string, 21> &Channels();
Adjustment ReadAdjustment(const Json &file);
Json WriteAdjustment(const Adjustment &edit);
} // namespace SuitProtocol::Grip
