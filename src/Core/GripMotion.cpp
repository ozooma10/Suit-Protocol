#include "Core/GripMotion.h"
#include <fstream>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <unordered_map>
namespace SuitProtocol::Grip
{
    namespace
    {
        struct Vec
        {
            double x{}, y{}, z{};
            Vec operator+(Vec b) const { return { x + b.x, y + b.y, z + b.z }; }
            Vec operator-(Vec b) const { return { x - b.x, y - b.y, z - b.z }; }
            Vec operator*(double t) const { return { x * t, y * t, z * t }; }
        };
        double Dot(Vec a, Vec b)
        {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }
        Vec Cross(Vec a, Vec b)
        {
            return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
        }
        double Length(Vec a)
        {
            return std::sqrt(Dot(a, a));
        }
        Vec Unit(Vec a)
        {
            const auto n = Length(a);
            if (n < 1e-10) throw std::runtime_error("degenerate grip axis");
            return a * (1 / n);
        }
        struct Q
        {
            double w{ 1 }, x{}, y{}, z{};
            Q Inverse() const { return { w, -x, -y, -z }; }
            Q operator*(Q b) const
            {
                return { w * b.w - x * b.x - y * b.y - z * b.z, w * b.x + x * b.w + y * b.z - z * b.y,
                         w * b.y - x * b.z + y * b.w + z * b.x, w * b.z + x * b.y - y * b.x + z * b.w };
            }
            Vec operator*(Vec v) const
            {
                Vec u{ x, y, z };
                return v + Cross(u, Cross(u, v) + v * w) * 2;
            }
        };
        Q Normalized(Q q)
        {
            const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            return { q.w / n, q.x / n, q.y / n, q.z / n };
        }
        Q Turn(Vec axis, double rad)
        {
            if (std::abs(rad) < 1e-12) return {};
            auto v = Unit(axis) * std::sin(rad * .5);
            return { std::cos(rad * .5), v.x, v.y, v.z };
        }
        Q Swing(Vec a, Vec b)
        {
            a = Unit(a);
            b = Unit(b);
            auto v = Cross(a, b);
            return Normalized({ 1 + std::clamp(Dot(a, b), -1., 1.), v.x, v.y, v.z });
        }
        struct Pose
        {
            Q q;
            Vec p;
            Pose operator*(Pose b) const { return { q * b.q, p + q * b.p }; }
            Pose Inverse() const
            {
                auto i = q.Inverse();
                return { i, i * (p * -1) };
            }
        };
        Pose About(Q q, Vec pivot, Vec shift = {})
        {
            return { q, pivot + shift - q * pivot };
        }
        constexpr double kRadians = std::numbers::pi / 180;
        constexpr std::array<const char*, 5> kDigits{ "Thumb", "Index", "Middle", "Ring", "Pinky" };
        constexpr std::array<const char*, 2> kSides{ "leftHand", "rightHand" };
        double Smooth(double x)
        {
            x = std::clamp(x, 0., 1.);
            return x * x * (3 - 2 * x);
        }

