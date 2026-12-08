#include "Core/GripMotion.h"
#include "Core/CarriedAlignment.h"
#include "Core/HelmetBoundsGrip.h"
#include "Core/RuntimeHelmetFit.h"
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
    std::array<float, 16> IdentityAt(float x, float y, float z)
    {
        std::array<float, 16> m{};
        m[0] = m[5] = m[10] = m[15] = 1.0F;
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    }
    void CheckFirstPersonLive(const Json& library)
    {
        // Synthetic reachable two-arm 1P hierarchy in C_Chest space:
        // L/R clavicles, upper arms (27 cm), forearms (25 cm), wrists, 20 fingers, and carried shell ~32 cm ahead.
        auto makeBasePose = [](double t) {
            std::array<std::array<float, 16>, kFirstPersonBones> mats{};
            mats[0] = IdentityAt(-0.15F, 0.0F, 0.0F);
            mats[1] = IdentityAt(0.15F, 0.0F, 0.0F);
            // Left arm chain (bent elbow so shoulder->wrist ~ 0.34 m < 0.52 m reach)
            mats[2] = IdentityAt(-0.04F, 0.0F, 0.0F);
            mats[3] = IdentityAt(0.0F, 0.20F, -0.18F);
            mats[4] = IdentityAt(0.0F, 0.14F, 0.21F);
            // Right arm chain
            mats[5] = IdentityAt(0.04F, 0.0F, 0.0F);
            mats[6] = IdentityAt(0.0F, 0.20F, -0.18F);
            mats[7] = IdentityAt(0.0F, 0.14F, 0.21F);
            // 20 fingers
            for (size_t j = 8; j < 28; ++j) mats[j] = IdentityAt(0.0F, 0.03F, 0.0F);
            // R_AnimObject1 (carried helmet moves smoothly along reachable arc in front of chest)
            mats[28] = IdentityAt(-0.19F, float(-0.02 + 0.03 * std::sin(t)), float(0.03 * std::cos(t)));
            return mats;
        };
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
                        auto mats = makeBasePose(double(f) * 0.05);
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
                    auto untouched = makeBasePose(0.0);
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
            auto mStd = makeBasePose(1.0), mEdit = makeBasePose(1.0);
            std::array<float*, kFirstPersonBones> pStd{}, pEdit{};
            for (size_t k = 0; k < kFirstPersonBones; ++k) { pStd[k] = mStd[k].data(); pEdit[k] = mEdit[k].data(); }
            standard->ApplyFirstPerson(sampleSec, equip, pStd.data(), kFirstPersonBones);
            changed->ApplyFirstPerson(sampleSec, equip, pEdit.data(), kFirstPersonBones);
            if (mStd[8] == mEdit[8]) throw std::runtime_error("1P live thumb edit lost");
        }
        // Pre-F49 visorReach must affect 1P arm rotations on presets that author visorReach.
        auto reachMotion = Prepare(library, "constellation-v1", {});
        if (reachMotion->visorReachFirstPersonDeltas.empty()) throw std::runtime_error("missing 1P visorReach deltas");
        auto before = makeBasePose(0.0), after = before;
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
                        auto mA = makeBasePose(0.0), mB = mA;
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
            if (EstimateWaistHoldOffset(*meshProfile).has_value())
                throw std::runtime_error("Constellation should not trigger waist-hold seating");
            const auto aabbProfile = MeasureBoundsFromParts(parts, nullptr);
            if (!aabbProfile || aabbProfile->fromMesh)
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

    void CheckRuntimeHelmetFit()
    {
        // Corrupt inputs must fail cleanly.
        const std::vector<std::uint8_t> junk{ 1, 2, 3, 4, 5, 6, 7, 8 };
        if (!ParseWornNifGeometry(junk).empty() || ReadSkinnedMeshBone(junk, 0).has_value())
            throw std::runtime_error("runtime helmet fit accepted corrupt binary data");

        auto appendU8 = [](std::vector<std::uint8_t>& b, std::uint8_t v) { b.push_back(v); };
        auto appendU16 = [](std::vector<std::uint8_t>& b, std::uint16_t v) {
            const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
        };
        auto appendU32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto appendI32 = [](std::vector<std::uint8_t>& b, std::int32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto appendF32 = [](std::vector<std::uint8_t>& b, float v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto appendStr32 = [&](std::vector<std::uint8_t>& b, std::string_view s) {
            appendU32(b, static_cast<std::uint32_t>(s.size()));
            b.insert(b.end(), s.begin(), s.end());
        };

        auto buildMesh = [&](const std::vector<std::array<float, 3>>& verts, bool skinned, std::uint16_t boneIdx = 0) {
            std::vector<std::uint8_t> out;
            appendU32(out, 2U); // version
            appendU32(out, 0U); // numIndices
            const float maxBorder = 1.0F;
            appendF32(out, maxBorder);
            appendU32(out, skinned ? 1U : 0U);
            appendU32(out, static_cast<std::uint32_t>(verts.size()));
            for (const auto& v : verts) {
                for (float c : v) {
                    const auto q = static_cast<std::int16_t>(std::lround(std::clamp(c / maxBorder, -1.0F, 1.0F) * 32767.0F));
                    const auto off = out.size(); out.resize(off + 2); std::memcpy(out.data() + off, &q, 2);
                }
            }
            if (skinned) {
                for (int a = 0; a < 5; ++a) appendU32(out, 0U); // uv1, uv2, colors, normals, tangents
                appendU32(out, static_cast<std::uint32_t>(verts.size()));
                for (std::size_t i = 0; i < verts.size(); ++i) {
                    appendU16(out, boneIdx);
                    appendU16(out, 65535U);
                }
            }
            return out;
        };

        auto buildNif = [&](const std::vector<std::string>& types,
                            const std::vector<std::uint16_t>& typeIds,
                            const std::vector<std::vector<std::uint8_t>>& blocks,
                            const std::vector<std::string>& strings) {
            std::vector<std::uint8_t> out;
            constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
            out.insert(out.end(), kMagic.begin(), kMagic.end());
            appendU32(out, 0x14020007U);
            appendU8(out, 1);
            appendU32(out, 12);
            appendU32(out, static_cast<std::uint32_t>(blocks.size()));
            appendU32(out, 172);
            appendU8(out, 0);
            appendU32(out, 0);
            appendU8(out, 0);
            appendU8(out, 0);
            appendU16(out, static_cast<std::uint16_t>(types.size()));
            for (const auto& t : types) appendStr32(out, t);
            for (const auto tid : typeIds) appendU16(out, tid);
            for (const auto& blk : blocks) appendU32(out, static_cast<std::uint32_t>(blk.size()));
            appendU32(out, static_cast<std::uint32_t>(strings.size()));
            appendU32(out, 64);
            for (const auto& s : strings) appendStr32(out, s);
            appendU32(out, 0); // groupCount
            for (const auto& blk : blocks) out.insert(out.end(), blk.begin(), blk.end());
            appendU32(out, 1); // rootCount
            appendU32(out, 0); // root = block 0
            return out;
        };

        auto buildWornNif = [&](std::string_view meshFactory, std::uint32_t numVerts,
                                const std::array<float, 9>& skinR, const std::array<float, 3>& skinT) {
            std::vector<std::uint8_t> root;
            appendU32(root, 0); appendU32(root, 0); appendI32(root, -1); appendU32(root, 0);
            for (int k = 0; k < 3; ++k) appendF32(root, 0.0F);
            const float eye[9]{ 1,0,0, 0,1,0, 0,0,1 };
            for (float v : eye) appendF32(root, v);
            appendF32(root, 1.0F); appendI32(root, -1);
            appendU32(root, 1); appendI32(root, 1); // child = block 1 (BSGeometry)

            std::vector<std::uint8_t> geo;
            appendU32(geo, 1); appendU32(geo, 1); appendI32(geo, 2); // extra = block 2 (SkinAttach)
            appendI32(geo, -1); appendU32(geo, 0);
            for (int k = 0; k < 3; ++k) appendF32(geo, 0.0F);
            for (float v : eye) appendF32(geo, v);
            appendF32(geo, 1.0F); appendI32(geo, -1);
            for (int k = 0; k < 10; ++k) appendF32(geo, 0.0F); // sphere + aabb
            appendI32(geo, 3); appendI32(geo, -1); appendU32(geo, 0); // skin = block 3
            appendU8(geo, 1); appendU32(geo, 0); appendU32(geo, numVerts); appendU32(geo, 0x40U);
            appendStr32(geo, meshFactory);

            // Duplicate C_Head entries with bone refs = -1 (mirrors modded Boba Fett 1313 NIFs).
            std::vector<std::uint8_t> sa;
            appendU32(sa, 2); appendU32(sa, 2);
            appendStr32(sa, "C_Head");
            appendStr32(sa, "C_Head");

            std::vector<std::uint8_t> skinInst;
            appendI32(skinInst, 0); appendI32(skinInst, 4); appendU32(skinInst, 2);
            appendI32(skinInst, -1); appendI32(skinInst, -1);

            std::vector<std::uint8_t> boneData;
            appendU32(boneData, 2);
            for (int b = 0; b < 2; ++b) {
                for (int k = 0; k < 4; ++k) appendF32(boneData, 0.0F);
                for (float v : skinR) appendF32(boneData, v);
                for (int k = 0; k < 3; ++k) appendF32(boneData, b == 0 ? skinT[k] : skinT[k] + 0.15F);
                appendF32(boneData, 1.0F);
            }

            return buildNif(
                { "NiNode", "BSGeometry", "SkinAttach", "BSSkin::Instance", "BSSkin::BoneData" },
                { 0, 1, 2, 3, 4 },
                { root, geo, sa, skinInst, boneData },
                { "ExportScene", "TestHelmet:0", "SkinBMP" });
        };

        // Asymmetric helmet point cloud (dome + protruding visor + right-side rangefinder stalk).
        std::vector<std::array<float, 3>> groundVerts;
        for (int iz = 0; iz <= 14; ++iz) {
            const double z = 0.02 + 0.24 * (double(iz) / 14.0);
            const double radius = 0.125 * std::sqrt(std::max(0.05, 1.0 - std::pow((z - 0.12) / 0.16, 2.0)));
            for (int ia = 0; ia < 24; ++ia) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 24.0);
                double x = radius * std::cos(ang);
                double y = radius * 1.18 * std::sin(ang);
                if (y > 0.05 && z > 0.08 && z < 0.18) y += 0.035; // protruding front visor
                groundVerts.push_back({ float(x), float(y), float(z) });
            }
        }
        // Asymmetric right-side rangefinder pod & stalk.
        for (int k = 0; k < 40; ++k) {
            const float z = 0.14F + 0.0045F * float(k);
            groundVerts.push_back({ 0.132F, 0.015F, z });
            groundVerts.push_back({ 0.124F, 0.030F, z });
        }

        // Apply known rigid transform (ground -> worn local): -11 deg pitch around X + translation.
        const double pitch = -11.0 * 3.14159265358979323846 / 180.0;
        const double cp = std::cos(pitch), sp = std::sin(pitch);
        const std::array<double, 9> rFit{ 1, 0, 0, 0, cp, -sp, 0, sp, cp };
        const std::array<double, 3> tFit{ 0.0, -0.0153, -0.0785 };
        std::vector<std::array<float, 3>> wornVerts;
        wornVerts.reserve(groundVerts.size());
        for (const auto& p : groundVerts) {
            wornVerts.push_back({
                float(rFit[0] * p[0] + rFit[1] * p[1] + rFit[2] * p[2] + tFit[0]),
                float(rFit[3] * p[0] + rFit[4] * p[1] + rFit[5] * p[2] + tFit[1]),
                float(rFit[6] * p[0] + rFit[7] * p[1] + rFit[8] * p[2] + tFit[2])
            });
        }

        // Realistic C_Head skin matrix (same orientation convention as Starfield helmets).
        const std::array<float, 9> skinR{
            -6.5e-5F,  0.013655F,  0.999907F,
            -2.3e-5F,  0.999907F, -0.013655F,
            -1.0F,    -2.3e-5F,   -6.4e-5F
        };
        const std::array<float, 3> skinT{ 0.0F, 0.0F, 0.0F };

        const GroundGeometryPart groundPart{
            .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 },
            .translation = { 0, 0, 0 },
            .scale = 1.0F,
            .hasBounds = true,
            .boundCenter = { 0.0F, 0.02647F, 0.10415F }, // Deliberately stale donor AABB!
            .boundHalfExtents = { 0.135F, 0.175F, 0.114F },
            .lod0Vertices = static_cast<std::uint32_t>(groundVerts.size()),
            .lod0MeshPath = "geometries/test/boba_go.mesh"
        };

        std::unordered_map<std::string, std::vector<std::uint8_t>> vfs;
        vfs["geometries/test/boba_go.mesh"] = buildMesh(groundVerts, false);
        vfs["geometries/test/boba_worn.mesh"] = buildMesh(wornVerts, true, 0);
        vfs["meshes/clothes/test/boba.nif"] = buildWornNif("test\\boba_worn", static_cast<std::uint32_t>(wornVerts.size()), skinR, skinT);
        // Unrelated flightcap addon to verify multi-addon filtering.
        std::vector<std::array<float, 3>> capVerts;
        for (int i = 0; i < 150; ++i) {
            const float a = 0.04F * float(i);
            capVerts.push_back({ 0.08F * std::cos(a), 0.08F * std::sin(a), 0.02F + 0.0005F * float(i) });
        }
        vfs["geometries/test/cap.mesh"] = buildMesh(capVerts, true, 0);
        vfs["meshes/clothes/test/cap.nif"] = buildWornNif("test\\cap", static_cast<std::uint32_t>(capVerts.size()), skinR, skinT);

        auto loader = [&](const std::string& path) -> std::vector<std::uint8_t> {
            const auto it = vfs.find(path);
            return it != vfs.end() ? it->second : std::vector<std::uint8_t>{};
        };

        // Case A: Exact correspondence + multi-addon list (cap + helmet).
        const std::vector<std::string> multiWorn{ "clothes/test/cap.nif", "clothes/test/boba.nif" };
        const auto exactRes = SolveRuntimeHelmetFit(std::span{ &groundPart, 1 }, multiWorn, loader);
        if (!exactRes || !exactRes->exact || exactRes->matchedWorn != "clothes/test/boba.nif" || exactRes->residualMm > 0.2F)
            throw std::runtime_error("runtime fitter failed exact multi-addon correspondence");
        // Check recovered correction matches expected ~(+0, +18.7, +17.8) mm and ~13.52 deg pitch.
        const double exCos = std::clamp((double(exactRes->fit.rotation[0]) + exactRes->fit.rotation[4] + exactRes->fit.rotation[8] - 1.0) * 0.5, -1.0, 1.0);
        const double exDeg = std::acos(exCos) * 180.0 / 3.14159265358979323846;
        if (std::abs(exDeg - 13.52) > 0.1 || std::abs(exactRes->fit.translation[1] * 1000.0 - 18.7) > 0.5 ||
            std::abs(exactRes->fit.translation[2] * 1000.0 - 17.8) > 0.5)
            throw std::runtime_error("runtime exact fit recovered wrong Boba-like correction");

        // Case B: Shuffled, decimated worn cloud + extra ground collar + 90-degree Z-rotated ground mesh -> ICP tier.
        std::vector<std::array<float, 3>> groundRot90;
        groundRot90.reserve(groundVerts.size() + 120);
        for (const auto& p : groundVerts) groundRot90.push_back({ -p[1], p[0], p[2] }); // +90 deg around Z
        for (int i = 0; i < 120; ++i) {
            const double ang = 2.0 * 3.14159265358979323846 * (double(i) / 120.0);
            groundRot90.push_back({ float(0.11 * std::cos(ang)), float(0.11 * std::sin(ang)), -0.025F }); // ground-only collar
        }
        std::vector<std::array<float, 3>> wornShuffled;
        for (std::size_t i = 0; i < wornVerts.size(); ++i)
            if (i % 7 != 0) wornShuffled.push_back(wornVerts[i]);
        std::reverse(wornShuffled.begin(), wornShuffled.end());

        vfs["geometries/test/boba_rot_go.mesh"] = buildMesh(groundRot90, false);
        vfs["geometries/test/boba_shuf.mesh"] = buildMesh(wornShuffled, true, 0);
        vfs["meshes/clothes/test/boba_shuf.nif"] = buildWornNif("test\\boba_shuf", static_cast<std::uint32_t>(wornShuffled.size()), skinR, skinT);
        auto rotGroundPart = groundPart;
        rotGroundPart.lod0MeshPath = "geometries/test/boba_rot_go.mesh";
        rotGroundPart.lod0Vertices = static_cast<std::uint32_t>(groundRot90.size());
        const std::vector<std::string> shufWorn{ "clothes/test/boba_shuf.nif" };
        const auto icpRes = SolveRuntimeHelmetFit(std::span{ &rotGroundPart, 1 }, shufWorn, loader);
        if (!icpRes || icpRes->exact || icpRes->residualMm > 1.0F)
            throw std::runtime_error("runtime ICP failed on 90-deg rotated + shuffled + collared helmet");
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

        // Case D: Protruding rangefinder stalk must not bias shell center/height, and
        // short/jawline-cut fitted helmet must compute downward waist-hold seating.
        const auto rawProfile = MeasureHelmetProfileFromParts(std::span{ &groundPart, 1 }, nullptr, loader);
        if (!rawProfile || !rawProfile->fromMesh)
            throw std::runtime_error("failed to measure Boba-like mesh profile");
        // Dome spans Z in [0.02, 0.26] (center 0.14); rangefinder reaches Z = 0.3155.
        if (std::abs(rawProfile->center[2] - 0.14) > 0.008 || rawProfile->halfHeightZ > 0.130)
            throw std::runtime_error("protruding rangefinder stalk biased shell center/height");

        const auto fittedProfile = MeasureHelmetProfileFromParts(std::span{ &groundPart, 1 }, &exactRes->fit, loader);
        if (!fittedProfile || !fittedProfile->fromMesh || !fittedProfile->hasWaistCradle)
            throw std::runtime_error("fitted Boba-like helmet missing waist cradle measurement");
        const auto waistShift = EstimateWaistHoldOffset(*fittedProfile);
        if (!waistShift || (*waistShift)[2] > -0.025F || (*waistShift)[2] < -0.048F)
            throw std::runtime_error("fitted Boba-like helmet did not produce expected downward waist-hold seating");

        // Normal-height and AABB-only profiles must produce no waist-hold shift.
        const HelmetProfile normalCradle{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, true, true, 0.008, true };
        if (EstimateWaistHoldOffset(normalCradle).has_value())
            throw std::runtime_error("normal-height helmet unexpectedly triggered waist-hold seating");
        const HelmetProfile aabbOnly{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, false, false, 0.045, true };
        if (EstimateWaistHoldOffset(aabbOnly).has_value())
            throw std::runtime_error("AABB-only helmet unexpectedly triggered waist-hold seating");
        const HelmetProfile extremeCradle{ -0.120, 0.120, -0.106, 0.106, { 0.0, 0.009, 0.1434 }, 0.120, 0.155, 0.141, true, true, 0.090, true };
        const auto clampedShift = EstimateWaistHoldOffset(extremeCradle);
        if (!clampedShift || std::abs((*clampedShift)[2] + 0.048F) > 1e-5F)
            throw std::runtime_error("extreme waist-hold seating did not clamp to -48 mm");

        // ApplyWaistHoldCarrierOffset must right-multiply column-major 4x4 matrix by Trans(w * offset).
        // 90 deg around X: col0=(1,0,0), col1=(0,0,1), col2=(0,-1,0), trans=(0.1, 0.2, 0.3).
        std::array<float, 16> rotMat{
            1, 0, 0, 0,
            0, 0, 1, 0,
            0, -1, 0, 0,
            0.1F, 0.2F, 0.3F, 1
        };
        const auto unchangedMat = rotMat;
        ApplyWaistHoldCarrierOffset(rotMat.data(), { 0.0F, 0.0F, -0.04F }, 0.0F);
        if (rotMat != unchangedMat)
            throw std::runtime_error("zero-weight waist offset mutated carrier matrix");
        ApplyWaistHoldCarrierOffset(rotMat.data(), { 0.0F, 0.0F, -0.04F }, 0.5F);
        // col2 * (0.5 * -0.04) = (0, -1, 0) * (-0.02) = (0, +0.02, 0).
        if (std::abs(rotMat[12] - 0.1F) > 1e-5F || std::abs(rotMat[13] - 0.22F) > 1e-5F || std::abs(rotMat[14] - 0.3F) > 1e-5F)
            throw std::runtime_error("waist carrier right-multiplication computed wrong translation");
    }
}
int main(int argc, char** argv)
{
    try {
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
        CheckRuntimeHelmetFit();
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
        if (!reject({ { "leftHand", { { "inwardMm", 1000 } } } }) || !reject({ { "rightHand", { { "invalid", 1 } } } }))
            throw std::runtime_error("accepted invalid grip");
        for (const auto& [name, preset] : library.at("presets").items()) {
            auto motion = Prepare(library, name, {}, female);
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
