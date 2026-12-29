#include "Core/GripMotion.h"
#include "Core/CarriedAlignment.h"
#include "Core/HelmetBoundsGrip.h"
#include "Core/StarfieldNif.h"
#include "RuntimeFitFixture.h"
#include "FirstPersonPoseFixture.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <iostream>
#include <unordered_map>
using namespace SuitProtocol::Grip;
namespace
{
    using SuitProtocol::Grip::Test::IdentityAt;
    using SuitProtocol::Grip::Test::MakeFirstPersonPose;
    void CheckFirstPersonLive(const Json& library)
    {
        auto checkUnit = [](const std::array<float, 16>& m, const char* label) {
            for (int c = 0; c < 3; ++c) {
                const double n = double(m[c * 4]) * m[c * 4] + double(m[c * 4 + 1]) * m[c * 4 + 1] + double(m[c * 4 + 2]) * m[c * 4 + 2];
                if (!std::isfinite(n) || std::abs(n - 1.0) > 1.e-4) throw std::runtime_error(label);
            }
            if (!std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14])) throw std::runtime_error(label);
        };
        for (bool equip : { false, true }) {
            const int nFrames = equip ? kFirstPersonEquipFrames : kFirstPersonRemoveFrames;
            for (bool female : { false, true })
                for (const auto& [name, preset] : library.at("presets").items()) {
                    auto grip = Prepare(library, name, {}, female);
                    // Verify firm carry hold (zero shell drift relative to right wrist during carry=1.0 window).
                    const int firmFirst = equip ? 10 : 34;
                    const int firmLast = equip ? 38 : 58;
                    std::optional<std::array<float, 16>> firmShell;
                    for (int f = 0; f < nFrames; f += 3) {
                        auto mats = MakeFirstPersonPose(double(f) * 0.05);
                        std::array<float*, kFirstPersonBones> ptrs{};
                        for (size_t k = 0; k < kFirstPersonBones; ++k) ptrs[k] = mats[k].data();
                        grip->ApplyFirstPerson((float(f) + 0.25F) / 30.0F, equip, ptrs.data(), kFirstPersonBones);
                        for (size_t k = 2; k < kFirstPersonBones; ++k) checkUnit(mats[k], "non-orthonormal 1P live bone");
                        if (f >= firmFirst && f <= firmLast) {
                            if (!firmShell) firmShell = mats[28];
                            else {
                                double dp = 0.0;
                                for (int k = 12; k < 15; ++k) dp += double(mats[28][k] - (*firmShell)[k]) * double(mats[28][k] - (*firmShell)[k]);
                                if (std::sqrt(dp) > 1.e-4) throw std::runtime_error("1P carried shell drifted in hand for " + name);
                            }
                        }
                    }
                    // Out-of-range times must leave every bone untouched.
                    auto untouched = MakeFirstPersonPose(0.0);
                    auto checkOut = untouched;
                    std::array<float*, kFirstPersonBones> ptrs{};
                    for (size_t k = 0; k < kFirstPersonBones; ++k) ptrs[k] = checkOut[k].data();
                    grip->ApplyFirstPerson(-0.1F, equip, ptrs.data(), kFirstPersonBones);
                    grip->ApplyFirstPerson(10.0F, equip, ptrs.data(), kFirstPersonBones);
                    if (checkOut != untouched) throw std::runtime_error("1P live pose wrote outside clip window");
                }
            // Custom thumb edit must change left thumb rotation during both equip and remove.
            Adjustment edit;
            edit.hands[0][6] = 25.0;
            auto standard = Prepare(library, "constellation-v1", {});
            auto changed = Prepare(library, "constellation-v1", edit);
            const float sampleSec = equip ? 20.0F / 30.0F : 35.0F / 30.0F;
            auto mStd = MakeFirstPersonPose(1.0), mEdit = MakeFirstPersonPose(1.0);
            std::array<float*, kFirstPersonBones> pStd{}, pEdit{};
            for (size_t k = 0; k < kFirstPersonBones; ++k) { pStd[k] = mStd[k].data(); pEdit[k] = mEdit[k].data(); }
            standard->ApplyFirstPerson(sampleSec, equip, pStd.data(), kFirstPersonBones);
            changed->ApplyFirstPerson(sampleSec, equip, pEdit.data(), kFirstPersonBones);
            if (mStd[8] == mEdit[8]) throw std::runtime_error("1P live thumb edit lost");
        }
        // Pre-F49 visorReach must affect 1P arm rotations on presets that author visorReach.
        auto reachMotion = Prepare(library, "constellation-v1", {});
        if (reachMotion->visorReachFirstPersonDeltas.empty()) throw std::runtime_error("missing 1P visorReach deltas");
        auto before = MakeFirstPersonPose(0.0), after = before;
        std::array<float*, kFirstPersonBones> ptrs{};
        for (size_t k = 0; k < kFirstPersonBones; ++k) ptrs[k] = after[k].data();
        reachMotion->ApplyFirstPerson(3.5F / 30.0F, false, ptrs.data(), kFirstPersonBones);
        bool armMoved = false;
        for (size_t k = 2; k < 8; ++k) armMoved |= (after[k] != before[k]);
        if (!armMoved) throw std::runtime_error("1P pre-F49 visorReach had no effect");

        // Verify frame-to-frame rotation continuity across every boundary of ApplyFirstPerson.
        auto maxRotDeg = [](const std::array<std::array<float, 16>, kFirstPersonBones>& a,
                            const std::array<std::array<float, 16>, kFirstPersonBones>& b) {
            double worst = 0.0;
            for (size_t k = 2; k < kFirstPersonBones; ++k) {
                double tr = 0.0;
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) tr += double(a[k][c * 4 + r]) * double(b[k][c * 4 + r]);
                const double cosA = std::clamp((tr - 1.0) * 0.5, -1.0, 1.0);
                worst = std::max(worst, std::acos(cosA) * 180.0 / 3.14159265358979323846);
            }
            return worst;
        };
        for (bool equip : { false, true }) {
            const int nFrames = equip ? kFirstPersonEquipFrames : kFirstPersonRemoveFrames;
            for (bool female : { false, true })
                for (const auto& [name, preset] : library.at("presets").items()) {
                    auto grip = Prepare(library, name, {}, female);
                    for (int f = 1; f < nFrames; ++f) {
                        auto mA = MakeFirstPersonPose(0.0), mB = mA;
                        std::array<float*, kFirstPersonBones> pA{}, pB{};
                        for (size_t k = 0; k < kFirstPersonBones; ++k) { pA[k] = mA[k].data(); pB[k] = mB[k].data(); }
                        grip->ApplyFirstPerson((float(f) - 0.0001F) / 30.0F, equip, pA.data(), kFirstPersonBones);
                        grip->ApplyFirstPerson((float(f) + 0.0001F) / 30.0F, equip, pB.data(), kFirstPersonBones);
                        const double deg = maxRotDeg(mA, mB);
                        if (deg > 0.25) {
                            throw std::runtime_error("1P continuity jump (" + std::to_string(deg) + " deg) in " +
                                (equip ? "equip" : "remove") + " for " + name + " across frame " + std::to_string(f));
                        }
                    }
                }
        }
    }
    void CheckVisorReach(const Motion& motion, bool fitted)
    {
        std::array<std::array<float, 16>, 27> pose{};
        std::array<float*, 27> slots{};
        for (size_t i = 0; i < slots.size(); ++i) slots[i] = pose[i].data();
        const auto untouched = pose;
        const float start = fitted ? 50.f - static_cast<float>(motion.visorReach.size()) : 49.f;
        motion.Apply((start - 1.f) / 30, slots.data(), 27);
        if (pose != untouched) throw std::runtime_error("unexpected early grip override");
        motion.Apply((fitted ? (start + 49.f) * .5f : 40.f) / 30, slots.data(), 27);
        for (size_t i = 0; i < slots.size(); ++i)
            if ((pose[i] != untouched[i]) != (fitted && i < 6))
                throw std::runtime_error("visor touch must drive only the six arm rotations");
    }

    void CheckCarriedAlignment()
    {
        using SuitProtocol::CarriedAlignment;
        auto roundTrip = [](const SuitProtocol::HelmetModelFit& original) {
            const Json json = CarriedAlignment::FromFit(&original);
            const auto restored = json.get<CarriedAlignment>().Fit();
            for (unsigned i = 0; i < 9; ++i)
                if (std::abs(original.rotation[i] - restored.rotation[i]) > 0.00002f)
                    throw std::runtime_error("carried rotation changed across export");
            for (unsigned i = 0; i < 3; ++i)
                if (std::abs(original.translation[i] - restored.translation[i]) > 0.000001f)
                    throw std::runtime_error("carried translation changed across export");
        };
        for (const auto& fit : SuitProtocol::HelmetModelFits()) roundTrip(fit);
        for (float pitch : { -90.f, 90.f, 36.f }) roundTrip(CarriedAlignment{ { 17, -19, 42 }, { 26, pitch, -47 } }.Fit());
        Json valid = CarriedAlignment{};
        for (Json invalid :
             { Json::array({ 1, 2 }), Json::array({ 1, 2, 3, 4 }), Json::array({ 0, 0, 2100 }), Json::array({ 0, 0, "1" }) }) {
            auto candidate = valid;
            candidate["positionMm"] = invalid;
            try {
                (void)candidate.get<CarriedAlignment>();
            } catch (const std::exception&) {
                continue;
            }
            throw std::runtime_error("accepted invalid carried alignment");
        }
    }
    void CheckEquip(const Motion& motion)
    {
        for (const auto family : { EquipClip::Lin, EquipClip::Heller }) {
            const auto& poses = motion.equip[static_cast<size_t>(family)];
            if (poses.empty()) throw std::runtime_error("missing equip fit");
            std::array<std::array<float, 16>, kEquipBones> matrices{};
            std::array<float*, kEquipBones> slots{};
            for (size_t j = 0; j < slots.size(); ++j) slots[j] = matrices[j].data();
            for (size_t f = 0; f + 1 < poses.size(); ++f) {
                matrices = {};
                for (size_t j = kArmBones; j < kShellBone; ++j) matrices[j][0] = matrices[j][5] = matrices[j][10] = matrices[j][15] = 1.f;
                motion.ApplyEquip(family, (float(f) + .5f) / 30, slots.data(), kEquipBones);
                for (size_t s = 0; s < 2; ++s) {
                    const bool active = poses[f].active[s] || poses[f + 1].active[s];
                    for (size_t j = s * 3; j < s * 3 + 3; ++j) {
                        const auto& m = matrices[j];
                        const double norm = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
                        if (!std::isfinite(norm) || std::abs(norm - double(active)) > 1.e-5 || m[12] || m[13] || m[14])
                            throw std::runtime_error("invalid equip arm rotation");
                    }
                }
                const bool rightActive = poses[f].active[1] || poses[f + 1].active[1];
                const auto& carrier = matrices[kShellBone];
                const double cnorm = double(carrier[0]) * carrier[0] + double(carrier[1]) * carrier[1] + double(carrier[2]) * carrier[2];
                if (!std::isfinite(cnorm) || std::abs(cnorm - double(rightActive)) > 1.e-5 ||
                    !std::isfinite(carrier[12]) || !std::isfinite(carrier[13]) || !std::isfinite(carrier[14]))
                    throw std::runtime_error("invalid equip carrier transform");
                for (size_t j = kArmBones; j < kShellBone; ++j) {
                    const auto& m = matrices[j];
                    const double fnorm = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
                    if (!std::isfinite(fnorm) || std::abs(fnorm - 1.) > 1.e-5 || m[12] || m[13] || m[14])
                        throw std::runtime_error("invalid equip finger rotation");
                }
            }
            matrices = {};
            motion.ApplyEquip(family, 6.f, slots.data(), kEquipBones);
            // Verify entryBlend ramp used by continuous single-clip stowed_to_head playback:
            // entryBlend=0 must leave slots untouched, 0.5 must stay orthonormal and interpolate smoothly.
            std::array<std::array<float, 16>, kEquipBones> base{};
            for (size_t j = 0; j < kEquipBones; ++j) base[j] = IdentityAt(0.01F * float(j), -0.02F, 0.03F);
            auto zero = base;
            std::array<float*, kEquipBones> zeroSlots{};
            for (size_t j = 0; j < kEquipBones; ++j) zeroSlots[j] = zero[j].data();
            const float sampleSec = family == EquipClip::Lin ? 45.0F / 30.0F : 35.0F / 30.0F;
            motion.ApplyEquip(family, sampleSec, zeroSlots.data(), kEquipBones, 0.0F);
            if (zero != base) throw std::runtime_error("ApplyEquip with entryBlend=0 mutated slots");
            auto half = base;
            std::array<float*, kEquipBones> halfSlots{};
            for (size_t j = 0; j < kEquipBones; ++j) halfSlots[j] = half[j].data();
            motion.ApplyEquip(family, sampleSec, halfSlots.data(), kEquipBones, 0.5F);
            for (size_t j = 0; j < kEquipBones; ++j) {
                const auto& m = half[j];
                const double norm = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
                if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1.e-4 ||
                    !std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14]))
                    throw std::runtime_error("ApplyEquip entryBlend=0.5 produced invalid matrix");
            }
            auto full = base;
            std::array<float*, kEquipBones> fullSlots{};
            for (size_t j = 0; j < kEquipBones; ++j) fullSlots[j] = full[j].data();
            motion.ApplyEquip(family, sampleSec, fullSlots.data(), kEquipBones, 1.0F);
            for (int k = 12; k < 15; ++k) {
                const double expected = 0.5 * double(base[kShellBone][k]) + 0.5 * double(full[kShellBone][k]);
                if (std::abs(double(half[kShellBone][k]) - expected) > 1.e-4)
                    throw std::runtime_error("ApplyEquip entryBlend=0.5 carrier translation mismatch");
            }
            if (matrices != decltype(matrices){}) throw std::runtime_error("equip fit exceeded clip window");
        }
    }
    void CheckRemovalLock(const Motion& motion, const std::string& name)
    {
        // With no extra liftClearanceMm, F63..F79 must hold the right wrist rigidly
        // locked to R_AnimObject1 so the carried helmet does not drift inside the hand.
        const auto& ref = motion.frames.at(63 - kGripFirstFrame)[kShellBone];
        for (int f = 64; f <= 79; ++f) {
            const auto& cur = motion.frames.at(f - kGripFirstFrame)[kShellBone];
            double dp = 0;
            for (size_t k = 0; k < 3; ++k) dp += (cur.position[k] - ref.position[k]) * (cur.position[k] - ref.position[k]);
            double dot = 0;
            for (size_t k = 0; k < 4; ++k) dot += cur.rotation[k] * ref.rotation[k];
            if (std::sqrt(dp) > 1.e-5 || std::abs(dot) < 0.999999)
                throw std::runtime_error("third-person removal helmet drifted in hand for " + name);
        }
    }
    void CheckBoundsGrip(const Json& library)
    {
        // Corrupt/empty inputs must fail gracefully without throwing.
        const std::vector<std::uint8_t> junk{ 1, 2, 3, 4, 5, 6, 7, 8 };
        if (!ParseGroundNifGeometry(junk).empty() || !ReadMeshVertices(junk).empty() || MeasureHelmetProfile(junk, nullptr).has_value())
            throw std::runtime_error("bounds grip accepted corrupt binary input");

        // Narrow tapered helmet -> inward wrist shift + positive finger curl + zero hip clearance.
        const HelmetProfile narrow{ -0.100, 0.100, -0.075, 0.075, { 0.0, 0.009, 0.1434 }, 0.100, 0.140, 0.135, true, true };
        const auto narrowEdit = EstimateParametricAdjustment(narrow);
        if (narrowEdit.hands[0][2] < 15.0 || narrowEdit.hands[1][2] < 15.0 || narrowEdit.hands[0][9] <= 0.0 || narrowEdit.hands[1][9] <= 0.0)
            throw std::runtime_error("narrow parametric grip did not pull wrists/fingers inward");
        if (EstimateHipClearanceOffset(narrow).has_value())
            throw std::runtime_error("narrow helmet should not receive outward hip clearance");
        (void)ReadAdjustment(WriteAdjustment(narrowEdit));
        auto narrowMotion = Prepare(library, "constellation-v1", narrowEdit, false);
        CheckEquip(*narrowMotion);

        // Wide boxy helmet -> outward wrist shift + negative finger curl + rear-right hip clearance.
        const HelmetProfile wide{ -0.155, 0.155, -0.152, 0.152, { 0.0, 0.009, 0.1434 }, 0.155, 0.170, 0.150, true, true };
        const auto wideEdit = EstimateParametricAdjustment(wide);
        if (wideEdit.hands[0][2] > -25.0 || wideEdit.hands[1][2] > -25.0 || wideEdit.hands[0][9] >= 0.0 || wideEdit.hands[1][9] >= 0.0)
            throw std::runtime_error("wide parametric grip did not push wrists/fingers outward");
        const auto wideHip = EstimateHipClearanceOffset(wide);
        if (!wideHip || (*wideHip)[0] <= 0.005F || (*wideHip)[1] <= 0.005F || (*wideHip)[2] >= -0.015F)
            throw std::runtime_error("wide helmet did not receive expected rear-right hip clearance");
        (void)ReadAdjustment(WriteAdjustment(wideEdit));
        auto wideMotion = Prepare(library, "constellation-v1", wideEdit, true);
        CheckEquip(*wideMotion);

        // Asymmetric helmet (bulky right pod only) -> left unchanged, right outward.
        const HelmetProfile asym{ -0.1219, 0.155, -0.1103, 0.144, { 0.016, 0.009, 0.1434 }, 0.138, 0.157, 0.141, true, true };
        const auto asymEdit = EstimateParametricAdjustment(asym);
        if (std::abs(asymEdit.hands[0][2]) > 0.5 || asymEdit.hands[1][2] > -25.0)
            throw std::runtime_error("asymmetric parametric grip did not isolate right-side bulk");

        // Unfitted ground NIF exported centered at (0, 0, 0) -> auto-centered onto Constellation shell.
        const HelmetProfile originZero{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.0, 0.0 }, 0.120, 0.150, 0.140, true, true };
        const auto centered = EstimateAutoCenterFit(originZero);
        if (!centered || std::abs(centered->translation[2] - 0.143376F) > 0.001F || std::abs(centered->translation[0] + 0.001068F) > 0.001F)
            throw std::runtime_error("auto-centering failed for origin-centered ground NIF");
        // Absurdly offset geometry (> 50 cm) must be rejected.
        const HelmetProfile bogusOrigin{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.0, 1.80 }, 0.120, 0.150, 0.140, true, true };
        if (EstimateAutoCenterFit(bogusOrigin).has_value())
            throw std::runtime_error("auto-centering accepted out-of-range geometry origin");

        // Real Starfield Constellation NIF + .mesh verification when local assets exist.
        const auto nifPath = std::filesystem::path("authoring/local-assets/nif/spacesuit_constellation_helmet_go.nif");
        if (std::filesystem::is_regular_file(nifPath)) {
            auto readBytes = [](const std::filesystem::path& p) {
                std::ifstream in(p, std::ios::binary | std::ios::ate);
                const auto size = in.tellg();
                if (size <= 0) return std::vector<std::uint8_t>{};
                in.seekg(0);
                std::vector<std::uint8_t> buf(static_cast<std::size_t>(size));
                if (!in.read(reinterpret_cast<char*>(buf.data()), size)) return std::vector<std::uint8_t>{};
                return buf;
            };
            const auto nifBytes = readBytes(nifPath);
            const auto parts = ParseGroundNifGeometry(nifBytes);
            if (parts.size() != 2 || !parts[0].hasBounds || parts[0].lod0MeshPath.empty())
                throw std::runtime_error("failed to parse Constellation ground NIF geometry");
            const auto meshProfile = MeasureHelmetProfile(nifBytes, nullptr, [&](const std::string& rel) {
                return readBytes(std::filesystem::path("authoring/local-assets") / rel);
            });
            if (!meshProfile || !meshProfile->fromMesh || !meshProfile->hasTipBand)
                throw std::runtime_error("failed to measure Constellation .mesh profile");
            const auto meshEdit = EstimateParametricAdjustment(*meshProfile);
            if (std::abs(meshEdit.hands[0][2]) > 0.5 || std::abs(meshEdit.hands[1][2]) > 0.5 || std::abs(meshEdit.hands[0][9]) > 0.5)
                throw std::runtime_error("Constellation .mesh profile did not reproduce neutral grip");
            if (EstimateAutoCenterFit(*meshProfile).has_value())
                throw std::runtime_error("Constellation should not trigger auto-centering");
            if (EstimateHipClearanceOffset(*meshProfile).has_value())
                throw std::runtime_error("Constellation should not trigger hip clearance");
            if (EstimateWaistHoldPose(*meshProfile).has_value() || meshProfile->waistInset != 0.0F)
                throw std::runtime_error("Constellation should not trigger waist-hold tuck");
            const auto aabbProfile = MeasureBoundsFromParts(parts, nullptr);
            if (!aabbProfile || aabbProfile->fromMesh || aabbProfile->waistInset != 0.0F)
                throw std::runtime_error("failed to measure Constellation AABB bounds profile");
            if (EstimateAutoCenterFit(*aabbProfile).has_value())
                throw std::runtime_error("Constellation AABB bounds should not trigger auto-centering");
            if (EstimateHipClearanceOffset(*aabbProfile).has_value())
                throw std::runtime_error("Constellation AABB bounds should not trigger hip clearance");
            const auto aabbEdit = EstimateParametricAdjustment(*aabbProfile);
            if (std::abs(aabbEdit.hands[0][2]) > 2.5 || std::abs(aabbEdit.hands[1][2]) > 2.5)
                throw std::runtime_error("Constellation AABB fallback drifted from neutral grip");

            // Moderately shifted shell (5 cm in Z) must still re-center its palm band cleanly.
            const SuitProtocol::HelmetModelFit shiftedFit{
                .id = "shifted",
                .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 },
                .translation = { 0.0F, 0.0F, -0.05F },
            };
            const auto shiftedProfile = MeasureHelmetProfileFromParts(parts, &shiftedFit, [&](const std::string& rel) {
                return readBytes(std::filesystem::path("authoring/local-assets") / rel);
            });
            if (!shiftedProfile || !shiftedProfile->fromMesh ||
                std::abs(shiftedProfile->leftPalmX - meshProfile->leftPalmX) > 0.002 ||
                std::abs(shiftedProfile->rightPalmX - meshProfile->rightPalmX) > 0.002)
                throw std::runtime_error("moderately shifted shell failed to re-center palm sampling band");

            // Runtime ground-to-worn exact fit on real Constellation assets must recover identity D.
            const auto wornNifPath = std::filesystem::path("authoring/local-assets/nif/spacesuit_constellation_helmet_m.nif");
            if (std::filesystem::is_regular_file(wornNifPath)) {
                const std::vector<std::string> wornPaths{ "clothes/spacesuit_constellation/spacesuit_constellation_helmet_m.nif" };
                const auto solved = SolveRuntimeHelmetFit(parts, wornPaths, [&](const std::string& rel) {
                    if (rel.starts_with("meshes/")) return readBytes(wornNifPath);
                    return readBytes(std::filesystem::path("authoring/local-assets") / rel);
                });
                if (!solved || !solved->exact || solved->residualMm > 0.1F)
                    throw std::runtime_error("runtime fitter failed on real Constellation assets");
                const double tErrMm = std::sqrt(
                    double(solved->fit.translation[0]) * solved->fit.translation[0] +
                    double(solved->fit.translation[1]) * solved->fit.translation[1] +
                    double(solved->fit.translation[2]) * solved->fit.translation[2]) * 1000.0;
                const double tr = std::clamp((double(solved->fit.rotation[0]) + solved->fit.rotation[4] + solved->fit.rotation[8] - 1.0) * 0.5, -1.0, 1.0);
                const double rotDeg = std::acos(tr) * 180.0 / 3.14159265358979323846;
                if (tErrMm > 0.1 || rotDeg > 0.05)
                    throw std::runtime_error("runtime fitter on Constellation drifted from identity");
            }
        }
    }

    void CheckWaistInset()
    {
        // A narrow, high-rimmed shell with a wider attachment on the arm side.
        // Only the torso-facing edge should determine how far the arm moves.
        const Test::RuntimeFitFixture fixture;
        auto shell = fixture.groundVerts;
        for (auto& p : shell) {
            if (p[0] < 0) p[0] *= 0.88F;
            p[2] += 0.022F;
        }
        auto measure = [&](const SuitProtocol::HelmetModelFit* fit = nullptr) {
            const auto profile = MeasureHelmetProfileFromVertices(
                std::span{ &fixture.groundPart, 1 }, std::span{ &shell, 1 }, fit);
            if (!profile || !profile->fromMesh) throw std::runtime_error("missing waist inset mesh");
            return profile->waistInset;
        };
        const float inset = measure();
        if (inset < 0.010F || inset > 0.020F)
            throw std::runtime_error("narrow helmet did not move inward at the waist");
        shell.push_back({ -0.210F, 0.0F, 0.20F });
        if (std::abs(measure() - inset) > 0.001F)
            throw std::runtime_error("isolated vertex changed waist reach");

        // Honor fitted placement and cap the correction for unusually small models.
        SuitProtocol::HelmetModelFit fit{ .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
        fit.translation[0] = -0.020F;
        if (measure(&fit) != 0.0F) throw std::runtime_error("already seated helmet moved inward");
        fit.translation[0] = 0.030F;
        if (measure(&fit) != 0.025F) throw std::runtime_error("uncapped waist inset");

        // A substantial side piece outside the palm band must still clear the torso.
        for (int i = 0; i < 20; ++i) shell.push_back({ -0.140F, -0.060F, 0.08F + i * 0.002F });
        if (measure() != 0.0F) throw std::runtime_error("waist inset ignored side attachment");
    }

    void CheckRuntimeHelmetFit()
    {
        // Corrupt inputs must fail cleanly.
        const std::vector<std::uint8_t> junk{ 1, 2, 3, 4, 5, 6, 7, 8 };
        if (!ParseWornNifGeometry(junk).empty() || ReadSkinnedMeshBone(junk, 0).has_value())
            throw std::runtime_error("runtime helmet fit accepted corrupt binary data");
        if (!Detail::NormalizeMeshResource("fortnitemando\\").empty() ||
            !Detail::NormalizeMeshResource("geometries/fortnitemando/.mesh").empty() ||
            Detail::NormalizeMeshResource("Kellic\\helmet") != "geometries/kellic/helmet.mesh")
            throw std::runtime_error("optional mesh factory directory did not resolve correctly");

        const Test::RuntimeFitFixture fixture;
        const auto& groundPart = fixture.groundPart;
        const auto embedded = fixture("meshes/test/inline.nif");
        auto inlineParts = ParseWornNifGeometry(embedded, true);
        if (inlineParts.size() != 1 || inlineParts[0].lod0Vertices != fixture.groundVerts.size() ||
            !inlineParts[0].lod0MeshPath.empty() || !ParseWornNifGeometry(embedded).empty() ||
            RigidHeadPieces(inlineParts, {}).size() != 1)
            throw std::runtime_error("embedded helmet did not use its inline vertex and weight buffers");
        inlineParts[0].embeddedHeadVertices = 108;
        if (!RigidHeadPieces(inlineParts, {}).empty()) throw std::runtime_error("kept a neck-dominated shape");
        auto pieces = ParseWornNifGeometry(fixture("meshes/clothes/test/boba.nif"));
        auto rigid = RigidHeadPieces(pieces, fixture);
        if (rigid.size() != 1 || rigid[0].shape != "TestHelmet:0" || rigid[0].boneCount != 2)
            throw std::runtime_error("failed to select rigid helmet from SkinAttach");
        auto light = pieces;
        light.front().lod0Vertices = 4;
        if (!RigidHeadPieces(light, fixture).empty()) throw std::runtime_error("mistook face light for a helmet");
        pieces.push_back(pieces.front());
        if (!RigidHeadPieces(pieces, fixture).empty()) throw std::runtime_error("accepted ambiguous worn shapes");
        pieces.back().shape = "HelmetWithNeckSeal";
        pieces.back().bones[1].boneName = "C_Neck1";
        rigid = RigidHeadPieces(pieces, fixture);
        if (rigid.size() != 2 || rigid.back().fixed.size() != 1 || rigid.back().fixed.front().index != 1)
            throw std::runtime_error("lost head geometry sharing a shape with the neck");
        // Both fixture bones have the same rotation. The offset in the second
        // mesh-to-bone transform must cancel in prop space or the panel tears.
        const auto& anchor = rigid.back().fixed.front().placement;
        const auto& offset = pieces.back().bones[1].translation;
        const auto head = HeadInPropSpace();
        for (std::size_t row = 0; row < 3; ++row) {
            auto origin = anchor.translation[row];
            for (std::size_t col = 0; col < 3; ++col) origin += anchor.rotation[3 * row + col] * offset[col];
            if (std::abs(origin - head.translation[row]) > 0.0001F)
                throw std::runtime_error("neck and head bind poses separated");
        }
        if (!RigidHeadPieces(pieces, {}).empty()) throw std::runtime_error("accepted mixed shape without mesh data");
        pieces.back().bones[0].boneName = "C_Neck1";
        if (RigidHeadPieces(pieces, fixture).size() != 1) throw std::runtime_error("included neck-only geometry");
        pieces.front().bones.clear();
        if (!RigidHeadPieces(pieces, fixture).empty()) throw std::runtime_error("accepted mesh without a head binding");
        if (head.scale != 1.0F || std::abs(head.translation[2] - 0.09556F) > 0.0001F ||
            std::abs(head.rotation[2] + 1.0F) > 0.0001F)
            throw std::runtime_error("wrong C_Head to prop space transform");
        const auto& groundVerts = fixture.groundVerts;
        const auto& groundRot90 = fixture.groundRot90;
        const auto loader = std::cref(fixture);
        // A multipart helmet must respect one decode budget even when each
        // individual part is legal. Keep the cheap bounds fallback usable.
        auto largePart = groundPart;
        largePart.lod0Vertices = Detail::kMaxFitVertices / 2 + 1;
        const std::array largeParts{ largePart, largePart };
        unsigned reads = 0;
        const auto overBudget = LoadGroundPartVertices(largeParts, [&](const std::string&) {
            ++reads;
            return std::vector<std::uint8_t>{};
        });
        const auto bounds = MeasureHelmetProfileFromVertices(largeParts, overBudget, nullptr);
        if (!overBudget.empty() || reads || !bounds || bounds->fromMesh)
            throw std::runtime_error("oversize multipart NIF did not use the bounds fallback");
        // Asset tools can leave a stale NIF count. Enforce the same budget on
        // the real external vertex counts before allocating the second part.
        auto mesh = fixture(groundPart.lod0MeshPath);
        std::memcpy(mesh.data() + 16, &largePart.lod0Vertices, sizeof(largePart.lod0Vertices));
        mesh.resize(20 + std::size_t(largePart.lod0Vertices) * 6);
        const std::array staleParts{ groundPart, groundPart };
        if (!LoadGroundPartVertices(staleParts, [&](const std::string&) { return mesh; }).empty())
            throw std::runtime_error("underspecified multipart NIF exceeded the decoded vertex budget");

        // Indexed strap/stalk vertices alone cannot determine a helmet's
        // orientation. A diagonal line has a sizeable AABB on every axis.
        const std::array<std::string, 1> helmetOnly{ "clothes/test/boba.nif" };
        const auto lineLoader = [&](const std::string& path) {
            auto bytes = fixture(path);
            if (path.ends_with(".mesh")) {
                for (std::size_t i = 0; i < groundVerts.size(); ++i) {
                    const auto coordinate = static_cast<std::int16_t>(7 * i);
                    for (unsigned axis = 0; axis < 3; ++axis)
                        std::memcpy(bytes.data() + 20 + i * 6 + axis * 2, &coordinate, sizeof(coordinate));
                }
            }
            return bytes;
        };
        if (SolveRuntimeHelmetFit(std::span{ &groundPart, 1 }, helmetOnly, lineLoader))
            throw std::runtime_error("collinear head vertices yielded an ambiguous helmet fit");

        const auto exactRes = fixture.SolveExact();
        if (!exactRes || !exactRes->exact || exactRes->matchedWorn != "clothes/test/boba.nif" || exactRes->residualMm > 0.2F)
            throw std::runtime_error("runtime fitter failed exact multi-addon correspondence");
        // Check recovered correction matches expected ~(+0, +18.7, +17.8) mm and ~13.52 deg pitch.
        const double exCos = std::clamp((double(exactRes->fit.rotation[0]) + exactRes->fit.rotation[4] + exactRes->fit.rotation[8] - 1.0) * 0.5, -1.0, 1.0);
        const double exDeg = std::acos(exCos) * 180.0 / 3.14159265358979323846;
        if (std::abs(exDeg - 13.52) > 0.1 || std::abs(exactRes->fit.translation[1] * 1000.0 - 18.7) > 0.5 ||
            std::abs(exactRes->fit.translation[2] * 1000.0 - 17.8) > 0.5)
            throw std::runtime_error("runtime exact fit recovered wrong Boba-like correction");

        const auto icpRes = fixture.SolveGeometric();
        if (!icpRes || icpRes->exact || icpRes->residualMm > 1.0F)
            throw std::runtime_error("runtime ICP failed on 90-deg rotated + shuffled + collared helmet");
        auto job = Test::RuntimeFitFixture{}.PrepareGeometric(); // Source VFS and fixture are now gone.
        if (!job) throw std::runtime_error("missing deferred geometry solve");
        const auto deferred = job();
        if (!deferred || deferred->exact || deferred->matchedWorn != icpRes->matchedWorn ||
            deferred->fit.translation != icpRes->fit.translation || deferred->fit.rotation != icpRes->fit.rotation)
            throw std::runtime_error("deferred geometry fit disagreed with synchronous validation");
        auto exactGround = std::make_shared<const GroundPartVertices>(
            LoadGroundPartVertices(std::span{ &groundPart, 1 }, loader));
        const auto immediate = PrepareRuntimeHelmetFit(exactGround, fixture.multiWorn, loader, job);
        if (job || !immediate || !immediate->exact || immediate->fit.translation != exactRes->fit.translation)
            throw std::runtime_error("exact fit unexpectedly deferred or retained previous geometry job");
        // Verify that applying icpRes->fit to the 90-deg rotated ground cloud reproduces exactRes->fit on unrotated ground!
        double maxDiffMm = 0.0;
        for (std::size_t i = 0; i < groundVerts.size(); ++i) {
            const auto& g0 = groundVerts[i];
            const auto& g90 = groundRot90[i];
            const auto applyFit = [](const SuitProtocol::HelmetModelFit& f, const std::array<float, 3>& v) {
                return std::array<double, 3>{
                    f.rotation[0] * v[0] + f.rotation[1] * v[1] + f.rotation[2] * v[2] + f.translation[0],
                    f.rotation[3] * v[0] + f.rotation[4] * v[1] + f.rotation[5] * v[2] + f.translation[1],
                    f.rotation[6] * v[0] + f.rotation[7] * v[1] + f.rotation[8] * v[2] + f.translation[2]
                };
            };
            const auto p0 = applyFit(exactRes->fit, g0);
            const auto p90 = applyFit(icpRes->fit, g90);
            const double d = std::sqrt((p0[0] - p90[0]) * (p0[0] - p90[0]) + (p0[1] - p90[1]) * (p0[1] - p90[1]) +
                                       (p0[2] - p90[2]) * (p0[2] - p90[2])) * 1000.0;
            maxDiffMm = std::max(maxDiffMm, d);
        }
        if (maxDiffMm > 1.0)
            throw std::runtime_error("runtime ICP pose disagreed with exact fit by " + std::to_string(maxDiffMm) + " mm");

        // Case C: Unrelated geometry must be rejected cleanly (no hallucinated fit).
        const std::vector<std::string> badWorn{ "clothes/test/cap.nif" };
        if (SolveRuntimeHelmetFit(std::span{ &groundPart, 1 }, badWorn, loader).has_value())
            throw std::runtime_error("runtime fitter accepted unrelated cap geometry");

        // Case C2: Skinned ground-model guard (NIF skin reference or external .mesh with weightsPerVertex > 0).
        {
            if (Detail::MeshHasSkinWeights(junk) || Detail::MeshHasSkinWeights(fixture(groundPart.lod0MeshPath)) ||
                !Detail::MeshHasSkinWeights(fixture("geometries/test/boba_worn.mesh")))
                throw std::runtime_error("MeshHasSkinWeights misclassified test mesh headers");

            bool skinned = true;
            const auto cleanVerts = LoadGroundPartVertices(std::span{ &groundPart, 1 }, loader, &skinned);
            if (cleanVerts.empty() || skinned || HasSkinnedGroundGeometry(std::span{ &groundPart, 1 }, loader))
                throw std::runtime_error("unskinned ground mesh was falsely flagged as skinned");

            // Unskinned BSGeometry (skin=-1) pointing directly at a skinned worn .mesh (mirrors 4-Eyes hat_go.nif).
            auto skinnedMeshPart = groundPart;
            skinnedMeshPart.lod0MeshPath = "geometries/test/boba_worn.mesh";
            if (!HasSkinnedGroundGeometry(std::span{ &skinnedMeshPart, 1 }, loader))
                throw std::runtime_error("ground part referencing skinned .mesh was not detected");
            skinned = false;
            const auto rejectedSingle = LoadGroundPartVertices(std::span{ &skinnedMeshPart, 1 }, loader, &skinned);
            if (!rejectedSingle.empty() || !skinned)
                throw std::runtime_error("LoadGroundPartVertices failed to reject skinned ground .mesh");
            if (SolveRuntimeHelmetFit(std::span{ &skinnedMeshPart, 1 }, fixture.multiWorn, loader).has_value())
                throw std::runtime_error("runtime fitter accepted ground part referencing skinned .mesh");

            // Mixed multipart ground NIF (unskinned part 0 + skinned part 1) must reject the whole model.
            const std::array mixedSkinned{ groundPart, skinnedMeshPart };
            skinned = false;
            const auto rejectedMixed = LoadGroundPartVertices(mixedSkinned, loader, &skinned);
            if (!rejectedMixed.empty() || !skinned || !HasSkinnedGroundGeometry(mixedSkinned, loader))
                throw std::runtime_error("multipart ground NIF with one skinned .mesh was not rejected");

            // Over-budget declared vertex count must not bypass skinned-mesh detection when requested.
            auto overBudgetSkinned = skinnedMeshPart;
            overBudgetSkinned.lod0Vertices = Detail::kMaxFitVertices + 1;
            skinned = false;
            const auto rejectedOverBudget = LoadGroundPartVertices(std::span{ &overBudgetSkinned, 1 }, loader, &skinned);
            if (!rejectedOverBudget.empty() || !skinned)
                throw std::runtime_error("over-budget ground NIF bypassed skinned-mesh guard");

            // Over-budget actual vertex count on part 0 must still scan later parts for skin weights.
            auto oversizedClean = fixture(groundPart.lod0MeshPath);
            const auto halfPlusOne = Detail::kMaxFitVertices / 2 + 1;
            std::memcpy(oversizedClean.data() + 16, &halfPlusOne, sizeof(halfPlusOne));
            oversizedClean.resize(20 + std::size_t(halfPlusOne) * 6);
            auto secondClean = groundPart;
            secondClean.lod0MeshPath = "geometries/test/oversized_clean.mesh";
            const std::array actualOverBudget{ secondClean, secondClean, skinnedMeshPart };
            skinned = false;
            const auto rejectedActual = LoadGroundPartVertices(actualOverBudget, [&](const std::string& p) {
                return p == "geometries/test/oversized_clean.mesh" ? oversizedClean : fixture(p);
            }, &skinned);
            if (!rejectedActual.empty() || !skinned)
                throw std::runtime_error("actual over-budget part bypassed skinned check on subsequent part");

            // NIF-level BSSkin::Instance reference on a ground NIF must be flagged by ParseGroundNifGeometry.
            const auto parsedSkinnedNif = ParseGroundNifGeometry(fixture("meshes/clothes/test/boba.nif"));
            if (parsedSkinnedNif.empty() || !parsedSkinnedNif[0].hasSkin || !HasSkinnedGroundGeometry(parsedSkinnedNif, {}))
                throw std::runtime_error("ParseGroundNifGeometry did not flag BSGeometry skin reference");
            skinned = false;
            const auto rejectedNifSkin = LoadGroundPartVertices(parsedSkinnedNif, {}, &skinned);
            if (!rejectedNifSkin.empty() || !skinned)
                throw std::runtime_error("LoadGroundPartVertices did not reject NIF-level skin reference");
        }

        // Case D: Protruding rangefinder stalk must not bias shell center/height, and
        // short/jawline-cut fitted helmet must compute downward waist-hold seating.
        const auto rawProfile = MeasureHelmetProfileFromParts(std::span{ &groundPart, 1 }, nullptr, loader);
        if (!rawProfile || !rawProfile->fromMesh)
            throw std::runtime_error("failed to measure Boba-like mesh profile");
        // Dome spans Z in [0.02, 0.26] (center 0.14); rangefinder reaches Z = 0.3155.
        if (std::abs(rawProfile->center[2] - 0.14) > 0.008 || rawProfile->halfHeightZ > 0.130)
            throw std::runtime_error("protruding rangefinder stalk biased shell center/height");

        const auto fittedProfile = MeasureHelmetProfileFromParts(std::span{ &groundPart, 1 }, &exactRes->fit, loader);
        if (!fittedProfile || !fittedProfile->fromMesh || !fittedProfile->hasWaistCradle || !fittedProfile->hasWaistBack)
            throw std::runtime_error("fitted Boba-like helmet missing waist cradle/back measurements");
        const auto waistPose = EstimateWaistHoldPose(*fittedProfile);
        if (!waistPose || waistPose->pitchRad >= -0.10F || waistPose->pitchRad < -0.40F ||
            waistPose->translation[1] <= 0.002F || waistPose->translation[2] > 0.0F)
            throw std::runtime_error("fitted Boba-like helmet did not produce expected forward pitch + tuck");

        // Normal-height and AABB-only profiles must produce no waist-hold tuck.
        const HelmetProfile normalCradle{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, true, true, 0.008, true, 0.008, true };
        if (EstimateWaistHoldPose(normalCradle).has_value())
            throw std::runtime_error("normal-height helmet unexpectedly triggered waist-hold tuck");
        const HelmetProfile aabbOnly{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, false, false, 0.045, true, 0.005, true };
        if (EstimateWaistHoldPose(aabbOnly).has_value())
            throw std::runtime_error("AABB-only helmet unexpectedly triggered waist-hold tuck");
        // Flat high-bottom helmet (no backward slope) -> pure Z downward clamping at -45 mm.
        const HelmetProfile extremeFlat{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, true, true, 0.090, true, 0.090, true };
        const auto clampedPose = EstimateWaistHoldPose(extremeFlat);
        if (!clampedPose || std::abs(clampedPose->pitchRad) > 1e-5F || std::abs(clampedPose->translation[2] + 0.045F) > 1e-5F)
            throw std::runtime_error("extreme flat waist-hold seating did not clamp cleanly to -45 mm");

        // ApplyWaistHoldCarrierPose must right-multiply column-major 4x4 matrix by [Rx(w*pitch), t]
        // preserving orthonormality and keeping the pivot point fixed when translation == 0.
        std::array<float, 16> rotMat{
            1, 0, 0, 0,
            0, 0, 1, 0,
            0, -1, 0, 0,
            0.1F, 0.2F, 0.3F, 1
        };
        const auto unchangedMat = rotMat;
        const WaistHoldPose testPose{ -0.4F, { 0.0F, 0.02F, 0.14F }, { 0.0F, 0.0F, -0.04F } };
        ApplyWaistHoldCarrierPose(rotMat.data(), testPose, 0.0F);
        if (rotMat != unchangedMat)
            throw std::runtime_error("zero-weight waist pose mutated carrier matrix");
        // Pure pivot check (translation = 0): pivot in world space must stay invariant!
        auto pivotMat = unchangedMat;
        const WaistHoldPose purePitch{ -0.5F, { 0.0F, 0.02F, 0.14F }, { 0.0F, 0.0F, 0.0F } };
        auto mulPt = [](const std::array<float, 16>& m, const std::array<float, 3>& p) {
            return std::array<float, 3>{
                m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12],
                m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
                m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]
            };
        };
        const auto pivBefore = mulPt(pivotMat, purePitch.pivot);
        ApplyWaistHoldCarrierPose(pivotMat.data(), purePitch, 1.0F);
        const auto pivAfter = mulPt(pivotMat, purePitch.pivot);
        for (int k = 0; k < 3; ++k)
            if (std::abs(pivBefore[k] - pivAfter[k]) > 1e-5F)
                throw std::runtime_error("waist carrier pitch moved the pivot point");
        // Check column unit norms and orthogonality after pitch.
        for (int c = 0; c < 3; ++c) {
            const float n = pivotMat[c * 4] * pivotMat[c * 4] + pivotMat[c * 4 + 1] * pivotMat[c * 4 + 1] + pivotMat[c * 4 + 2] * pivotMat[c * 4 + 2];
            if (std::abs(n - 1.0F) > 1e-5F)
                throw std::runtime_error("waist carrier pitch broke rotation unit length");
        }
        const float dot12 = pivotMat[4] * pivotMat[8] + pivotMat[5] * pivotMat[9] + pivotMat[6] * pivotMat[10];
        if (std::abs(dot12) > 1e-5F)
            throw std::runtime_error("waist carrier pitch broke rotation orthogonality");
        // Pure translation check at pitch = 0: col2 * (-0.02) = (0, -1, 0) * (-0.02) = (0, +0.02, 0).
        auto transMat = unchangedMat;
        ApplyWaistHoldCarrierPose(transMat.data(), { 0.0F, {}, { 0.0F, 0.0F, -0.04F } }, 0.5F);
        if (std::abs(transMat[12] - 0.1F) > 1e-5F || std::abs(transMat[13] - 0.22F) > 1e-5F || std::abs(transMat[14] - 0.3F) > 1e-5F)
            throw std::runtime_error("waist carrier right-multiplication computed wrong translation");
    }

    void CheckWideBrim(const Json& library)
    {
        auto appendU32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto appendF32 = [](std::vector<std::uint8_t>& b, float v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto buildMesh = [&](const std::vector<std::array<float, 3>>& verts) {
            std::vector<std::uint8_t> out;
            appendU32(out, 2U);
            appendU32(out, 0U);
            const float maxBorder = 1.0F;
            appendF32(out, maxBorder);
            appendU32(out, 0U);
            appendU32(out, static_cast<std::uint32_t>(verts.size()));
            for (const auto& v : verts) {
                for (float c : v) {
                    const auto q = static_cast<std::int16_t>(std::lround(std::clamp(c / maxBorder, -1.0F, 1.0F) * 32767.0F));
                    const auto off = out.size(); out.resize(off + 2); std::memcpy(out.data() + off, &q, 2);
                }
            }
            return out;
        };

        // Synthetic wide-brimmed hat with dense hanging lower facemask (mirrors 4-Eyes):
        // mask drops to Z=-0.06m (pulling bbox centerZ down to ~0.105m), tilted 456mm brim
        // at Z = 0.168 + 0.36*Y, narrow 160mm crown above.
        std::vector<std::array<float, 3>> brimHatVerts;
        for (int iz = 0; iz <= 24; ++iz) {
            const double z = -0.06 + 0.26 * (double(iz) / 24.0);
            for (int ia = 0; ia < 40; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 40.0);
                brimHatVerts.push_back({ float(0.085 * std::cos(ang)), float(0.095 * std::sin(ang)), float(z) });
            }
        }
        for (int iz = 0; iz <= 10; ++iz) {
            const double z = 0.18 + 0.095 * (double(iz) / 10.0);
            for (int ia = 0; ia < 24; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 24.0);
                brimHatVerts.push_back({ float(0.078 * std::cos(ang)), float(0.090 * std::sin(ang)), float(z) });
            }
        }
        for (int ir = 0; ir < 5; ++ir) {
            const double r = 0.10 + 0.128 * (double(ir) / 4.0);
            for (int ia = 0; ia < 32; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 32.0);
                const double x = r * std::cos(ang);
                const double y = r * std::sin(ang);
                const double z = 0.168 + 0.36 * y;
                brimHatVerts.push_back({ float(x), float(y), float(z) });
            }
        }

        // Negative control: wide boxy 330mm dome helmet (no narrow crown step-in).
        std::vector<std::array<float, 3>> wideBoxVerts;
        for (int iz = 0; iz <= 20; ++iz) {
            const double z = 0.02 + 0.25 * (double(iz) / 20.0);
            const double r = 0.165 * std::sqrt(std::max(0.10, 1.0 - std::pow((z - 0.13) / 0.16, 2.0)));
            for (int ia = 0; ia < 32; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 32.0);
                wideBoxVerts.push_back({ float(r * std::cos(ang)), float(r * 1.08 * std::sin(ang)), float(z) });
            }
        }

        std::unordered_map<std::string, std::vector<std::uint8_t>> vfs;
        vfs["geometries/test/brim_hat.mesh"] = buildMesh(brimHatVerts);
        vfs["geometries/test/wide_box.mesh"] = buildMesh(wideBoxVerts);
        auto loader = [&](const std::string& p) {
            const auto it = vfs.find(p);
            return it != vfs.end() ? it->second : std::vector<std::uint8_t>{};
        };

        const GroundGeometryPart brimPart{ .hasBounds = true, .boundHalfExtents = { 0.23F, 0.23F, 0.17F }, .lod0Vertices = static_cast<std::uint32_t>(brimHatVerts.size()), .lod0MeshPath = "geometries/test/brim_hat.mesh" };
        const auto brimProf = MeasureHelmetProfileFromParts(std::span{ &brimPart, 1 }, nullptr, loader);
        if (!brimProf || !brimProf->fromMesh || !brimProf->hasWideBrim || brimProf->hasShiftedZ)
            throw std::runtime_error("wide-brimmed hat with lower mask was not detected cleanly");
        if (brimProf->brimLeftX > -0.215 || brimProf->brimRightX < 0.215 || std::abs(brimProf->brimSideZ - 0.168) > 0.012)
            throw std::runtime_error("wide-brimmed hat measured wrong brim width or side Z");

        const auto brimEdit = EstimateParametricAdjustment(*brimProf);
        if (!brimEdit.wideBrim || brimEdit.hands[0][2] > -90.0 || brimEdit.hands[1][2] > -90.0 ||
            brimEdit.hands[0][4] >= -10.0 || brimEdit.hands[1][4] >= -10.0 ||
            brimEdit.hands[0][6] <= 10.0 || brimEdit.hands[1][6] <= 10.0)
            throw std::runtime_error("wide-brim parametric adjustment did not generate expected brim-pinch grip");
        const auto rtEdit = ReadAdjustment(WriteAdjustment(brimEdit));
        if (!rtEdit.wideBrim || rtEdit.hands != brimEdit.hands)
            throw std::runtime_error("wide-brim adjustment failed JSON round-trip");

        for (bool female : { false, true }) {
            auto motion = Prepare(library, "constellation-v1", brimEdit, female);
            if (!motion->visorReach.empty() || !motion->visorReachFirstPersonDeltas.empty())
                throw std::runtime_error("wide-brim grip failed to suppress constellation visorReach");
            CheckVisorReach(*motion, false);
            CheckEquip(*motion);
            CheckRemovalLock(*motion, "wide-brim");
            // Heller left hand must stay active past F85 to clear the brim during right-hand collar latch,
            // while right hand releases by F85 (before F89 collar offset).
            const auto& heller = motion->equip[static_cast<size_t>(EquipClip::Heller)];
            if (!heller.at(85).active[0] || heller.at(85).active[1] || !heller.at(95).active[0] || heller.at(114).active[0])
                throw std::runtime_error("wide-brim Heller left-hand clearance window invalid");
            // Lin release must stay active slightly past F82.
            const auto& lin = motion->equip[static_cast<size_t>(EquipClip::Lin)];
            if (!lin.at(83).active[0] || !lin.at(83).active[1] || lin.at(86).active[0])
                throw std::runtime_error("wide-brim Lin release clearance window invalid");

            // First-person wide-brim continuity check across every frame boundary.
            auto make1P = []() {
                std::array<std::array<float, 16>, kFirstPersonBones> mats{};
                mats[0] = IdentityAt(-0.15F, 0.0F, 0.0F);
                mats[1] = IdentityAt(0.15F, 0.0F, 0.0F);
                mats[2] = IdentityAt(-0.04F, 0.0F, 0.0F);
                mats[3] = IdentityAt(0.0F, 0.20F, -0.18F);
                mats[4] = IdentityAt(0.0F, 0.14F, 0.21F);
                mats[5] = IdentityAt(0.04F, 0.0F, 0.0F);
                mats[6] = IdentityAt(0.0F, 0.20F, -0.18F);
                mats[7] = IdentityAt(0.0F, 0.14F, 0.21F);
                for (size_t j = 8; j < 28; ++j) mats[j] = IdentityAt(0.0F, 0.03F, 0.0F);
                mats[28] = IdentityAt(-0.19F, -0.02F, 0.03F);
                return mats;
            };
            for (bool equip : { false, true }) {
                const int nFrames = equip ? kFirstPersonEquipFrames : kFirstPersonRemoveFrames;
                for (int f = 1; f < nFrames; ++f) {
                    auto mA = make1P(), mB = mA;
                    std::array<float*, kFirstPersonBones> pA{}, pB{};
                    for (size_t k = 0; k < kFirstPersonBones; ++k) { pA[k] = mA[k].data(); pB[k] = mB[k].data(); }
                    motion->ApplyFirstPerson((float(f) - 0.0001F) / 30.0F, equip, pA.data(), kFirstPersonBones);
                    motion->ApplyFirstPerson((float(f) + 0.0001F) / 30.0F, equip, pB.data(), kFirstPersonBones);
                    for (size_t k = 2; k < kFirstPersonBones; ++k) {
                        double tr = 0.0;
                        for (int r = 0; r < 3; ++r)
                            for (int c = 0; c < 3; ++c) tr += double(mA[k][c * 4 + r]) * double(mB[k][c * 4 + r]);
                        const double deg = std::acos(std::clamp((tr - 1.0) * 0.5, -1.0, 1.0)) * 180.0 / 3.14159265358979323846;
                        if (!std::isfinite(deg) || deg > 0.25)
                            throw std::runtime_error("wide-brim 1P continuity jump across frame " + std::to_string(f));
                    }
                }
            }
        }

        // Verify wide-brim hip clearance exceeds normal 45 mm cap and waist-hold skips destabilizing tilt.
        const auto brimHip = EstimateHipClearanceOffset(*brimProf);
        if (!brimHip) throw std::runtime_error("wide-brim hat missing hip clearance offset");
        const double hipLen = std::sqrt(double((*brimHip)[0]) * (*brimHip)[0] + double((*brimHip)[1]) * (*brimHip)[1] +
                                        double((*brimHip)[2]) * (*brimHip)[2]);
        if (hipLen <= 0.046 || hipLen > 0.096)
            throw std::runtime_error("wide-brim hip clearance offset outside expected 46..95 mm range");

        if (EstimateWaistHoldPose(*brimProf).has_value() || brimProf->waistInset != 0.0F)
            throw std::runtime_error("wide-brim waist-hold pose should remain neutral");

        // Helmet with wide upper side ear-flaps (mirrors Kellic): flaps stick out in +/-X high on
        // the crown without intruding toward the hip, so hip clearance must stay zero.
        std::vector<std::array<float, 3>> earFlapVerts;
        for (int iz = 0; iz <= 20; ++iz) {
            const double z = 0.04 + 0.22 * (double(iz) / 20.0);
            const double r = 0.105 * std::sqrt(std::max(0.15, 1.0 - std::pow((z - 0.14) / 0.14, 2.0)));
            for (int ia = 0; ia < 32; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 32.0);
                earFlapVerts.push_back({ float(r * std::cos(ang)), float(r * 1.15 * std::sin(ang)), float(z) });
            }
        }
        for (int side : { -1, 1 }) {
            for (int ix = 0; ix <= 4; ++ix) {
                const double x = double(side) * (0.145 + 0.070 * (double(ix) / 4.0));
                for (int iy = 0; iy <= 6; ++iy) {
                    const double y = -0.060 + 0.100 * (double(iy) / 6.0);
                    for (int iz = 0; iz <= 3; ++iz) {
                        const double z = 0.150 + 0.060 * (double(iz) / 3.0);
                        earFlapVerts.push_back({ float(x), float(y), float(z) });
                    }
                }
            }
        }
        vfs["geometries/test/ear_flap.mesh"] = buildMesh(earFlapVerts);
        const GroundGeometryPart earFlapPart{ .hasBounds = true, .boundHalfExtents = { 0.215F, 0.15F, 0.115F }, .lod0Vertices = static_cast<std::uint32_t>(earFlapVerts.size()), .lod0MeshPath = "geometries/test/ear_flap.mesh" };
        const auto earFlapProf = MeasureHelmetProfileFromParts(std::span{ &earFlapPart, 1 }, nullptr, loader);
        if (!earFlapProf || !earFlapProf->fromMesh || !earFlapProf->hasHipBodyProj)
            throw std::runtime_error("ear-flap helmet failed mesh profile measurement");
        if (EstimateHipClearanceOffset(*earFlapProf).has_value())
            throw std::runtime_error("helmet with wide upper side ear-flaps should not float off the hip");

        // Negative control: wide boxy helmet must NOT trigger wide-brim mode or >45 mm hip offset.
        const GroundGeometryPart boxPart{ .hasBounds = true, .boundHalfExtents = { 0.17F, 0.18F, 0.13F }, .lod0Vertices = static_cast<std::uint32_t>(wideBoxVerts.size()), .lod0MeshPath = "geometries/test/wide_box.mesh" };
        const auto boxProf = MeasureHelmetProfileFromParts(std::span{ &boxPart, 1 }, nullptr, loader);
        if (!boxProf || !boxProf->fromMesh || boxProf->hasWideBrim)
            throw std::runtime_error("wide boxy helmet falsely triggered wide-brim detection");
        const auto boxHip = EstimateHipClearanceOffset(*boxProf);
        if (!boxHip) throw std::runtime_error("wide boxy helmet missing hip clearance");
        const double boxHipLen = std::sqrt(double((*boxHip)[0]) * (*boxHip)[0] + double((*boxHip)[1]) * (*boxHip)[1] +
                                           double((*boxHip)[2]) * (*boxHip)[2]);
        if (boxHipLen > 0.046)
            throw std::runtime_error("wide boxy helmet exceeded normal 45 mm hip clearance cap");

        // Cached vertex API matches streaming API with zero extra loads.
        const auto cachedVerts = LoadGroundPartVertices(std::span{ &brimPart, 1 }, loader);
        const auto cachedBrimProf = MeasureHelmetProfileFromVertices(std::span{ &brimPart, 1 }, cachedVerts, nullptr);
        if (!cachedBrimProf || !cachedBrimProf->hasWideBrim ||
            std::abs(cachedBrimProf->brimLeftX - brimProf->brimLeftX) > 1e-6 ||
            std::abs(cachedBrimProf->brimRightX - brimProf->brimRightX) > 1e-6)
            throw std::runtime_error("MeasureHelmetProfileFromVertices diverged from streaming measurement");

        // Partial-mesh NIF (tiny external lamp on one side + inline main helmet AABB) must
        // fall back to AABB bounds rather than returning nullopt.
        std::vector<std::array<float, 3>> lampVerts;
        for (int i = 0; i < 80; ++i) lampVerts.push_back({ 0.12F + 0.0002F * float(i), 0.05F, 0.20F });
        vfs["geometries/test/lamp.mesh"] = buildMesh(lampVerts);
        const std::array<GroundGeometryPart, 2> mixedParts{
            GroundGeometryPart{ .hasBounds = true, .boundCenter = { 0.0F, 0.01F, 0.14F }, .boundHalfExtents = { 0.13F, 0.15F, 0.14F }, .lod0Vertices = 500 },
            GroundGeometryPart{ .hasBounds = true, .boundCenter = { 0.13F, 0.05F, 0.20F }, .boundHalfExtents = { 0.01F, 0.01F, 0.01F }, .lod0Vertices = 80, .lod0MeshPath = "geometries/test/lamp.mesh" }
        };
        const auto mixedProf = MeasureHelmetProfileFromParts(mixedParts, nullptr, loader);
        if (!mixedProf || mixedProf->fromMesh)
            throw std::runtime_error("partial external mesh failed to fall back cleanly to AABB bounds");

        // Shallow wide-brim hat (11 cm tall) must still qualify for auto-centering.
        const HelmetProfile shallowHat{ -0.19, 0.19, -0.11, 0.11, { 0.0, 0.0, 0.0 }, 0.19, 0.19, 0.055, true, true };
        if (!EstimateAutoCenterFit(shallowHat).has_value())
            throw std::runtime_error("shallow wide-brim hat was rejected by EstimateAutoCenterFit");

        // Wide-brim 1P remove before F49 (visorReach suppressed) must early-out without mutating slots,
        // and collinear straight-arm 1P IK must never produce NaN or drop the frame.
        {
            const auto brimMotion = Prepare(library, "constellation-v1", brimEdit);
            std::array<std::array<float, 16>, kFirstPersonBones> mats{};
            std::array<float*, kFirstPersonBones> ptrs{};
            for (size_t i = 0; i < kFirstPersonBones; ++i) {
                mats[i] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
                ptrs[i] = mats[i].data();
            }
            // Place straight collinear arms along +X on both sides.
            mats[0][12] = -0.15F; mats[1][12] = 0.15F;
            mats[2 + 0][12] = -0.10F; mats[2 + 1][12] = -0.25F; mats[2 + 2][12] = -0.25F;
            mats[2 + 3][12] = 0.10F;  mats[2 + 4][12] = 0.25F;  mats[2 + 5][12] = 0.25F;
            mats[2 + kShellBone][12] = 0.05F;
            const auto beforeEarly = mats;
            brimMotion->ApplyFirstPerson(0.1F, false, ptrs.data(), kFirstPersonBones);
            if (mats != beforeEarly)
                throw std::runtime_error("wide-brim 1P remove mutated slots before F49 without visorReach");

            // At 1.0s (route=72, carry=1.0), collinear arm must solve cleanly with finite matrices.
            brimMotion->ApplyFirstPerson(1.0F, false, ptrs.data(), kFirstPersonBones);
            for (size_t i = 0; i < kFirstPersonBones; ++i)
                for (float v : mats[i])
                    if (!std::isfinite(v)) throw std::runtime_error("1P collinear arm IK produced non-finite value");

            // 1P equip outside the carry window must leave slots untouched when equip offsets are inactive.
            for (size_t i = 0; i < kFirstPersonBones; ++i) mats[i] = IdentityAt(0.0F, 0.0F, 0.0F);
            const auto beforeEquipTail = mats;
            // route = 42 + 70 = 112 > 106 (carry = 0), src = 88 (after Lin equip finishes any offset).
            brimMotion->ApplyFirstPerson(70.0F / 30.0F, true, ptrs.data(), kFirstPersonBones);
            if (!brimMotion->equipFirstPersonDeltas.empty() &&
                brimMotion->equipFirstPersonActive.size() != brimMotion->equipFirstPersonDeltas.size())
                throw std::runtime_error("1P equipFirstPersonActive size diverged from equipFirstPersonDeltas");
            if (brimMotion->equipFirstPersonDeltas.empty() && mats != beforeEquipTail)
                throw std::runtime_error("1P equip mutated slots outside carry window with no equip offsets");
        }
    }
}
int main(int argc, char** argv)
{
    try {
        if (argc == 4 && std::string_view(argv[1]) == "--worn-shell") {
            const std::filesystem::path data(argv[2]);
            const auto load = [&](const std::string& path) {
                std::ifstream input(data / path, std::ios::binary);
                if (!input) throw std::runtime_error("missing asset " + path);
                return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input), {});
            };
            const auto parts = ParseWornNifGeometry(load(argv[3]), true);
            const auto shell = RigidHeadPieces(parts, load);
            for (const auto& shape : shell) std::cout << shape.shape << '\n';
            std::cout << shell.size() << " of " << parts.size() << " shapes selected\n";
            return shell.empty() ? 1 : 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--compile") {
            std::ifstream in(argv[2]);
            if (!in) throw std::runtime_error(std::string("failed to open ") + argv[2]);
            const auto library = Json::parse(in);
            const auto pkg = CompilePackage(library);
            std::vector<std::uint8_t> blob;
            if (!pkg.Serialize(blob)) throw std::runtime_error("failed to serialize grip library package");
            const auto check = LibraryPackage::Deserialize(blob);
            if (!check || check->outputNames != pkg.outputNames || check->labels != pkg.labels || check->matches != pkg.matches)
                throw std::runtime_error("serialized grip library package failed round-trip check");
            std::filesystem::path outPath(argv[3]);
            if (outPath.has_parent_path()) std::filesystem::create_directories(outPath.parent_path());
            std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
            if (!out.write(reinterpret_cast<const char*>(blob.data()), static_cast<std::streamsize>(blob.size())))
                throw std::runtime_error(std::string("failed to write ") + argv[3]);
            std::cout << "Compiled " << argv[2] << " -> " << argv[3] << " (" << blob.size() << " bytes, "
                      << pkg.matches.size() << " matches)\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[2]) == "--first-person") {
            std::ifstream in(argv[1]);
            const auto library = Json::parse(in);
            CheckFirstPersonLive(library);
            std::cout << "Live first-person equip and removal passed for " << library.at("presets").size()
                      << " presets on both body variants, visorReach, and a custom thumb edit\n";
            return 0;
        }
        const bool female = argc == 4 && std::string_view(argv[3]) == "--female";
        if (argc < 2 || (argc > 3 && !female)) throw std::runtime_error("usage: grip-check grip-library.json [dump.json [--female]]");
        std::ifstream input(argv[1]);
        auto library = Json::parse(input);
        CheckCarriedAlignment();
        CheckBoundsGrip(library);
        CheckWaistInset();
        CheckRuntimeHelmetFit();
        CheckWideBrim(library);
        CheckFirstPersonLive(library);
        Json dump = Json::object();
        Adjustment edits;
        edits.hands[0][2] = 2.5;
        edits.liftClearanceMm[1] = 1.5;
        edits.hands[1][6] = -4;
        auto imported = ReadAdjustment(WriteAdjustment(edits));
        if (imported.hands != edits.hands || imported.liftClearanceMm != edits.liftClearanceMm)
            throw std::runtime_error("lossy adjustment round trip");
        auto reject = [](Json j) {
            try {
                ReadAdjustment(j);
                return false;
            } catch (const std::exception&) {
                return true;
            }
        };
        if (!reject({ { "leftHand", { { "inwardMm", 1000 } } } }) ||
            !reject({ { "leftHand", { { "inwardMm", 200 } } } }) ||
            !reject({ { "leftHand", { { "liftClearanceMm", "10" } } } }) ||
            !reject({ { "wideBrim", "yes" } }) ||
            !reject({ { "rightHand", { { "invalid", 1 } } } }))
            throw std::runtime_error("accepted invalid grip");
        const auto compiled = CompileLibrary(library);
        if (!compiled.HasPreset("constellation-v1") || compiled.HasPreset("nonexistent-preset"))
            throw std::runtime_error("CompiledLibrary HasPreset check failed");
        for (const auto& [name, preset] : library.at("presets").items()) {
            auto motion = compiled.Prepare(name, {}, female);
            if (name == "constellation-v1") {
                const auto fromJson = Prepare(library, name, {}, female);
                if (fromJson->frames.size() != motion->frames.size() ||
                    fromJson->frames[13][2].rotation != motion->frames[13][2].rotation ||
                    fromJson->equip[0][55].arms[2] != motion->equip[0][55].arms[2])
                    throw std::runtime_error("CompiledLibrary Prepare diverged from JSON Prepare");
            }
            CheckVisorReach(*motion, preset.contains("visorReach"));
            CheckEquip(*motion);
            CheckRemovalLock(*motion, name);
            for (const auto& frame : motion->frames)
                for (const auto& joint : frame) {
                    double norm = 0;
                    for (auto c : joint.rotation) norm += c * c;
                    if (!std::isfinite(norm) || std::abs(norm - 1) > 1.e-8) throw std::runtime_error("invalid rotation in " + name);
                    for (auto c : joint.position)
                        if (!std::isfinite(c)) throw std::runtime_error("invalid position in " + name);
                }
            if (argc >= 3)
                for (const auto& frame : motion->frames) {
                    Json f = Json::array();
                    for (const auto& sample : frame) f.push_back({ sample.rotation, sample.position });
                    dump[name].push_back(std::move(f));
                }
        }
        auto original = Prepare(library, "constellation-v1", {});
        auto edited = Prepare(library, "constellation-v1", edits);
        if (original->frames.at(13)[2].rotation == edited->frames.at(13)[2].rotation)
            throw std::runtime_error("left wrist adjustment had no effect");
        if (original->equip[0].at(55).arms[2] == edited->equip[0].at(55).arms[2])
            throw std::runtime_error("left wrist adjustment did not reach Lin equip");
        if (original->equip[1].at(55).arms[2] == edited->equip[1].at(55).arms[2])
            throw std::runtime_error("left wrist adjustment did not reach Heller equip");
        if (original->crownFingers == edited->crownFingers)
            throw std::runtime_error("finger adjustment did not reach crown fingers");
        if (argc >= 3) {
            std::ofstream out(argv[2]);
            out << dump.dump();
            if (!out) throw std::runtime_error("could not write pose dump");
        }
        std::cout << "Checked equip and removal for " << library.at("presets").size() << " grip presets, limits and author adjustments\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