        // Shape-preserving cubic Hermite interpolation, including the one-sided endpoint slopes.
        class Curve
        {
        public:
            std::vector<double> x, y, m;
            void Finish()
            {
                const size_t n = x.size();
                if (n < 2) throw std::runtime_error("insufficient grip keys");
                std::vector<double> h(n - 1), d(n - 1);
                for (size_t i = 0; i + 1 < n; ++i) {
                    h[i] = x[i + 1] - x[i];
                    if (h[i] <= 0) throw std::runtime_error("unordered grip keys");
                    d[i] = (y[i + 1] - y[i]) / h[i];
                }
                m.assign(n, 0);
                if (n == 2) {
                    m[0] = m[1] = d[0];
                    return;
                }
                const auto end = [](double h0, double h1, double d0, double d1) {
                    const double v = ((2 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
                    if (v * d0 <= 0) return 0.;
                    if (d0 * d1 <= 0 && std::abs(v) > 3 * std::abs(d0)) return 3 * d0;
                    return v;
                };
                m.front() = end(h[0], h[1], d[0], d[1]);
                m.back() = end(h[n - 2], h[n - 3], d[n - 2], d[n - 3]);
                for (size_t i = 1; i + 1 < n; ++i)
                    if (d[i - 1] * d[i] > 0) {
                        const double a = 2 * h[i] + h[i - 1], b = h[i] + 2 * h[i - 1];
                        m[i] = (a + b) / (a / d[i - 1] + b / d[i]);
                    }
            }
            double At(double f) const
            {
                if (f <= x.front()) return y.front();
                if (f >= x.back()) return y.back();
                const auto i = static_cast<size_t>(std::upper_bound(x.begin(), x.end(), f) - x.begin() - 1);
                const double h = x[i + 1] - x[i], t = (f - x[i]) / h, u = 1 - t;
                return u * u * (1 + 2 * t) * y[i] + t * u * u * h * m[i] + t * t * (3 - 2 * t) * y[i + 1] - t * t * u * h * m[i + 1];
            }
        };
        struct ArmPoses
        {
            Pose upper, lower, wrist;
        };
        Pose SolveArm(ArmPoses in, ArmPoses& out, Pose delta)
        {
            const auto shoulder = in.upper.p, elbow = in.lower.p;
            auto target = delta * in.wrist;
            const double a = Length(elbow - shoulder), b = Length(in.wrist.p - elbow);
            const auto dir = Unit(target.p - shoulder), old = Unit(in.wrist.p - shoulder);
            // Clamp an author's extreme nudge to reachable limb length.
            const double distance = std::clamp(Length(target.p - shoulder), std::abs(a - b) + 1.e-5, a + b - 1.e-5);
            target.p = shoulder + dir * distance;
            delta.p = target.p - delta.q * in.wrist.p;
            const auto pole = Unit(Swing(old, dir) * ((elbow - shoulder) - old * Dot(elbow - shoulder, old)));
            const double travel = (a * a - b * b + distance * distance) / (2 * distance);
            const auto e = shoulder + dir * travel + pole * std::sqrt(std::max(0., a * a - travel * travel));
            out.upper = { Swing(elbow - shoulder, e - shoulder) * in.upper.q, shoulder };
            out.lower = { Swing(in.wrist.p - elbow, target.p - e) * in.lower.q, e };
            out.wrist = target;
            return delta;
        }
        struct SideHandIndices
        {
            size_t biceps{}, forearm{}, wrist{}, cup{}, index{}, middle{}, pinky{};
            std::array<std::array<size_t, 3>, 5> digits{};
        };
        struct EquipSideIndices
        {
            size_t clavicle{}, biceps{}, forearm{}, wrist{};
        };
        std::unordered_map<std::string, size_t> BuildBoneIndex(const std::vector<std::string>& names)
        {
            std::unordered_map<std::string, size_t> index;
            index.reserve(names.size());
            for (size_t i = 0; i < names.size(); ++i) index.emplace(names[i], i);
            return index;
        }
        void SolveHand(const std::vector<Pose>& w, std::vector<Pose>& out, size_t headIdx, const SideHandIndices& idx, const Hand& k)
        {
            const auto& wrist = w[idx.wrist];
            const Vec along = Unit((w[idx.index].p + w[idx.pinky].p) * .5 - wrist.p);
            const Vec width = w[idx.index].p - w[idx.pinky].p;
            Vec normal = Unit(Cross(along, width));
            if (Dot(normal, w[headIdx].p - w[idx.middle].p) < 0) normal = normal * -1;
            const auto across = Cross(normal, along);
            const auto axis = [&](size_t i) { return along * k[i] + across * k[i + 1] + normal * k[i + 2]; };
            const auto rv = axis(3);
            auto delta = About(Turn(rv, Length(rv) * kRadians), wrist.p, axis(0) * .001);
            ArmPoses armOut{};
            delta = SolveArm({ w[idx.biceps], w[idx.forearm], wrist }, armOut, delta);
            out[idx.biceps] = armOut.upper;
            out[idx.forearm] = armOut.lower;
            out[idx.wrist] = armOut.wrist;
            out[idx.cup] = delta * w[idx.cup];
            for (size_t j = 0; j < kDigits.size(); ++j) {
                Pose d = delta;
                for (size_t link = 0; link < 2; ++link) {
                    const size_t jointIdx = idx.digits[j][link];
                    const auto& joint = w[jointIdx];
                    const auto segment = w[idx.digits[j][link + 1]].p - joint.p;
                    Q q = Turn(Cross(segment, normal), k[6 + j * 3 + link] * kRadians);
                    if (!link) q = Turn(normal, k[8 + j * 3] * kRadians) * q;
                    d = d * About(q, joint.p);
                    out[jointIdx] = d * joint;
                }
            }
        }
        void WriteRotation(float* m, const std::array<double, 4>& u, const std::array<double, 4>& v, double t) noexcept
        {
            double d = 0;
            for (size_t k = 0; k < 4; ++k) d += u[k] * v[k];
            const double h = d < 0 ? -t : t;
            auto q =
                Normalized({ u[0] * (1 - t) + v[0] * h, u[1] * (1 - t) + v[1] * h, u[2] * (1 - t) + v[2] * h, u[3] * (1 - t) + v[3] * h });
            auto [w, x, y, z] = q;
            m[0] = float(1 - 2 * (y * y + z * z));
            m[1] = float(2 * (x * y + w * z));
            m[2] = float(2 * (x * z - w * y));
            m[4] = float(2 * (x * y - w * z));
            m[5] = float(1 - 2 * (x * x + z * z));
            m[6] = float(2 * (y * z + w * x));
            m[8] = float(2 * (x * z + w * y));
            m[9] = float(2 * (y * z - w * x));
            m[10] = float(1 - 2 * (x * x + y * y));
        }
        void ReadReferencePose(const Json& row, std::vector<Pose>& world)
        {
            for (size_t i = 0; i < world.size(); ++i) {
                const auto& v = row.at(i);
                world[i] = { Normalized({ v.at(0), v.at(1), v.at(2), v.at(3) }), { v.at(4), v.at(5), v.at(6) } };
            }
        }
        std::vector<EquipFrame> PrepareEquip(const Json& keys, const Json& reference, const std::vector<std::string>& bones)
        {
            std::array<Curve, 6> curves;
            for (const auto& row : keys) {
                const auto key = row.get<std::array<double, 7>>();
                for (size_t i = 0; i < curves.size(); ++i) {
                    if (!std::isfinite(key[0]) || !std::isfinite(key[i + 1])) throw std::runtime_error("invalid equip grip key");
                    curves[i].x.push_back(key[0]);
                    curves[i].y.push_back(key[i + 1]);
                }
            }
            for (auto& curve : curves) curve.Finish();
            if (curves[0].x.front() != 0 || curves[0].x.back() + 1 != reference.size())
                throw std::runtime_error("equip grip and reference durations differ");
            const auto boneIndex = BuildBoneIndex(bones);
            const size_t headIdx = boneIndex.at("C_Head");
            const size_t carrierIdx = boneIndex.at("R_AnimObject1");
            std::array<EquipSideIndices, 2> sideIdx{};
            for (size_t s = 0; s < 2; ++s) {
                const std::string side = s ? "R_" : "L_";
                sideIdx[s] = {
                    .clavicle = boneIndex.at(side + "Clavicle"),
                    .biceps = boneIndex.at(side + "Biceps"),
                    .forearm = boneIndex.at(side + "Forearm"),
                    .wrist = boneIndex.at(side + "Wrist")
                };
            }
            std::vector<Pose> w(bones.size()), out(bones.size());
            std::vector<EquipFrame> result;
            result.reserve(reference.size());
            for (const auto& row : reference) {
                const auto f = static_cast<double>(result.size());
                ReadReferencePose(row, w);
                out = w;
                auto& frame = result.emplace_back();
                for (size_t s = 0; s < 2; ++s) {
                    const auto& idx = sideIdx[s];
                    const auto i = s * 3;
                    const Vec mm{ curves[i].At(f), curves[i + 1].At(f), curves[i + 2].At(f) };
                    if (Length(mm) > 1.e-6) {
                        frame.active[s] = true;
                        ArmPoses armOut{};
                        SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, armOut, { {}, w[headIdx].q * (mm * .001) });
                        out[idx.biceps] = armOut.upper;
                        out[idx.forearm] = armOut.lower;
                        out[idx.wrist] = armOut.wrist;
                    }
                    auto parent = out[idx.clavicle];
                    size_t joint = i;
                    for (const size_t boneIdx : { idx.biceps, idx.forearm, idx.wrist }) {
                        const auto& pose = out[boneIdx];
                        const auto q = Normalized(parent.q.Inverse() * pose.q);
                        frame.arms[joint++] = { q.w, q.x, q.y, q.z };
                        parent = pose;
                    }
                }
                // The carried model is parented to the wrist. Keep its authored world
                // path while the glove moves around it.
                const auto p = (out[sideIdx[1].wrist].Inverse() * w[carrierIdx]).p;
                frame.carrierPosition = { p.x, p.y, p.z };
            }
            return result;
        }
    } // namespace
    const std::array<std::string, 21>& Channels()
    {
        static const auto names = []() {
            std::array<std::string, 21> a{ "alongMm", "acrossMm", "inwardMm", "rollDegrees", "tiltDegrees", "twistDegrees" };
            size_t i = 6;
            for (auto d : kDigits) {
                std::string name = d;
                name[0] = char(name[0] - 'A' + 'a');
                for (auto suffix : { "CurlDegrees", "BendDegrees", "SpreadDegrees" }) a[i++] = name + suffix;
            }
            return a;
        }();
        return names;
    }
    Adjustment ReadAdjustment(const Json& file)
    {
        Adjustment e;
        for (size_t s = 0; s < 2; ++s)
            if (file.contains(kSides[s])) {
                const auto& hand = file.at(kSides[s]);
                if (!hand.is_object()) throw std::runtime_error("expected a hand object");
                for (auto& [k, v] : hand.items()) {
                    if (k == "liftClearanceMm") {
                        double mm = v.get<double>();
                        if (!std::isfinite(mm) || mm < 0 || mm > 100) throw std::runtime_error("liftClearanceMm must be between 0 and 100");
                        e.liftClearanceMm[s] = mm;
                        continue;
                    }
                    auto found = std::ranges::find(Channels(), k);
                    if (found == Channels().end() || !v.is_number()) throw std::runtime_error("unknown or invalid hand offset: " + k);
                    const auto i = size_t(found - Channels().begin());
                    double n = v.get<double>();
                    if (!std::isfinite(n) || std::abs(n) > (i < 3 ? 100. : 90.))
                        throw std::runtime_error("hand offset outside supported range: " + k);
                    e.hands[s][i] = n;
                }
            }
        return e;
    }
    Json WriteAdjustment(const Adjustment& edit)
    {
        Json j = Json::object();
        for (size_t s = 0; s < 2; ++s)
            if (edit.liftClearanceMm[s] != 0) j[kSides[s]]["liftClearanceMm"] = edit.liftClearanceMm[s];
        for (size_t s = 0; s < 2; ++s)
            for (size_t i = 0; i < 21; ++i)
                if (edit.hands[s][i] != 0) j[kSides[s]][Channels()[i]] = edit.hands[s][i];
        return j;
    }
    std::shared_ptr<const Motion> Prepare(const Json& lib, const std::string& id, const Adjustment& edit, bool female)
    {
        const auto& preset = lib.at("presets").at(id);
        const auto& clearance =
            female && preset.contains("femaleOutwardClearanceMm") ? preset.at("femaleOutwardClearanceMm") : preset.at("outwardClearanceMm");
        std::array<std::array<Curve, 22>, 2> curves;
        for (size_t s = 0; s < 2; ++s) {
            const char* side = s ? "R" : "L";
            auto& c = curves[s];
            for (const auto& key : preset.at("keys"))
                for (size_t i = 0; i < 21; ++i) {
                    c[i].x.push_back(key.at("frame"));
                    c[i].y.push_back(key.at(side).at(i));
                }
            for (const auto& key : clearance) {
                c[21].x.push_back(key.at("frame"));
                c[21].y.push_back(key.at(side));
            }
            for (auto& curve : c) curve.Finish();
        }
        const auto names = lib.at("bones").get<std::vector<std::string>>();
        const auto output = lib.at("output").get<std::array<std::string, kOutputBones>>();
        const auto parents = lib.at("outputParents").get<std::array<std::string, kOutputBones>>();
        const auto boneIndex = BuildBoneIndex(names);
        const size_t headIdx = boneIndex.at("C_Head");
        const size_t carrierIdx = boneIndex.at("R_AnimObject1");
        std::array<SideHandIndices, 2> sideIdx{};
        for (size_t s = 0; s < 2; ++s) {
            const std::string side = s ? "R_" : "L_";
            auto& idx = sideIdx[s];
            idx.biceps = boneIndex.at(side + "Biceps");
            idx.forearm = boneIndex.at(side + "Forearm");
            idx.wrist = boneIndex.at(side + "Wrist");
            idx.cup = boneIndex.at(side + "Cup");
            idx.index = boneIndex.at(side + "Index");
            idx.middle = boneIndex.at(side + "Middle");
            idx.pinky = boneIndex.at(side + "Pinky");
            for (size_t j = 0; j < kDigits.size(); ++j) {
                const std::string finger = side + kDigits[j];
                idx.digits[j] = { boneIndex.at(finger), boneIndex.at(finger + "1"), boneIndex.at(finger + "2") };
            }
        }
        std::array<size_t, kOutputBones> outputIdx{}, parentIdx{};
        for (size_t i = 0; i < kOutputBones; ++i) {
            outputIdx[i] = boneIndex.at(output[i]);
            parentIdx[i] = boneIndex.at(parents[i]);
        }
        auto motion = std::make_shared<Motion>();
        if (preset.contains("visorReach")) {
            preset.at("visorReach").get_to(motion->visorReach);
            if (motion->visorReach.size() < 2 || motion->visorReach.size() > 50)
                throw std::runtime_error("unexpected visor reach frame count");
        }
        const auto& reference = lib.at("reference");
        motion->frames.reserve(reference.size());
        std::vector<Pose> w(names.size()), out(names.size());
        for (const auto& row : reference) {
            const double f = kGripFirstFrame + static_cast<double>(motion->frames.size());
            const double weight = Smooth((f - kGripFirstFrame) / 10) * Smooth((kGripLastFrame - f) / 14);
            ReadReferencePose(row, w);
            out = w;
            for (size_t s = 0; s < 2; ++s) {
                Hand key;
                for (size_t i = 0; i < 21; ++i) key[i] = curves[s][i].At(f) + weight * edit.hands[s][i];
                key[2] -= curves[s][21].At(f) + edit.liftClearanceMm[s] * Smooth((f - 62) / 5) * Smooth((kGripLastFrame - f) / 9);
                SolveHand(w, out, headIdx, sideIdx[s], key);
            }
            if (f == 63) {
                for (size_t side = 0; side < 2; ++side) {
                    const auto p = w[carrierIdx].Inverse() * out[sideIdx[side].wrist];
                    motion->crown[side] = { { p.q.w, p.q.x, p.q.y, p.q.z }, { p.p.x, p.p.y, p.p.z } };
                }
            }
            auto& frame = motion->frames.emplace_back();
            for (size_t i = 0; i < outputIdx.size(); ++i) {
                const auto p = out[parentIdx[i]].Inverse() * out[outputIdx[i]];
                const auto q = Normalized(p.q);
                frame[i] = { { q.w, q.x, q.y, q.z }, { p.p.x, p.p.y, p.p.z } };
            }
        }
        if (preset.contains("equipOffsets")) {
            const auto& ref = lib.at("equipReference");
            const auto bones = ref.at("bones").get<std::vector<std::string>>();
            for (auto family : { EquipClip::Lin, EquipClip::Heller }) {
                const auto name = family == EquipClip::Lin ? "lin" : "heller";
                const auto& offsets = preset.at("equipOffsets");
                if (offsets.contains(name))
                    motion->equip[static_cast<size_t>(family)] = PrepareEquip(offsets.at(name), ref.at(name), bones);
            }
        }
        if (motion->frames.size() != 39) throw std::runtime_error("unexpected grip reference frame count");
        return motion;
    }
    void Motion::Apply(float seconds, float* const* slots, unsigned count) const noexcept
    {
        double at = double(seconds) * kLibraryFps - kGripFirstFrame;
        const bool reach = at < 0;
        if (reach) at += static_cast<double>(visorReach.size()) - 1;
        if (count != kOutputBones || !slots || !std::isfinite(at) || at < 0 || (!reach && at > kGripFrames - 1) || frames.size() != kGripFrames ||
            std::any_of(slots, slots + count, [](const float* slot) { return !slot; }))
            return;
        const size_t i = static_cast<size_t>(at), j = std::min(i + 1, (reach ? visorReach.size() : frames.size()) - 1);
        const double t = at - i;
        for (unsigned n = 0; n < (reach ? unsigned{ kArmBones } : count); ++n) {
            auto* m = slots[n];
            const auto& u = reach ? visorReach[i][n] : frames[i][n].rotation;
            const auto& v = reach ? visorReach[j][n] : frames[j][n].rotation;
            WriteRotation(m, u, v, t);
            if (n == kShellBone)
                for (size_t k = 0; k < 3; ++k) m[12 + k] = float((1 - t) * frames[i][n].position[k] + t * frames[j][n].position[k]);
        }
    }
    void Motion::ApplyEquip(EquipClip clip, float seconds, float* const* slots, unsigned count) const noexcept
    {
        const auto& poses = equip[static_cast<size_t>(clip)];
        const double f = double(seconds) * kLibraryFps;
        if (poses.empty() || !std::isfinite(f) || f < 0 || f > poses.size() - 1 || !slots || count != kEquipBones) return;
        const auto i = static_cast<size_t>(f);
        const auto &a = poses[i], &b = poses[std::min(i + 1, poses.size() - 1)];
        const double t = f - i;
        for (size_t side = 0; side < 2; ++side) {
            if (!a.active[side] && !b.active[side]) continue;
            const auto first = side * 3;
            if (!slots[first] || !slots[first + 1] || !slots[first + 2] || (side && !slots[kArmBones])) continue;
            for (size_t j = first; j < first + 3; ++j) WriteRotation(slots[j], a.arms[j], b.arms[j], t);
            if (side)
                for (size_t k = 0; k < 3; ++k) slots[kArmBones][12 + k] = float((1 - t) * a.carrierPosition[k] + t * b.carrierPosition[k]);
        }
    }
    namespace
    {
        Q GripQ(const std::array<double, 4>& r)
        {
            return Normalized({ r[0], r[1], r[2], r[3] });
        }
        Q RowQ(const Json& row)
        {
            return Normalized({ row.at(0), row.at(1), row.at(2), row.at(3) });
        }
        Pose RowPose(const Json& row)
        {
            return { RowQ(row), { row.at(4), row.at(5), row.at(6) } };
        }
        Q MixRotation(Q a, Q b, double weight)
        {
            const double t = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0 ? -weight : weight;
            return Normalized(
                { (1 - weight) * a.w + t * b.w, (1 - weight) * a.x + t * b.x, (1 - weight) * a.y + t * b.y, (1 - weight) * a.z + t * b.z });
        }

