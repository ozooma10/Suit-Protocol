#pragma once
#include "Core/CarriedAlignment.h"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

    // Library output bones: biceps, forearm and wrist on each side first, ten
    // finger joints per hand next, and the carried helmet shell last. Both
    // removal and equip clips use this layout.
    inline constexpr std::size_t kOutputBones = 27;
    inline constexpr std::size_t kArmBones = 6;
    inline constexpr std::size_t kShellBone = kOutputBones - 1;
    inline constexpr std::size_t kFingerBones = kShellBone - kArmBones;
    inline constexpr std::size_t kEquipBones = kOutputBones;
    // First-person live pose callback layout: L_Clavicle, R_Clavicle (read-only),
    // followed by the 27 library output bones (6 arm, 20 fingers, R_AnimObject1).
    inline constexpr std::size_t kFirstPersonBones = 2 + kOutputBones;
    // Right-arm callback layout for belt-tether stow/unstow clips:
    // R_Biceps, R_Forearm, R_Wrist, R_AnimObject1.
    inline constexpr std::size_t kTetherArmBones = 4;
    inline constexpr int kFirstPersonRouteOffset = 42;
    inline constexpr int kFirstPersonEquipSrcOffset = 24;
    inline constexpr int kFirstPersonEquipFrames = 147;
    inline constexpr int kFirstPersonRemoveFrames = 123;
    // Continuous single-clip stowed_to_head splice coordinates matching authoring/build_continuous_equip.py:
    // for frames >= OutSplice, the clip tail equals the source held_to_head clip at (frame - FrameOffset).
    inline constexpr int kContinuousLinOutSplice = 42;
    inline constexpr int kContinuousLinFrameOffset = 17;
    inline constexpr int kContinuousHellerOutSplice = 42;
    inline constexpr int kContinuousHellerFrameOffset = 9;
    inline constexpr int kContinuousTuckedLinOutSplice = 37;
    inline constexpr int kContinuousTuckedLinFrameOffset = 12;
    inline constexpr int kContinuousTuckedHellerOutSplice = 37;
    inline constexpr int kContinuousTuckedHellerFrameOffset = 4;

    struct Adjustment
    {
        std::array<Hand, 2> hands{};
        std::array<double, 2> liftClearanceMm{};
        bool wideBrim{};
        bool operator==(const Adjustment&) const = default;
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
        Sample carrier{};
        double fingerWeight{};
        std::array<double, 5> fingerWeights{}; // Per-digit sequential roll weights: Thumb..Pinky.
        std::array<bool, 2> active{};
    };
    struct Motion
    {
        // Local rotations in library output order: biceps, forearm and wrist on each side.
        // The optional prefix ends at F49, where the ordinary grip takes over.
        std::vector<std::array<std::array<double, 4>, kArmBones>> visorReach;
        std::vector<std::array<Sample, kOutputBones>> frames;
        std::array<Sample, 2> crown; // Grounded F62 wrists in carried helmet space.
        std::array<std::array<double, 4>, kFingerBones> crownFingers{}; // Grounded F62 local finger rotations.
        std::array<std::vector<EquipFrame>, 2> equip;
        // Precomputed relative rotation deltas (original^-1 * fitted) for live 1P playback.
        std::vector<std::array<std::array<double, 4>, kShellBone>> removeFirstPersonDeltas;
        std::vector<std::array<std::array<double, 4>, kArmBones>> visorReachFirstPersonDeltas;
        std::vector<std::array<std::array<double, 4>, kArmBones>> equipFirstPersonDeltas;
        std::vector<std::uint8_t> equipFirstPersonActive;
        void Apply(float seconds, float* const* slots, unsigned count) const noexcept;
        void ApplyEquip(EquipClip clip, float seconds, float* const* slots, unsigned count, float entryBlend = 1.0F) const noexcept;
        void ApplyFirstPerson(float seconds, bool equip, float* const* slots, unsigned count) const noexcept;
    };
    class CompiledLibrary
    {
    public:
        struct Impl;
        CompiledLibrary() = default;
        explicit operator bool() const noexcept { return m_impl != nullptr; }
        bool HasPreset(const std::string& preset) const noexcept;
        bool HasEquipReference() const noexcept;
        std::shared_ptr<const Motion> Prepare(const std::string& preset, const Adjustment& edit, bool female = false) const;

        bool Serialize(std::vector<std::uint8_t>& out) const;
        static std::optional<CompiledLibrary> Deserialize(std::span<const std::uint8_t> bytes);

    private:
        friend CompiledLibrary CompileLibrary(const Json& library);
        std::shared_ptr<const Impl> m_impl;
    };
    CompiledLibrary CompileLibrary(const Json& library);
    struct LibraryMatch
    {
        std::vector<std::string> meshes;
        std::string ground, preset;
        Adjustment edit;
        std::optional<CarriedAlignment> alignment;
        bool female{};
        bool operator==(const LibraryMatch&) const = default;
    };
    // Only the shipped matches describe the original dropped/worn pairings.
    bool UsesBorrowedHelmetModel(std::span<const LibraryMatch> defaults, std::string_view ground,
        std::span<const std::string> wornPaths) noexcept;

    struct LibraryPackage
    {
        std::array<std::string, kOutputBones> outputNames{};
        std::map<std::string, std::string> labels;
        std::vector<LibraryMatch> matches;
        CompiledLibrary library;

        bool Serialize(std::vector<std::uint8_t>& out) const;
        static std::optional<LibraryPackage> Deserialize(std::span<const std::uint8_t> bytes);
    };
    LibraryMatch ParseLibraryMatch(const Json& entry, const CompiledLibrary& library);
    LibraryPackage CompilePackage(const Json& library);
    std::shared_ptr<const Motion> Prepare(const Json& library, const std::string& preset, const Adjustment& edit, bool female = false);
    const std::array<std::string, 21>& Channels();
    Adjustment ReadAdjustment(const Json& file);
    Json WriteAdjustment(const Adjustment& edit);

    // Shift the right wrist (and its child R_AnimObject1) by `deltaActor * weight` in actor-root
    // meters (+X right, +Y forward, +Z up) using rigid 2-bone right-arm IK in R_Clavicle space,
    // preserving wrist orientation and palm-to-helmet contact. No-op for near-zero shift/weight.
    bool ApplyTetherReachShift(float* const* slots,
                               unsigned count,
                               const std::array<float, 3>& deltaActor,
                               float weight) noexcept;
} // namespace SuitProtocol::Grip
