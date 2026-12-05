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

    // grip-library.json timeline: the shared removal clip runs at 30 fps and the
    // grip owns frames 49 through 87 of it.
    inline constexpr int kLibraryFps = 30;
    inline constexpr int kGripFirstFrame = 49;
    inline constexpr int kGripLastFrame = 87;
    inline constexpr std::size_t kGripFrames = kGripLastFrame - kGripFirstFrame + 1;

    // Library output bones: biceps, forearm and wrist on each side first, the
    // carried helmet shell last. Equip clips drive the arm bones plus the shell carrier.
    inline constexpr std::size_t kOutputBones = 27;
    inline constexpr std::size_t kArmBones = 6;
    inline constexpr std::size_t kShellBone = kOutputBones - 1;
    inline constexpr std::size_t kEquipBones = kArmBones + 1;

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
    enum class EquipClip : unsigned
    {
        Lin,
        Heller
    };
    struct EquipFrame
    {
        std::array<std::array<double, 4>, kArmBones> arms{};
        std::array<double, 3> carrierPosition{};
        std::array<bool, 2> active{};
    };
    struct Motion
    {
        // Local rotations in library output order: biceps, forearm and wrist on each side.
        // The optional prefix ends at F49, where the ordinary grip takes over.
        std::vector<std::array<std::array<double, 4>, kArmBones>> visorReach;
        std::vector<std::array<Sample, kOutputBones>> frames;
        std::array<Sample, 2> crown; // F63 wrists in carried helmet space.
        std::array<std::vector<EquipFrame>, 2> equip;
        void Apply(float seconds, float* const* slots, unsigned count) const noexcept;
        void ApplyEquip(EquipClip clip, float seconds, float* const* slots, unsigned count) const noexcept;
    };
    std::shared_ptr<const Motion> Prepare(const Json& library, const std::string& preset, const Adjustment& edit, bool female = false);
    struct FirstPersonClipTemplate
    {
        Json reference;
        std::vector<std::uint8_t> animation;
        explicit FirstPersonClipTemplate(const std::filesystem::path& path);
    };
    std::vector<std::uint8_t> FitFirstPersonClip(const Motion& motion, const Json& reference, std::vector<std::uint8_t> af, bool equip);
    const std::array<std::string, 21>& Channels();
    Adjustment ReadAdjustment(const Json& file);
    Json WriteAdjustment(const Adjustment& edit);
} // namespace SuitProtocol::Grip