        // Each reserved AF key has its own prefix. No neighboring frames or indices move.
        void PackRotation(std::vector<uint8_t>& af, const std::array<size_t, 4>& at, size_t frame, Q q)
        {
            std::array<double, 4> v{ q.x, q.y, q.z, q.w };
            size_t omit = 0;
            for (size_t j = 1; j < 4; ++j)
                if (std::abs(v[j]) > std::abs(v[omit])) omit = j;
            const double sign = v[omit] < 0 ? -1. : 1.;
            const double unit = std::sqrt(.5) / 16384.;
            size_t channel = 0;
            for (size_t j = 0; j < 4; ++j) {
                if (j == omit) continue;
                const double value = sign * v[j] / unit;
                const long coarse = std::clamp(std::lround(value / 256.), -64L, 63L);
                const double remainder = value - coarse * 256.;
                const bool wide = std::lround(remainder) < -128 || std::lround(remainder) > 127;
                af.at(at[0] + frame * 3 + channel) = static_cast<uint8_t>(std::lround(remainder / (wide ? 8. : 1.)));
                af.at(at[1] + frame * 4 + channel) = static_cast<uint8_t>((coarse & 127) | (wide ? 128 : 0));
                ++channel;
            }
            af.at(at[1] + frame * 4 + 3) = static_cast<uint8_t>(omit << 6);
        }
        void PackPosition(std::vector<uint8_t>& af, const std::array<size_t, 4>& at, size_t frame, Vec p, double low, double high)
        {
            const std::array<double, 3> values{ p.x, p.y, p.z };
            for (size_t j = 0; j < 3; ++j) {
                const long coarse = std::lround(values[j] / low);
                const long fine = std::lround((values[j] - low * coarse) / high);
                if (coarse < -32768 || coarse > 32767 || fine < -128 || fine > 127)
                    throw std::runtime_error("first-person carrier outside AF translation range");
                const auto index = at[3] + frame * 8 + j * 2;
                const auto bits = static_cast<uint16_t>(coarse);
                af.at(index) = static_cast<uint8_t>(bits);
                af.at(index + 1) = static_cast<uint8_t>(bits >> 8);
                af.at(at[2] + frame * 3 + j) = static_cast<uint8_t>(fine);
            }
        }
    } // namespace

