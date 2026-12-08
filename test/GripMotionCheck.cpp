#include "Core/GripMotion.h"
#include "Core/CarriedAlignment.h"
#include "Core/HelmetBoundsGrip.h"
#include <cmath>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <iostream>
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
                matrices[0] = IdentityAt(-0.024F, 0.005F, 0.150F);
                matrices[1] = IdentityAt(0.024F, 0.005F, 0.150F);
                for (size_t j = kArmBones; j < kShellBone; ++j)
                    matrices[2 + j][0] = matrices[2 + j][5] = matrices[2 + j][10] = matrices[2 + j][15] = 1.f;
                motion.ApplyEquip(family, (float(f) + .5f) / 30, slots.data(), kEquipBones);
                for (size_t s = 0; s < 2; ++s) {
                    const auto& clav = matrices[s];
                    const double c0 = double(clav[0]) * clav[0] + double(clav[1]) * clav[1] + double(clav[2]) * clav[2];
                    if (!std::isfinite(c0) || std::abs(c0 - 1.0) > 1.e-5 ||
                        std::abs(clav[12] - (s ? 0.024F : -0.024F)) > 1.e-6F || std::abs(clav[13] - 0.005F) > 1.e-6F ||
                        std::abs(clav[14] - 0.150F) > 1.e-6F)
                        throw std::runtime_error("invalid equip clavicle transform");
                    const bool expectShrug = family == EquipClip::Lin && f >= 24 && f < 71;
                    const bool rotated = std::abs(clav[0] - 1.0F) > 1.e-5F || std::abs(clav[5] - 1.0F) > 1.e-5F ||
                                         std::abs(clav[10] - 1.0F) > 1.e-5F;
                    if (expectShrug && f >= 42 && f <= 59 && !rotated)
                        throw std::runtime_error("missing apex clavicle shrug on Lin equip");
                    if (!expectShrug && rotated)
                        throw std::runtime_error("unexpected clavicle shrug outside Lin apex window");
                    const bool active = poses[f].active[s] || poses[f + 1].active[s];
                    for (size_t j = s * 3; j < s * 3 + 3; ++j) {
                        const auto& m = matrices[2 + j];
                        const double norm = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
                        if (!std::isfinite(norm) || std::abs(norm - double(active)) > 1.e-5 || m[12] || m[13] || m[14])
                            throw std::runtime_error("invalid equip arm rotation");
                    }
                }
                const bool rightActive = poses[f].active[1] || poses[f + 1].active[1];
                const auto& carrier = matrices[2 + kShellBone];
                const double cnorm = double(carrier[0]) * carrier[0] + double(carrier[1]) * carrier[1] + double(carrier[2]) * carrier[2];
                if (!std::isfinite(cnorm) || std::abs(cnorm - double(rightActive)) > 1.e-5 ||
                    !std::isfinite(carrier[12]) || !std::isfinite(carrier[13]) || !std::isfinite(carrier[14]))
                    throw std::runtime_error("invalid equip carrier transform");
                for (size_t j = kArmBones; j < kShellBone; ++j) {
                    const auto& m = matrices[2 + j];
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
        }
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
