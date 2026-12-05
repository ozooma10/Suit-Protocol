#include "Core/GripMotion.h"
#include "Core/CarriedAlignment.h"
#include <cmath>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <iostream>
using namespace SuitProtocol::Grip;
namespace
{
    void CheckCarryContact(const std::vector<uint8_t>& af, const Json& reference, bool equip)
    {
        // With a firm grip, the shell's entire transform relative to the right wrist
        // stays fixed as the arms turn it. Check the encoded keys the game consumes.
        const auto& offsets = reference.at("keys").at(26);
        constexpr std::array<size_t, 4> widths{ 3, 4, 3, 8 };
        const auto trim = reference.value("firstRouteFrame", 0u);
        if (trim > (equip ? 52u : 76u)) throw std::runtime_error("first-person trim cuts into the firm grip");
        const size_t first = (equip ? 52 : 76) - trim, last = (equip ? 80 : 100) - trim;
        for (size_t i = 0; i < widths.size(); ++i) {
            const auto width = widths[i], offset = offsets.at(i).get<size_t>();
            const auto start = af.begin() + offset + first * width;
            for (size_t f = first + 1; f <= last; ++f) {
                if (!std::equal(start, start + width, af.begin() + offset + f * width))
                    throw std::runtime_error("first-person helmet moved through the gripping hand");
            }
        }
    }
    void CheckFirstPerson(const Json& library, const std::filesystem::path& dir, const std::filesystem::path& output = {})
    {
        for (bool equip : { false, true }) {
            FirstPersonClipTemplate clip{ dir / (equip ? "first-person-on.spg" : "first-person-off.spg") };
            for (bool female : { false, true })
                for (const auto& [name, preset] : library.at("presets").items()) {
                    auto grip = Prepare(library, name, {}, female);
                    auto af = FitFirstPersonClip(*grip, clip.reference, clip.animation, equip);
                    CheckCarryContact(af, clip.reference, equip);
                    if (!output.empty()) {
                        std::filesystem::create_directories(output);
                        std::ofstream file(output / (name + (female ? "_f" : "_m") + (equip ? "_on.af" : "_off.af")), std::ios::binary);
                        file.write(reinterpret_cast<const char*>(af.data()), af.size());
                        if (!file) throw std::runtime_error("could not export fitted animation");
                    }
                    if (af.size() != clip.animation.size() || af == clip.animation)
                        throw std::runtime_error("missing fitted clip for " + name);
                }
            Adjustment edit;
            edit.hands[0][6] = 25;
            auto standard = FitFirstPersonClip(*Prepare(library, "constellation-v1", {}), clip.reference, clip.animation, equip);
            auto changed = FitFirstPersonClip(*Prepare(library, "constellation-v1", edit), clip.reference, clip.animation, equip);
            // The thumb correction must reach the actual encoded thumb track in both directions.
            const auto offset = clip.reference.at("keys").at(6).at(0).get<size_t>();
            const auto length = clip.reference.at("local").size() * 3;
            if (std::equal(standard.begin() + offset, standard.begin() + offset + length, changed.begin() + offset))
                throw std::runtime_error("first-person thumb edit lost");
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
    void CheckEquip(const Motion& motion, const Json& preset)
    {
        for (const auto family : { EquipClip::Lin, EquipClip::Heller }) {
            const auto name = family == EquipClip::Lin ? "lin" : "heller";
            const auto& poses = motion.equip[static_cast<size_t>(family)];
            const bool fitted = preset.contains("equipOffsets") && preset.at("equipOffsets").contains(name);
            if (fitted == poses.empty()) throw std::runtime_error("equip fit selection mismatch");
            std::array<std::array<float, 16>, 7> matrices{};
            std::array<float*, 7> slots{};
            for (size_t j = 0; j < slots.size(); ++j) slots[j] = matrices[j].data();
            for (size_t f = 0; f + 1 < poses.size(); ++f) {
                matrices = {};
                motion.ApplyEquip(family, (float(f) + .5f) / 30, slots.data(), 7);
                for (size_t s = 0; s < 2; ++s) {
                    const bool active = poses[f].active[s] || poses[f + 1].active[s];
                    for (size_t j = s * 3; j < s * 3 + 3; ++j) {
                        const auto& m = matrices[j];
                        const double norm = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
                        if (!std::isfinite(norm) || std::abs(norm - double(active)) > 1.e-5 || m[12] || m[13] || m[14])
                            throw std::runtime_error("invalid equip arm rotation");
                    }
                }
                if (matrices[6][0] || matrices[6][5] || matrices[6][10])
                    throw std::runtime_error("equip fit overwrote the carrier rotation");
            }
            matrices = {};
            motion.ApplyEquip(family, 6.f, slots.data(), 7);
            if (matrices != decltype(matrices){}) throw std::runtime_error("equip fit exceeded clip window");
        }
    }
}
int main(int argc, char** argv)
{
    try {
        if ((argc == 3 || argc == 4) && std::string_view(argv[2]) == "--first-person") {
            std::ifstream in(argv[1]);
            const auto library = Json::parse(in);
            CheckFirstPerson(library, std::filesystem::path(argv[1]).parent_path(), argc == 4 ? argv[3] : "");
            std::cout << "First-person equip and removal passed for " << library.at("presets").size()
                      << " presets on both body variants and a custom thumb edit\n";
            return 0;
        }
        const bool female = argc == 4 && std::string_view(argv[3]) == "--female";
        if (argc < 2 || (argc > 3 && !female)) throw std::runtime_error("usage: grip-check grip-library.json [dump.json [--female]]");
        std::ifstream input(argv[1]);
        auto library = Json::parse(input);
        CheckCarriedAlignment();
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
            CheckEquip(*motion, preset);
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