    FirstPersonClipTemplate::FirstPersonClipTemplate(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        const auto size = in.tellg();
        if (size < 9 || size > 8 * 1024 * 1024) throw std::runtime_error("missing or invalid first-person grip template: " + path.string());
        in.seekg(0);
        std::array<char, 4> magic{};
        uint32_t length{};
        in.read(magic.data(), 4).read(reinterpret_cast<char*>(&length), 4);
        if (std::string_view(magic.data(), 4) != "SPG1" || length >= static_cast<size_t>(size) - 8)
            throw std::runtime_error("invalid first-person grip header");
        std::string header(length, '\0');
        in.read(header.data(), length);
        reference = Json::parse(header);
        animation.resize(static_cast<size_t>(size) - 8 - length);
        if (!in.read(reinterpret_cast<char*>(animation.data()), animation.size()))
            throw std::runtime_error("truncated first-person grip template");
    }

    std::vector<uint8_t> FitFirstPersonClip(const Motion& motion, const Json& ref, std::vector<uint8_t> af, bool equip)
    {
        const auto& local = ref.at("local");
        const auto firstRouteFrame = ref.value("firstRouteFrame", 0);
        const int fullLength = equip ? 189 : 165;
        if (firstRouteFrame < 0 || firstRouteFrame >= fullLength || local.size() != static_cast<size_t>(fullLength - firstRouteFrame) ||
            motion.frames.size() != kGripFrames)
            throw std::runtime_error("wrong first-person grip reference duration");
        const auto keys = ref.at("keys").get<std::array<std::array<size_t, 4>, kOutputBones>>();
        std::array<Pose, kOutputBones> bind;
        for (size_t j = 0; j < kOutputBones; ++j) bind[j] = RowPose(ref.at("bind").at(j));
        const auto& lin = motion.equip.at(static_cast<size_t>(EquipClip::Lin));
        const double low = ref.at("low"), high = ref.at("high");
        for (int f = 0; f < static_cast<int>(local.size()); ++f) {
            // Grip samples and contact windows are indexed on the original route.
            const int route = firstRouteFrame + f;
            const int src = equip ? route - 24 : route;
            const double carry =
                equip ? Smooth((route - 37) / 12.) * Smooth((94 - route) / 12.) : Smooth((route - 63) / 11.) * Smooth((119 - route) / 15.);
            if (src < 0 || (!equip && route > 118)) continue;
            std::array<Pose, kOutputBones> base, pose;
            for (size_t j = 0; j < kOutputBones; ++j) base[j] = RowPose(local.at(f).at(j));
            pose = base;
            for (size_t j = 0; j < kShellBone; ++j) {
                const std::array<double, 4>* fit = nullptr;
                if (equip) {
                    if (j < kArmBones && src < static_cast<int>(lin.size()) && lin[src].active[j / 3]) fit = &lin[src].arms[j];
                } else if (src >= kGripFirstFrame && src <= kGripLastFrame) fit = &motion.frames[src - kGripFirstFrame][j].rotation;
                else if (j < kArmBones && src < kGripFirstFrame && src >= kGripFirstFrame + 1 - static_cast<int>(motion.visorReach.size()))
                    fit = &motion.visorReach[src + motion.visorReach.size() - (kGripFirstFrame + 1)][j];
                if (fit) {
                    const auto original = RowQ(ref.at("source").at(src).at(j));
                    // Transfer the third-person correction through the first-person
                    // under-chin gesture without undoing its camera-space retarget.
                    pose[j].q = Normalized(base[j].q * original.Inverse() * GripQ(*fit));
                }
                if (j >= kArmBones && carry > 0) pose[j].q = MixRotation(pose[j].q, GripQ(motion.frames[14][j].rotation), carry);
            }
            const auto& shoulders = ref.at("clavicles").at(f);
            const Pose shell = RowPose(shoulders.at(1)) * base[3] * base[4] * base[5] * base[kShellBone];
            Pose right;
            for (size_t side = 0; side < 2; ++side) {
                const size_t first = side * 3;
                Pose parent = RowPose(shoulders.at(side));
                const Pose upper = parent * pose[first], lower = upper * pose[first + 1], wrist = lower * pose[first + 2];
                if (carry > 0) {
                    // Hold the measured crown in helmet space while the helmet turns.
                    // This keeps the glove outside the rim throughout the two-handed carry.
                    const auto& grip = motion.crown[side];
                    const auto& p = grip.position;
                    Pose target = shell * Pose{ GripQ(grip.rotation), { p[0], p[1], p[2] } };
                    target.q = MixRotation(wrist.q, target.q, carry);
                    target.p = wrist.p + (target.p - wrist.p) * carry;
                    ArmPoses solved{};
                    SolveArm({ upper, lower, wrist }, solved, target * wrist.Inverse());
                    for (auto [j, bonePose] : { std::pair{ first, &solved.upper }, { first + 1, &solved.lower }, { first + 2, &solved.wrist } }) {
                        pose[j].q = Normalized(parent.q.Inverse() * bonePose->q);
                        parent = *bonePose;
                    }
                } else parent = wrist;
                if (side) right = parent;
            }
            pose[kShellBone] = right.Inverse() * shell;
            for (size_t j = 0; j < kOutputBones; ++j) {
                const auto delta = bind[j].Inverse() * pose[j];
                PackRotation(af, keys[j], f, Normalized(delta.q));
                if (j == kShellBone) PackPosition(af, keys[j], f, delta.p, low, high);
            }
        }
        return af;
    }

} // namespace SuitProtocol::Grip
