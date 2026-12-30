#include "Core/GripMotion.h"
#include "Core/ModelPath.h"
#include "Core/ProceduralPoseJuice.h"
#include <algorithm>
#include <cmath>
#include <cstring>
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
            Vec operator+(Vec b) const noexcept { return { x + b.x, y + b.y, z + b.z }; }
            Vec operator-(Vec b) const noexcept { return { x - b.x, y - b.y, z - b.z }; }
            Vec operator*(double t) const noexcept { return { x * t, y * t, z * t }; }
        };
        double Dot(Vec a, Vec b) noexcept
        {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }
        Vec Cross(Vec a, Vec b) noexcept
        {
            return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
        }
        double Length(Vec a) noexcept
        {
            return std::sqrt(Dot(a, a));
        }
        bool TryUnit(Vec a, Vec& out) noexcept
        {
            const auto n = Length(a);
            if (!std::isfinite(n) || n < 1e-10) return false;
            out = a * (1.0 / n);
            return true;
        }
        Vec Unit(Vec a)
        {
            Vec out{};
            if (!TryUnit(a, out)) throw std::runtime_error("degenerate grip axis");
            return out;
        }
        Vec OrthogonalUnit(Vec a) noexcept
        {
            const Vec ref = std::abs(a.x) < 0.9 ? Vec{ 1.0, 0.0, 0.0 } : Vec{ 0.0, 1.0, 0.0 };
            Vec out{};
            return TryUnit(Cross(a, ref), out) ? out : Vec{ 0.0, 0.0, 1.0 };
        }
        struct Q
        {
            double w{ 1 }, x{}, y{}, z{};
            Q Inverse() const noexcept { return { w, -x, -y, -z }; }
            Q operator*(Q b) const noexcept
            {
                return { w * b.w - x * b.x - y * b.y - z * b.z, w * b.x + x * b.w + y * b.z - z * b.y,
                         w * b.y - x * b.z + y * b.w + z * b.x, w * b.z + x * b.y - y * b.x + z * b.w };
            }
            Vec operator*(Vec v) const noexcept
            {
                Vec u{ x, y, z };
                return v + Cross(u, Cross(u, v) + v * w) * 2.0;
            }
        };
        Q Normalized(Q q) noexcept
        {
            const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            if (!std::isfinite(n) || n < 1e-12) return {};
            const double inv = 1.0 / n;
            return { q.w * inv, q.x * inv, q.y * inv, q.z * inv };
        }
        Q RawQ(const std::array<double, 4>& r) noexcept
        {
            return { r[0], r[1], r[2], r[3] };
        }
        Q Turn(Vec axis, double rad)
        {
            if (std::abs(rad) < 1e-12) return {};
            auto v = Unit(axis) * std::sin(rad * .5);
            return { std::cos(rad * .5), v.x, v.y, v.z };
        }
        bool TrySwing(Vec a, Vec b, Q& out) noexcept
        {
            if (!TryUnit(a, a) || !TryUnit(b, b)) return false;
            const double d = std::clamp(Dot(a, b), -1.0, 1.0);
            if (d < -1.0 + 1e-10) {
                const Vec axis = OrthogonalUnit(a);
                out = { 0.0, axis.x, axis.y, axis.z };
                return true;
            }
            const auto v = Cross(a, b);
            out = Normalized({ 1.0 + d, v.x, v.y, v.z });
            return true;
        }
        struct Pose
        {
            Q q;
            Vec p;
            Pose operator*(Pose b) const noexcept { return { q * b.q, p + q * b.p }; }
            Pose Inverse() const noexcept
            {
                auto i = q.Inverse();
                return { i, i * (p * -1.0) };
            }
        };
        Pose About(Q q, Vec pivot, Vec shift = {}) noexcept
        {
            return { q, pivot + shift - q * pivot };
        }
        constexpr double kRadians = std::numbers::pi / 180;
        constexpr std::array<const char*, 5> kDigits{ "Thumb", "Index", "Middle", "Ring", "Pinky" };
        constexpr std::array<const char*, 2> kSides{ "leftHand", "rightHand" };
        double Smooth(double x) noexcept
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
            double At(double f) const noexcept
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
        bool TrySolveArm(ArmPoses in, ArmPoses& out, Pose& delta) noexcept
        {
            const auto shoulder = in.upper.p, elbow = in.lower.p;
            auto target = delta * in.wrist;
            const double a = Length(elbow - shoulder), b = Length(in.wrist.p - elbow);
            if (!std::isfinite(a) || !std::isfinite(b) || a < 1e-6 || b < 1e-6) return false;
            Vec dir{}, old{};
            if (!TryUnit(target.p - shoulder, dir) || !TryUnit(in.wrist.p - shoulder, old)) return false;
            // Clamp an author's extreme nudge to reachable limb length.
            const double distance = std::clamp(Length(target.p - shoulder), std::abs(a - b) + 1.e-5, a + b - 1.e-5);
            target.p = shoulder + dir * distance;
            delta.p = target.p - delta.q * in.wrist.p;
            Q swingArm{};
            if (!TrySwing(old, dir, swingArm)) return false;
            Vec pole{};
            const Vec elbowOffset = (elbow - shoulder) - old * Dot(elbow - shoulder, old);
            if (!TryUnit(swingArm * elbowOffset, pole)) pole = OrthogonalUnit(dir);
            const double travel = (a * a - b * b + distance * distance) / (2.0 * distance);
            const auto e = shoulder + dir * travel + pole * std::sqrt(std::max(0.0, a * a - travel * travel));
            Q swingUpper{}, swingLower{};
            if (!TrySwing(elbow - shoulder, e - shoulder, swingUpper) || !TrySwing(in.wrist.p - elbow, target.p - e, swingLower))
                return false;
            out.upper = { swingUpper * in.upper.q, shoulder };
            out.lower = { swingLower * in.lower.q, e };
            out.wrist = target;
            return true;
        }
        Pose SolveArm(ArmPoses in, ArmPoses& out, Pose delta)
        {
            if (!TrySolveArm(in, out, delta)) throw std::runtime_error("degenerate grip axis");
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
        Q MixRotation(Q a, Q b, double weight) noexcept
        {
            const double t = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0 ? -weight : weight;
            return Normalized(
                { (1 - weight) * a.w + t * b.w, (1 - weight) * a.x + t * b.x, (1 - weight) * a.y + t * b.y, (1 - weight) * a.z + t * b.z });
        }
        void WriteQ(float* m, Q q) noexcept
        {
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
        bool ReadRotation(const float* m, Q& out) noexcept
        {
            const double c0 = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
            if (!std::isfinite(c0) || c0 < 0.5) return false;
            const double tr = double(m[0]) + m[5] + m[10];
            if (tr > 0) {
                const double s = 2 * std::sqrt(tr + 1);
                out = Normalized({ 0.25 * s, (double(m[6]) - m[9]) / s, (double(m[8]) - m[2]) / s, (double(m[1]) - m[4]) / s });
            } else if (m[0] > m[5] && m[0] > m[10]) {
                const double s = 2 * std::sqrt(std::max(1e-12, 1 + double(m[0]) - m[5] - m[10]));
                out = Normalized({ (double(m[6]) - m[9]) / s, 0.25 * s, (double(m[4]) + m[1]) / s, (double(m[8]) + m[2]) / s });
            } else if (m[5] > m[10]) {
                const double s = 2 * std::sqrt(std::max(1e-12, 1 + double(m[5]) - m[0] - m[10]));
                out = Normalized({ (double(m[8]) - m[2]) / s, (double(m[4]) + m[1]) / s, 0.25 * s, (double(m[9]) + m[6]) / s });
            } else {
                const double s = 2 * std::sqrt(std::max(1e-12, 1 + double(m[10]) - m[0] - m[5]));
                out = Normalized({ (double(m[1]) - m[4]) / s, (double(m[8]) + m[2]) / s, (double(m[9]) + m[6]) / s, 0.25 * s });
            }
            return true;
        }
        bool ReadPose(const float* m, Pose& out) noexcept
        {
            if (!m || !ReadRotation(m, out.q)) return false;
            if (!std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14])) return false;
            out.p = { m[12], m[13], m[14] };
            return true;
        }
        template <size_t N>
        Q SampleDelta(const std::vector<std::array<std::array<double, 4>, N>>& deltas, double at, size_t joint) noexcept
        {
            const size_t i = static_cast<size_t>(at);
            const size_t j = std::min(i + 1, deltas.size() - 1);
            const double t = at - static_cast<double>(i);
            return MixRotation(RawQ(deltas[i][joint]), RawQ(deltas[j][joint]), t);
        }
        Vec PalmNormal(const std::vector<Pose>& w, size_t headIdx, const SideHandIndices& idx)
        {
            const Vec along = Unit((w[idx.index].p + w[idx.pinky].p) * .5 - w[idx.wrist].p);
            const Vec width = w[idx.index].p - w[idx.pinky].p;
            Vec normal = Unit(Cross(along, width));
            if (Dot(normal, w[headIdx].p - w[idx.middle].p) < 0) normal = normal * -1;
            return normal;
        }
        void SolveHand(const std::vector<Pose>& w, std::vector<Pose>& out, size_t headIdx, const SideHandIndices& idx, const Hand& k)
        {
            const auto& wrist = w[idx.wrist];
            const Vec along = Unit((w[idx.index].p + w[idx.pinky].p) * .5 - wrist.p);
            const Vec normal = PalmNormal(w, headIdx, idx);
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
            WriteQ(m, Normalized({ u[0] * (1 - t) + v[0] * h, u[1] * (1 - t) + v[1] * h, u[2] * (1 - t) + v[2] * h, u[3] * (1 - t) + v[3] * h }));
        }
        void ReadReferencePose(const Json& row, std::vector<Pose>& world)
        {
            for (size_t i = 0; i < world.size(); ++i) {
                const auto& v = row.at(i);
                world[i] = { Normalized({ v.at(0), v.at(1), v.at(2), v.at(3) }), { v.at(4), v.at(5), v.at(6) } };
            }
        }
        std::array<Curve, 6> ParseEquipCurves(const Json& keys, size_t expectedFrames)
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
            if (curves[0].x.front() != 0 || curves[0].x.back() + 1 != expectedFrames)
                throw std::runtime_error("equip grip and reference durations differ");
            return curves;
        }
        struct CompiledEquipRef
        {
            bool present{};
            size_t boneCount{};
            size_t headIdx{};
            size_t carrierIdx{};
            std::array<EquipSideIndices, 2> sideIdx{};
            std::array<std::vector<std::vector<Pose>>, 2> frames;
        };
        struct CompiledPreset
        {
            std::array<std::array<Curve, 21>, 2> curves;
            std::array<double, 2> femBaseline{};
            std::vector<std::array<std::array<double, 4>, kArmBones>> visorReach;
            std::array<std::optional<std::array<Curve, 6>>, 2> equipOffsets;
        };
        CompiledPreset ParsePreset(const Json& preset, const CompiledEquipRef& equipRef)
        {
            CompiledPreset out{};
            for (size_t s = 0; s < 2; ++s) {
                const char* side = s ? "R" : "L";
                auto& c = out.curves[s];
                for (const auto& key : preset.at("keys"))
                    for (size_t i = 0; i < 21; ++i) {
                        c[i].x.push_back(key.at("frame"));
                        c[i].y.push_back(key.at(side).at(i));
                    }
                for (auto& curve : c) curve.Finish();
                if (preset.contains("femaleOutwardClearanceMm")) {
                    Curve maleClr, femClr;
                    for (const auto& key : preset.at("outwardClearanceMm")) {
                        maleClr.x.push_back(key.at("frame"));
                        maleClr.y.push_back(key.at(side));
                    }
                    for (const auto& key : preset.at("femaleOutwardClearanceMm")) {
                        femClr.x.push_back(key.at("frame"));
                        femClr.y.push_back(key.at(side));
                    }
                    maleClr.Finish();
                    femClr.Finish();
                    // Keep only the F62 static female rig/glove delta rather than
                    // the old lift-sliding clearance spikes.
                    out.femBaseline[s] = std::max(0.0, femClr.At(62.0) - maleClr.At(62.0));
                }
            }
            if (preset.contains("visorReach")) {
                preset.at("visorReach").get_to(out.visorReach);
                if (out.visorReach.size() < 2 || out.visorReach.size() > 50)
                    throw std::runtime_error("unexpected visor reach frame count");
            }
            if (equipRef.present && preset.contains("equipOffsets")) {
                const auto& offsets = preset.at("equipOffsets");
                for (auto family : { EquipClip::Lin, EquipClip::Heller }) {
                    const auto name = family == EquipClip::Lin ? "lin" : "heller";
                    if (offsets.contains(name)) {
                        const auto famIdx = static_cast<size_t>(family);
                        out.equipOffsets[famIdx] = ParseEquipCurves(offsets.at(name), equipRef.frames[famIdx].size());
                    }
                }
            }
            return out;
        }
        std::vector<EquipFrame> PrepareEquip(EquipClip family,
                                             const std::array<Curve, 6>* curves,
                                             const CompiledEquipRef& ref,
                                             const std::array<Pose, 2>& crownPose,
                                             const std::array<double, 2>& crownLateralDelta,
                                             bool wideBrim = false,
                                             std::vector<std::array<std::array<double, 4>, kArmBones>>* equipDeltasOut = nullptr,
                                             std::vector<std::uint8_t>* equipActiveOut = nullptr)
        {
            const auto& refFrames = ref.frames[static_cast<size_t>(family)];
            std::vector<Pose> out(ref.boneCount);
            std::vector<EquipFrame> result;
            result.reserve(refFrames.size());
            const bool collectEquipDeltas = equipDeltasOut != nullptr && curves != nullptr;
            bool anyEquipDelta = false;
            if (equipDeltasOut) {
                equipDeltasOut->clear();
                if (collectEquipDeltas) equipDeltasOut->reserve(refFrames.size());
            }
            if (equipActiveOut) {
                equipActiveOut->clear();
                if (collectEquipDeltas) equipActiveOut->reserve(refFrames.size());
            }
            for (const auto& w : refFrames) {
                const auto f = static_cast<double>(result.size());
                out = w;
                auto& frame = result.emplace_back();
                // Lin shares the removal crown grasp during lift and seat (F40-F74);
                // Heller grips the lower rim (F32-F74) and receives the helmet's lateral width delta.
                // Wide-brimmed hats hold release clearance slightly longer so hands clear the brim
                // (Lin drops below the brim before moving inward; Heller's left hand stays outside
                // the brim while steadying the hat during the right hand's collar latch).
                const double acqStart = family == EquipClip::Lin ? 28.0 : 20.0;
                const double acqEnd = family == EquipClip::Lin ? 40.0 : 32.0;
                const double linEnd = wideBrim ? 85.0 : 82.0;
                const double relEnd = family == EquipClip::Lin ? linEnd : 82.0;
                const double relStart = relEnd - 8.0;
                const double carryBase = Smooth((f - acqStart) / 12.0) * Smooth((relEnd - f) / 8.0);
                frame.fingerWeight = carryBase;
                for (size_t d = 0; d < Juice::kDigitCount; ++d) {
                    frame.fingerWeights[d] =
                        Juice::FingerRollHoldEnvelope(f, acqStart, acqEnd, relStart, relEnd, d, double(kLibraryFps));
                }
                for (size_t s = 0; s < 2; ++s) {
                    const double carry = (wideBrim && family == EquipClip::Heller && s == 0)
                        ? Smooth((f - 20.0) / 12.0) * Smooth((112.0 - f) / 8.0)
                        : carryBase;
                    const auto& idx = ref.sideIdx[s];
                    const auto i = s * 3;
                    Vec mm{};
                    if (curves) mm = Vec{ (*curves)[i].At(f), (*curves)[i + 1].At(f), (*curves)[i + 2].At(f) } * (1.0 - carry);
                    const bool hasOffset = Length(mm) > 1.e-6;
                    if (carry > 0 || hasOffset) {
                        frame.active[s] = true;
                        Pose baseWrist = w[idx.wrist];
                        if (hasOffset) baseWrist.p = baseWrist.p + w[ref.headIdx].q * (mm * .001);
                        Pose target = baseWrist;
                        if (carry > 0) {
                            if (family == EquipClip::Lin) {
                                const Pose crownTarget = w[ref.carrierIdx] * crownPose[s];
                                target = { MixRotation(baseWrist.q, crownTarget.q, carry),
                                           baseWrist.p + (crownTarget.p - baseWrist.p) * carry };
                            } else {
                                target.p = target.p + w[ref.carrierIdx].q * Vec{ crownLateralDelta[s] * carry, 0.0, 0.0 };
                            }
                        }
                        ArmPoses armOut{};
                        SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, armOut, target * w[idx.wrist].Inverse());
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
                    if (collectEquipDeltas) {
                        auto& deltaRow = s == 0 ? equipDeltasOut->emplace_back() : equipDeltasOut->back();
                        if (equipActiveOut && s == 0) equipActiveOut->push_back(0);
                        if (!hasOffset) {
                            for (size_t k = 0; k < 3; ++k) deltaRow[i + k] = { 1.0, 0.0, 0.0, 0.0 };
                        } else {
                            anyEquipDelta = true;
                            if (equipActiveOut) equipActiveOut->back() = 1;
                            // First-person playback performs its own crown-carry IK, so keep
                            // equipFirstPersonDeltas offset-only (ramping smoothly by 1 - carry).
                            std::array<Pose, 3> offsetPoses{ out[idx.biceps], out[idx.forearm], out[idx.wrist] };
                            if (carry > 0) {
                                ArmPoses offsetArm{};
                                SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, offsetArm,
                                    { {}, w[ref.headIdx].q * (mm * .001) });
                                offsetPoses = { offsetArm.upper, offsetArm.lower, offsetArm.wrist };
                            }
                            auto origParent = w[idx.clavicle];
                            auto offParent = w[idx.clavicle];
                            const std::array<size_t, 3> armIdx{ idx.biceps, idx.forearm, idx.wrist };
                            for (size_t k = 0; k < 3; ++k) {
                                const auto origQ = Normalized(origParent.q.Inverse() * w[armIdx[k]].q);
                                const auto offQ = Normalized(offParent.q.Inverse() * offsetPoses[k].q);
                                const auto dq = Normalized(origQ.Inverse() * offQ);
                                deltaRow[i + k] = { dq.w, dq.x, dq.y, dq.z };
                                origParent = w[armIdx[k]];
                                offParent = offsetPoses[k];
                            }
                        }
                    }
                }
                // The carried model is parented to the right wrist. Compensate both
                // rotation and translation so the helmet follows its authored world path.
                const auto c = out[ref.sideIdx[1].wrist].Inverse() * w[ref.carrierIdx];
                const auto cq = Normalized(c.q);
                frame.carrier = { { cq.w, cq.x, cq.y, cq.z }, { c.p.x, c.p.y, c.p.z } };
            }
            if (collectEquipDeltas && !anyEquipDelta) {
                equipDeltasOut->clear();
                if (equipActiveOut) equipActiveOut->clear();
            }
            return result;
        }
    } // namespace

    struct CompiledLibrary::Impl
    {
        size_t boneCount{};
        size_t headIdx{};
        size_t carrierIdx{};
        std::array<SideHandIndices, 2> sideIdx{};
        std::array<size_t, kOutputBones> outputIdx{};
        std::array<size_t, kOutputBones> parentIdx{};
        std::vector<std::vector<Pose>> reference;
        std::vector<std::array<Q, kArmBones>> visorReachRef;
        CompiledEquipRef equipRef;
        std::unordered_map<std::string, CompiledPreset> presets;
    };

    namespace
    {
        void ParseLibraryReferences(const Json& lib, CompiledLibrary::Impl& out)
        {
            const auto names = lib.at("bones").get<std::vector<std::string>>();
            const auto output = lib.at("output").get<std::array<std::string, kOutputBones>>();
            const auto parents = lib.at("outputParents").get<std::array<std::string, kOutputBones>>();
            const auto boneIndex = BuildBoneIndex(names);
            out.boneCount = names.size();
            out.headIdx = boneIndex.at("C_Head");
            out.carrierIdx = boneIndex.at("R_AnimObject1");
            for (size_t s = 0; s < 2; ++s) {
                const std::string side = s ? "R_" : "L_";
                auto& idx = out.sideIdx[s];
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
            for (size_t i = 0; i < kOutputBones; ++i) {
                out.outputIdx[i] = boneIndex.at(output[i]);
                out.parentIdx[i] = boneIndex.at(parents[i]);
            }
            const auto& reference = lib.at("reference");
            if (reference.size() != kGripFrames) throw std::runtime_error("unexpected grip reference frame count");
            out.reference.resize(reference.size(), std::vector<Pose>(out.boneCount));
            for (size_t f = 0; f < reference.size(); ++f) ReadReferencePose(reference.at(f), out.reference[f]);

            if (lib.contains("visorReachReference")) {
                const auto& vrRef = lib.at("visorReachReference");
                const int vrFirst = vrRef.at("first").get<int>();
                const auto& vrFrames = vrRef.at("frames");
                constexpr size_t kReachRefFrames = static_cast<size_t>(kGripFirstFrame - kFirstPersonRouteOffset + 1);
                if (vrFirst != kFirstPersonRouteOffset || vrFrames.size() != kReachRefFrames)
                    throw std::runtime_error("unexpected visor reach reference window");
                out.visorReachRef.resize(kReachRefFrames);
                for (size_t k = 0; k < kReachRefFrames; ++k) {
                    for (size_t j = 0; j < kArmBones; ++j) {
                        const auto& r = vrFrames.at(k).at(j);
                        out.visorReachRef[k][j] = Normalized({ r.at(0), r.at(1), r.at(2), r.at(3) });
                    }
                }
            }

            if (lib.contains("equipReference")) {
                const auto& ref = lib.at("equipReference");
                const auto bones = ref.at("bones").get<std::vector<std::string>>();
                const auto eqBoneIndex = BuildBoneIndex(bones);
                out.equipRef.present = true;
                out.equipRef.boneCount = bones.size();
                out.equipRef.headIdx = eqBoneIndex.at("C_Head");
                out.equipRef.carrierIdx = eqBoneIndex.at("R_AnimObject1");
                for (size_t s = 0; s < 2; ++s) {
                    const std::string side = s ? "R_" : "L_";
                    out.equipRef.sideIdx[s] = {
                        .clavicle = eqBoneIndex.at(side + "Clavicle"),
                        .biceps = eqBoneIndex.at(side + "Biceps"),
                        .forearm = eqBoneIndex.at(side + "Forearm"),
                        .wrist = eqBoneIndex.at(side + "Wrist")
                    };
                }
                for (auto family : { EquipClip::Lin, EquipClip::Heller }) {
                    const auto famIdx = static_cast<size_t>(family);
                    const auto& rows = ref.at(family == EquipClip::Lin ? "lin" : "heller");
                    auto& dst = out.equipRef.frames[famIdx];
                    dst.resize(rows.size(), std::vector<Pose>(out.equipRef.boneCount));
                    for (size_t f = 0; f < rows.size(); ++f) ReadReferencePose(rows.at(f), dst[f]);
                }
            }
        }

        std::shared_ptr<const Motion> PrepareCompiled(const CompiledLibrary::Impl& lib,
                                                      const CompiledPreset& preset,
                                                      const Adjustment& edit,
                                                      bool female)
        {
            const std::array<double, 2> femBaseline = female ? preset.femBaseline : std::array<double, 2>{};
            auto motion = std::make_shared<Motion>();
            // Suppress Constellation's inward faceplate touch on wide-brimmed hats so
            // the hands stay down/forward of the front brim before the F49 approach.
            if (!edit.wideBrim && !preset.visorReach.empty()) motion->visorReach = preset.visorReach;

            // Solve the grounded surface-contact grasp at F62 (last worn frame, before
            // any lift drift). Both wrists and all 20 finger joints lock to this pose
            // in carried-helmet space throughout the two-handed lift in 3P and 1P.
            const auto& w62 = lib.reference[62 - kGripFirstFrame];
            std::vector<Pose> out = w62;
            std::array<Pose, 2> crownPose{};
            std::array<Vec, 2> crownNormalHelmet{};
            std::array<double, 2> crownLateralDelta{};
            for (size_t s = 0; s < 2; ++s) {
                Hand key{};
                for (size_t i = 0; i < 21; ++i) key[i] = preset.curves[s][i].At(62.0) + edit.hands[s][i];
                key[2] -= femBaseline[s];
                SolveHand(w62, out, lib.headIdx, lib.sideIdx[s], key);
                crownPose[s] = w62[lib.carrierIdx].Inverse() * out[lib.sideIdx[s].wrist];
                const auto cq = Normalized(crownPose[s].q);
                motion->crown[s] = { { cq.w, cq.x, cq.y, cq.z }, { crownPose[s].p.x, crownPose[s].p.y, crownPose[s].p.z } };
                crownNormalHelmet[s] = w62[lib.carrierIdx].q.Inverse() * PalmNormal(w62, lib.headIdx, lib.sideIdx[s]);
                const auto baseCrown = w62[lib.carrierIdx].Inverse() * w62[lib.sideIdx[s].wrist];
                crownLateralDelta[s] = crownPose[s].p.x - baseCrown.p.x;
            }
            for (size_t i = kArmBones; i < kShellBone; ++i) {
                const auto q = Normalized(out[lib.parentIdx[i]].q.Inverse() * out[lib.outputIdx[i]].q);
                motion->crownFingers[i - kArmBones] = { q.w, q.x, q.y, q.z };
            }

            motion->frames.reserve(lib.reference.size());
            motion->removeFirstPersonDeltas.reserve(lib.reference.size());
            for (const auto& w : lib.reference) {
                const double f = kGripFirstFrame + static_cast<double>(motion->frames.size());
                const double approach = Smooth((f - kGripFirstFrame) / 10);
                out = w;
                auto& frame = motion->frames.emplace_back();
                auto& fpDelta = motion->removeFirstPersonDeltas.emplace_back();
                if (f <= 62.0) {
                    for (size_t s = 0; s < 2; ++s) {
                        Hand key{};
                        for (size_t i = 0; i < 6; ++i) key[i] = preset.curves[s][i].At(f) + approach * edit.hands[s][i];
                        // Sequential grab finger roll across F49..F62 (Thumb & Index lead ahead of Middle->Ring->Pinky),
                        // locking all five digits to exact grounded F62 contact when f == 62.0.
                        for (size_t d = 0; d < Juice::kDigitCount; ++d) {
                            const double roll =
                                Juice::FingerRollAcquireWeight(f, double(kGripFirstFrame), 62.0, d, double(kLibraryFps));
                            const double fDigit = double(kGripFirstFrame) + (62.0 - double(kGripFirstFrame)) * roll;
                            for (size_t c = 0; c < 3; ++c) {
                                const size_t idx = 6 + d * 3 + c;
                                key[idx] = preset.curves[s][idx].At(fDigit) + roll * edit.hands[s][idx];
                            }
                        }
                        key[2] -= femBaseline[s] * approach;
                        SolveHand(w, out, lib.headIdx, lib.sideIdx[s], key);
                    }
                    for (size_t i = 0; i < lib.outputIdx.size(); ++i) {
                        const auto p = out[lib.parentIdx[i]].Inverse() * out[lib.outputIdx[i]];
                        const auto q = Normalized(p.q);
                        frame[i] = { { q.w, q.x, q.y, q.z }, { p.p.x, p.p.y, p.p.z } };
                    }
                } else {
                    // Hold the helmet-space grasp rigidly through F79, then blend smoothly
                    // back to the base clip by F87 so F87 -> F88 has zero pop.
                    const double lock = Smooth((kGripLastFrame - f) / 8.0);
                    const double liftCurve = Smooth((f - 62.0) / 5.0) * Smooth((kGripLastFrame - f) / 9.0);
                    for (size_t s = 0; s < 2; ++s) {
                        const auto& idx = lib.sideIdx[s];
                        Pose target = w[lib.carrierIdx] * crownPose[s];
                        if (edit.liftClearanceMm[s] > 0)
                            target.p = target.p - (w[lib.carrierIdx].q * crownNormalHelmet[s]) * (edit.liftClearanceMm[s] * 0.001 * liftCurve);
                        const Pose blended{ MixRotation(w[idx.wrist].q, target.q, lock),
                                            w[idx.wrist].p + (target.p - w[idx.wrist].p) * lock };
                        ArmPoses armOut{};
                        SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, armOut, blended * w[idx.wrist].Inverse());
                        out[idx.biceps] = armOut.upper;
                        out[idx.forearm] = armOut.lower;
                        out[idx.wrist] = armOut.wrist;
                    }
                    for (size_t i = 0; i < lib.outputIdx.size(); ++i) {
                        if (i >= kArmBones && i < kShellBone) {
                            const size_t fingerIdx = i - kArmBones;
                            const size_t digit = (fingerIdx % (kFingerBones / 2)) / 2;
                            // Hold exact 1.0 contact across F63..F79, then peel Pinky -> Ring -> Middle -> Index -> Thumb across F79..F87.
                            const double digitLock =
                                Juice::FingerRollReleaseWeight(f, 79.0, double(kGripLastFrame), digit, double(kLibraryFps));
                            const auto baseLocal = w[lib.parentIdx[i]].Inverse() * w[lib.outputIdx[i]];
                            const auto q = MixRotation(Normalized(baseLocal.q), RawQ(motion->crownFingers[fingerIdx]), digitLock);
                            frame[i] = { { q.w, q.x, q.y, q.z }, { baseLocal.p.x, baseLocal.p.y, baseLocal.p.z } };
                        } else {
                            const auto p = out[lib.parentIdx[i]].Inverse() * out[lib.outputIdx[i]];
                            const auto q = Normalized(p.q);
                            frame[i] = { { q.w, q.x, q.y, q.z }, { p.p.x, p.p.y, p.p.z } };
                        }
                    }
                }
                for (size_t i = 0; i < kShellBone; ++i) {
                    const auto origQ = Normalized(w[lib.parentIdx[i]].q.Inverse() * w[lib.outputIdx[i]].q);
                    const auto dq = Normalized(origQ.Inverse() * RawQ(frame[i].rotation));
                    fpDelta[i] = { dq.w, dq.x, dq.y, dq.z };
                }
            }

            if (!motion->visorReach.empty() && !lib.visorReachRef.empty()) {
                const size_t kReachRefFrames = lib.visorReachRef.size();
                const int reachStart = kGripFirstFrame + 1 - static_cast<int>(motion->visorReach.size());
                motion->visorReachFirstPersonDeltas.resize(kReachRefFrames);
                for (size_t k = 0; k < kReachRefFrames; ++k) {
                    const int src = kFirstPersonRouteOffset + static_cast<int>(k);
                    for (size_t j = 0; j < kArmBones; ++j) {
                        if (src >= reachStart) {
                            const auto& origQ = lib.visorReachRef[k][j];
                            const auto fitQ = Normalized(RawQ(motion->visorReach.at(static_cast<size_t>(src - reachStart))[j]));
                            const auto dq = Normalized(origQ.Inverse() * fitQ);
                            motion->visorReachFirstPersonDeltas[k][j] = { dq.w, dq.x, dq.y, dq.z };
                        } else {
                            motion->visorReachFirstPersonDeltas[k][j] = { 1.0, 0.0, 0.0, 0.0 };
                        }
                    }
                }
            }

            if (lib.equipRef.present) {
                for (auto family : { EquipClip::Lin, EquipClip::Heller }) {
                    const auto famIdx = static_cast<size_t>(family);
                    const auto* curves = preset.equipOffsets[famIdx] ? &*preset.equipOffsets[famIdx] : nullptr;
                    motion->equip[famIdx] = PrepareEquip(
                        family, curves, lib.equipRef, crownPose, crownLateralDelta, edit.wideBrim,
                        family == EquipClip::Lin ? &motion->equipFirstPersonDeltas : nullptr,
                        family == EquipClip::Lin ? &motion->equipFirstPersonActive : nullptr);
                }
            }
            return motion;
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
        if (file.contains("wideBrim")) {
            if (!file.at("wideBrim").is_boolean()) throw std::runtime_error("wideBrim must be a boolean");
            e.wideBrim = file.at("wideBrim").get<bool>();
        }
        for (size_t s = 0; s < 2; ++s)
            if (file.contains(kSides[s])) {
                const auto& hand = file.at(kSides[s]);
                if (!hand.is_object()) throw std::runtime_error("expected a hand object");
                for (auto& [k, v] : hand.items()) {
                    if (k == "liftClearanceMm") {
                        if (!v.is_number()) throw std::runtime_error("liftClearanceMm must be a number");
                        double mm = v.get<double>();
                        if (!std::isfinite(mm) || mm < 0 || mm > 100) throw std::runtime_error("liftClearanceMm must be between 0 and 100");
                        e.liftClearanceMm[s] = mm;
                        continue;
                    }
                    auto found = std::ranges::find(Channels(), k);
                    if (found == Channels().end() || !v.is_number()) throw std::runtime_error("unknown or invalid hand offset: " + k);
                    const auto i = size_t(found - Channels().begin());
                    double n = v.get<double>();
                    if (!std::isfinite(n) || std::abs(n) > (i < 3 ? 150. : 90.))
                        throw std::runtime_error("hand offset outside supported range: " + k);
                    e.hands[s][i] = n;
                }
            }
        return e;
    }
    Json WriteAdjustment(const Adjustment& edit)
    {
        Json j = Json::object();
        if (edit.wideBrim) j["wideBrim"] = true;
        for (size_t s = 0; s < 2; ++s)
            if (edit.liftClearanceMm[s] != 0) j[kSides[s]]["liftClearanceMm"] = edit.liftClearanceMm[s];
        for (size_t s = 0; s < 2; ++s)
            for (size_t i = 0; i < 21; ++i)
                if (edit.hands[s][i] != 0) j[kSides[s]][Channels()[i]] = edit.hands[s][i];
        return j;
    }
    CompiledLibrary CompileLibrary(const Json& lib)
    {
        auto impl = std::make_shared<CompiledLibrary::Impl>();
        ParseLibraryReferences(lib, *impl);
        const auto& presets = lib.at("presets");
        impl->presets.reserve(presets.size());
        for (const auto& [name, preset] : presets.items()) {
            impl->presets.emplace(name, ParsePreset(preset, impl->equipRef));
        }
        CompiledLibrary out;
        out.m_impl = std::move(impl);
        return out;
    }
    bool CompiledLibrary::HasPreset(const std::string& preset) const noexcept
    {
        return m_impl && m_impl->presets.contains(preset);
    }
    std::shared_ptr<const Motion> CompiledLibrary::Prepare(const std::string& id, const Adjustment& edit, bool female) const
    {
        if (!m_impl) throw std::runtime_error("grip library not compiled");
        return PrepareCompiled(*m_impl, m_impl->presets.at(id), edit, female);
    }
    std::shared_ptr<const Motion> Prepare(const Json& lib, const std::string& id, const Adjustment& edit, bool female)
    {
        CompiledLibrary::Impl compiled{};
        ParseLibraryReferences(lib, compiled);
        const auto preset = ParsePreset(lib.at("presets").at(id), compiled.equipRef);
        return PrepareCompiled(compiled, preset, edit, female);
    }
    void Motion::Apply(float seconds, float* const* slots, unsigned count) const noexcept
    {
        double at = double(seconds) * kLibraryFps - kGripFirstFrame;
        const bool reach = at < 0;
        if (reach) {
            if (visorReach.empty()) return;
            at += static_cast<double>(visorReach.size()) - 1;
        }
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
    void Motion::ApplyEquip(EquipClip clip, float seconds, float* const* slots, unsigned count, float entryBlend) const noexcept
    {
        const auto& poses = equip[static_cast<size_t>(clip)];
        const double f = double(seconds) * kLibraryFps;
        if (poses.empty() || !std::isfinite(f) || f < 0 || f > poses.size() - 1 || !slots || count != kEquipBones ||
            !std::isfinite(entryBlend) || entryBlend <= 1.e-6F)
            return;
        const double blend = std::clamp(static_cast<double>(entryBlend), 0.0, 1.0);
        const bool full = blend >= 1.0 - 1.e-6;
        const auto i = static_cast<size_t>(f);
        const auto &a = poses[i], &b = poses[std::min(i + 1, poses.size() - 1)];
        const double t = f - i;
        for (size_t side = 0; side < 2; ++side) {
            if (!a.active[side] && !b.active[side]) continue;
            const auto first = side * 3;
            if (!slots[first] || !slots[first + 1] || !slots[first + 2] || (side && !slots[kShellBone])) continue;
            for (size_t j = first; j < first + 3; ++j) {
                if (full) {
                    WriteRotation(slots[j], a.arms[j], b.arms[j], t);
                } else {
                    const Q target = MixRotation(RawQ(a.arms[j]), RawQ(b.arms[j]), t);
                    Q base{};
                    if (ReadRotation(slots[j], base)) WriteQ(slots[j], MixRotation(base, target, blend));
                    else WriteQ(slots[j], target);
                }
            }
            if (side) {
                if (full) {
                    WriteRotation(slots[kShellBone], a.carrier.rotation, b.carrier.rotation, t);
                    for (size_t k = 0; k < 3; ++k)
                        slots[kShellBone][12 + k] = float((1 - t) * a.carrier.position[k] + t * b.carrier.position[k]);
                } else {
                    const Q targetQ = MixRotation(RawQ(a.carrier.rotation), RawQ(b.carrier.rotation), t);
                    Q baseQ{};
                    if (ReadRotation(slots[kShellBone], baseQ)) WriteQ(slots[kShellBone], MixRotation(baseQ, targetQ, blend));
                    else WriteQ(slots[kShellBone], targetQ);
                    for (size_t k = 0; k < 3; ++k) {
                        const double targetP = (1 - t) * a.carrier.position[k] + t * b.carrier.position[k];
                        const double baseP = slots[kShellBone][12 + k];
                        slots[kShellBone][12 + k] = float(std::isfinite(baseP) ? (1.0 - blend) * baseP + blend * targetP : targetP);
                    }
                }
            }
        }
        for (size_t n = kArmBones; n < kShellBone; ++n) {
            if (!slots[n]) continue;
            const size_t fingerIdx = n - kArmBones;
            const size_t digit = (fingerIdx % (kFingerBones / 2)) / 2;
            const double fw = ((1.0 - t) * a.fingerWeights[digit] + t * b.fingerWeights[digit]) * blend;
            if (fw <= 1.e-6) continue;
            const Q target = RawQ(crownFingers[fingerIdx]);
            Q base{};
            if (fw < 1.0 - 1.e-6 && ReadRotation(slots[n], base)) WriteQ(slots[n], MixRotation(base, target, fw));
            else WriteQ(slots[n], target);
        }
    }
    void Motion::ApplyFirstPerson(float seconds, bool equipClip, float* const* slots, unsigned count) const noexcept
    {
        if (count != kFirstPersonBones || !slots || !std::isfinite(seconds) || frames.size() != kGripFrames) return;
        const double f = double(seconds) * kLibraryFps;
        const double route = kFirstPersonRouteOffset + f;
        const double src = equipClip ? route - kFirstPersonEquipSrcOffset : route;
        if (f < 0.0 || src < 0.0 || (!equipClip && route > 135.0) ||
            (equipClip && route > kFirstPersonRouteOffset + kFirstPersonEquipFrames - 1))
            return;

        const double carryL = equipClip
            ? Smooth((route - 30.0) / 12.0) * Smooth((106.0 - route) / 8.0)
            : Smooth((route - 59.0) / 4.0) * Smooth((119.0 - route) / 15.0);
        const double carryR = equipClip
            ? carryL
            : Smooth((route - 59.0) / 4.0) * Smooth((135.0 - route) / 15.0);

        bool hasEquipDeltas = equipClip && !equipFirstPersonDeltas.empty() && src <= double(equipFirstPersonDeltas.size() - 1);
        if (hasEquipDeltas && equipFirstPersonActive.size() == equipFirstPersonDeltas.size()) {
            const size_t i = static_cast<size_t>(src);
            const size_t j = std::min(i + 1, equipFirstPersonActive.size() - 1);
            hasEquipDeltas = (equipFirstPersonActive[i] | equipFirstPersonActive[j]) != 0;
        }
        const bool hasRemoveDeltas = !equipClip && src >= kGripFirstFrame && src <= kGripLastFrame &&
                                     removeFirstPersonDeltas.size() == kGripFrames;
        const bool hasVisorDeltas = !equipClip && src >= kFirstPersonRouteOffset && src < kGripFirstFrame &&
                                    !visorReachFirstPersonDeltas.empty();

        if (!hasEquipDeltas && !hasRemoveDeltas && !hasVisorDeltas && carryL == 0.0 && carryR == 0.0) return;
        if (std::any_of(slots, slots + count, [](const float* slot) { return !slot; })) return;

        std::array<Pose, 2> clavicles{};
        if (!ReadPose(slots[0], clavicles[0]) || !ReadPose(slots[1], clavicles[1])) return;
        std::array<Pose, kArmBones> baseArms{}, poseArms{};
        for (size_t j = 0; j < kArmBones; ++j)
            if (!ReadPose(slots[2 + j], baseArms[j])) return;
        Pose baseShell{};
        if (!ReadPose(slots[2 + kShellBone], baseShell)) return;

        const bool touchFingers = hasRemoveDeltas || carryL > 0.0 || carryR > 0.0;
        std::array<Q, kFingerBones> fingerQ{};
        if (touchFingers) {
            for (size_t j = 0; j < kFingerBones; ++j) {
                const bool rightSide = j >= kFingerBones / 2;
                const size_t digit = (j % (kFingerBones / 2)) / 2;
                const double fingerCarry = equipClip
                    ? Juice::FingerRollHoldEnvelope(route, 30.0, 42.0, 98.0, 106.0, digit, double(kLibraryFps))
                    : Juice::FingerRollHoldEnvelope(route, 59.0, 63.0,
                        rightSide ? 120.0 : 104.0, rightSide ? 135.0 : 119.0, digit, double(kLibraryFps));
                if (fingerCarry >= 1.0 - 1.e-6) {
                    fingerQ[j] = RawQ(crownFingers[j]);
                    continue;
                }
                if (!ReadRotation(slots[2 + kArmBones + j], fingerQ[j])) return;
                if (hasRemoveDeltas) {
                    fingerQ[j] = Normalized(fingerQ[j] * SampleDelta(removeFirstPersonDeltas, src - kGripFirstFrame, kArmBones + j));
                }
                if (fingerCarry > 0.0) fingerQ[j] = MixRotation(fingerQ[j], RawQ(crownFingers[j]), fingerCarry);
            }
        }

        poseArms = baseArms;
        for (size_t j = 0; j < kArmBones; ++j) {
            if (hasEquipDeltas) {
                poseArms[j].q = Normalized(baseArms[j].q * SampleDelta(equipFirstPersonDeltas, src, j));
            } else if (hasRemoveDeltas) {
                poseArms[j].q = Normalized(baseArms[j].q * SampleDelta(removeFirstPersonDeltas, src - kGripFirstFrame, j));
            } else if (hasVisorDeltas) {
                poseArms[j].q = Normalized(baseArms[j].q * SampleDelta(visorReachFirstPersonDeltas, src - kFirstPersonRouteOffset, j));
            }
        }

        // L_Clavicle and R_Clavicle share C_Chest as their parent, so C_Chest's world
        // transform cancels identically in rigid two-bone IK and relative shell compensation.
        const Pose shell = clavicles[1] * baseArms[3] * baseArms[4] * baseArms[5] * baseShell;
        Pose right{};
        for (size_t side = 0; side < 2; ++side) {
            const size_t first = side * 3;
            const double carry = side ? carryR : carryL;
            Pose parent = clavicles[side];
            const Pose upper = parent * poseArms[first];
            const Pose lower = upper * poseArms[first + 1];
            const Pose wrist = lower * poseArms[first + 2];
            if (carry > 0.0) {
                const auto& grip = crown[side];
                const auto& p = grip.position;
                Pose target = shell * Pose{ RawQ(grip.rotation), { p[0], p[1], p[2] } };
                target.q = MixRotation(wrist.q, target.q, carry);
                target.p = wrist.p + (target.p - wrist.p) * carry;
                ArmPoses solved{};
                Pose ikDelta = target * wrist.Inverse();
                if (!TrySolveArm({ upper, lower, wrist }, solved, ikDelta)) return;
                for (auto [j, bonePose] : { std::pair{ first, &solved.upper }, { first + 1, &solved.lower }, { first + 2, &solved.wrist } }) {
                    poseArms[j].q = Normalized(parent.q.Inverse() * bonePose->q);
                    parent = *bonePose;
                }
            } else {
                parent = wrist;
            }
            if (side) right = parent;
        }
        const Pose shellOut = right.Inverse() * shell;

        for (size_t j = 0; j < kArmBones; ++j) WriteQ(slots[2 + j], poseArms[j].q);
        if (touchFingers) {
            for (size_t j = 0; j < kFingerBones; ++j) WriteQ(slots[2 + kArmBones + j], fingerQ[j]);
        }
        WriteQ(slots[2 + kShellBone], shellOut.q);
        slots[2 + kShellBone][12] = float(shellOut.p.x);
        slots[2 + kShellBone][13] = float(shellOut.p.y);
        slots[2 + kShellBone][14] = float(shellOut.p.z);
    }

    bool CompiledLibrary::HasEquipReference() const noexcept
    {
        return m_impl && m_impl->equipRef.present;
    }

    namespace
    {
        constexpr char kGripBinMagic[4] = { 'S', 'P', 'G', 'L' };
        constexpr std::uint32_t kGripBinVersion = 1;
        constexpr char kGripPkgMagic[4] = { 'S', 'P', 'G', 'P' };
        constexpr std::uint32_t kGripPkgVersion = 1;

        bool IsValidLibraryMeshPath(const std::string& p) noexcept
        {
            return !p.empty() && p.size() <= 512 && p.front() != '/' && p.ends_with(".nif") && p.find(':') == p.npos &&
                   p.find('\0') == p.npos && p.find("..") == p.npos;
        }

        std::vector<std::string> NormalizeLibraryPaths(std::vector<std::string> keys)
        {
            for (auto& p : keys) {
                p = NormalizeModelPath(p);
                if (!IsValidLibraryMeshPath(p)) throw std::runtime_error("invalid worn mesh path");
            }
            std::ranges::sort(keys);
            keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
            return keys;
        }

        template <class T>
        void WritePod(std::vector<std::uint8_t>& out, const T& val)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            const auto off = out.size();
            out.resize(off + sizeof(T));
            std::memcpy(out.data() + off, &val, sizeof(T));
        }

        void WriteStr(std::vector<std::uint8_t>& out, std::string_view s)
        {
            WritePod(out, static_cast<std::uint32_t>(s.size()));
            out.insert(out.end(), s.begin(), s.end());
        }

        template <class T>
        void WritePodSpan(std::vector<std::uint8_t>& out, const T* ptr, std::size_t count)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            WritePod(out, static_cast<std::uint32_t>(count));
            if (count == 0) return;
            const auto bytes = count * sizeof(T);
            const auto off = out.size();
            out.resize(off + bytes);
            std::memcpy(out.data() + off, ptr, bytes);
        }

        void WriteCurve(std::vector<std::uint8_t>& out, const Curve& c)
        {
            WritePodSpan(out, c.x.data(), c.x.size());
            WritePodSpan(out, c.y.data(), c.y.size());
            WritePodSpan(out, c.m.data(), c.m.size());
        }

        struct BinReader
        {
            std::span<const std::uint8_t> data;
            std::size_t pos{};

            template <class T>
            bool ReadPod(T& out) noexcept
            {
                static_assert(std::is_trivially_copyable_v<T>);
                if (sizeof(T) > data.size() - pos) return false;
                std::memcpy(&out, data.data() + pos, sizeof(T));
                pos += sizeof(T);
                return true;
            }

            template <class T>
            bool ReadPodVec(std::vector<T>& out, std::uint32_t maxCount)
            {
                static_assert(std::is_trivially_copyable_v<T>);
                std::uint32_t count{};
                if (!ReadPod(count) || count > maxCount) return false;
                const std::size_t bytes = static_cast<std::size_t>(count) * sizeof(T);
                if (bytes > data.size() - pos) return false;
                out.resize(count);
                if (bytes > 0) {
                    std::memcpy(out.data(), data.data() + pos, bytes);
                    pos += bytes;
                }
                return true;
            }

            bool ReadString(std::string& out, std::uint32_t maxLen = 1024)
            {
                std::uint32_t len{};
                if (!ReadPod(len) || len > maxLen || len > data.size() - pos) return false;
                out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
                pos += len;
                return true;
            }

            bool ReadCurve(Curve& c)
            {
                return ReadPodVec(c.x, 4096) && ReadPodVec(c.y, 4096) && ReadPodVec(c.m, 4096) &&
                       c.x.size() >= 2 && c.x.size() == c.y.size() && c.x.size() == c.m.size();
            }
        };
    } // namespace

    bool CompiledLibrary::Serialize(std::vector<std::uint8_t>& out) const
    {
        if (!m_impl) return false;
        const auto& impl = *m_impl;
        out.clear();
        out.reserve(512 * 1024);
        out.insert(out.end(), std::begin(kGripBinMagic), std::end(kGripBinMagic));
        WritePod(out, kGripBinVersion);
        WritePod(out, static_cast<std::uint32_t>(impl.boneCount));
        WritePod(out, static_cast<std::uint32_t>(impl.headIdx));
        WritePod(out, static_cast<std::uint32_t>(impl.carrierIdx));
        for (const auto& s : impl.sideIdx) {
            WritePod(out, static_cast<std::uint32_t>(s.biceps));
            WritePod(out, static_cast<std::uint32_t>(s.forearm));
            WritePod(out, static_cast<std::uint32_t>(s.wrist));
            WritePod(out, static_cast<std::uint32_t>(s.cup));
            WritePod(out, static_cast<std::uint32_t>(s.index));
            WritePod(out, static_cast<std::uint32_t>(s.middle));
            WritePod(out, static_cast<std::uint32_t>(s.pinky));
            for (const auto& d : s.digits) {
                for (std::size_t v : d) WritePod(out, static_cast<std::uint32_t>(v));
            }
        }
        for (std::size_t v : impl.outputIdx) WritePod(out, static_cast<std::uint32_t>(v));
        for (std::size_t v : impl.parentIdx) WritePod(out, static_cast<std::uint32_t>(v));

        WritePod(out, static_cast<std::uint32_t>(impl.reference.size()));
        for (const auto& row : impl.reference) WritePodSpan(out, row.data(), row.size());
        WritePodSpan(out, impl.visorReachRef.data(), impl.visorReachRef.size());

        WritePod(out, static_cast<std::uint8_t>(impl.equipRef.present ? 1 : 0));
        if (impl.equipRef.present) {
            WritePod(out, static_cast<std::uint32_t>(impl.equipRef.boneCount));
            WritePod(out, static_cast<std::uint32_t>(impl.equipRef.headIdx));
            WritePod(out, static_cast<std::uint32_t>(impl.equipRef.carrierIdx));
            for (const auto& s : impl.equipRef.sideIdx) {
                WritePod(out, static_cast<std::uint32_t>(s.clavicle));
                WritePod(out, static_cast<std::uint32_t>(s.biceps));
                WritePod(out, static_cast<std::uint32_t>(s.forearm));
                WritePod(out, static_cast<std::uint32_t>(s.wrist));
            }
            for (const auto& fam : impl.equipRef.frames) {
                WritePod(out, static_cast<std::uint32_t>(fam.size()));
                for (const auto& row : fam) WritePodSpan(out, row.data(), row.size());
            }
        }

        std::vector<std::string> presetNames;
        presetNames.reserve(impl.presets.size());
        for (const auto& [name, _] : impl.presets) presetNames.push_back(name);
        std::ranges::sort(presetNames);

        WritePod(out, static_cast<std::uint32_t>(presetNames.size()));
        for (const auto& name : presetNames) {
            const auto& preset = impl.presets.at(name);
            WriteStr(out, name);
            for (const auto& side : preset.curves) {
                for (const auto& c : side) WriteCurve(out, c);
            }
            WritePod(out, preset.femBaseline);
            WritePodSpan(out, preset.visorReach.data(), preset.visorReach.size());
            for (const auto& eq : preset.equipOffsets) {
                WritePod(out, static_cast<std::uint8_t>(eq.has_value() ? 1 : 0));
                if (eq) {
                    for (const auto& c : *eq) WriteCurve(out, c);
                }
            }
        }
        return true;
    }

    std::optional<CompiledLibrary> CompiledLibrary::Deserialize(std::span<const std::uint8_t> bytes)
    {
        BinReader r{ bytes, 0 };
        char magic[4]{};
        std::uint32_t version{};
        if (!r.ReadPod(magic) || std::memcmp(magic, kGripBinMagic, 4) != 0 ||
            !r.ReadPod(version) || version != kGripBinVersion) {
            return std::nullopt;
        }
        auto impl = std::make_shared<Impl>();
        auto readIdx = [&](std::size_t& dst, std::size_t limit) -> bool {
            std::uint32_t v{};
            if (!r.ReadPod(v) || v >= limit) return false;
            dst = v;
            return true;
        };
        std::uint32_t boneCount{};
        if (!r.ReadPod(boneCount) || boneCount == 0 || boneCount > 512) return std::nullopt;
        impl->boneCount = boneCount;
        if (!readIdx(impl->headIdx, boneCount) || !readIdx(impl->carrierIdx, boneCount)) return std::nullopt;
        for (auto& s : impl->sideIdx) {
            if (!readIdx(s.biceps, boneCount) || !readIdx(s.forearm, boneCount) || !readIdx(s.wrist, boneCount) ||
                !readIdx(s.cup, boneCount) || !readIdx(s.index, boneCount) || !readIdx(s.middle, boneCount) ||
                !readIdx(s.pinky, boneCount)) return std::nullopt;
            for (auto& d : s.digits) {
                for (auto& v : d) {
                    if (!readIdx(v, boneCount)) return std::nullopt;
                }
            }
        }
        for (auto& v : impl->outputIdx) if (!readIdx(v, boneCount)) return std::nullopt;
        for (auto& v : impl->parentIdx) if (!readIdx(v, boneCount)) return std::nullopt;

        std::uint32_t refFrames{};
        if (!r.ReadPod(refFrames) || refFrames != kGripFrames) return std::nullopt;
        impl->reference.resize(refFrames);
        for (auto& row : impl->reference) {
            if (!r.ReadPodVec(row, 512) || row.size() != boneCount) return std::nullopt;
        }
        if (!r.ReadPodVec(impl->visorReachRef, 64)) return std::nullopt;

        std::uint8_t hasEquip{};
        if (!r.ReadPod(hasEquip)) return std::nullopt;
        impl->equipRef.present = (hasEquip != 0);
        if (impl->equipRef.present) {
            std::uint32_t eqBones{};
            if (!r.ReadPod(eqBones) || eqBones == 0 || eqBones > 512) return std::nullopt;
            impl->equipRef.boneCount = eqBones;
            if (!readIdx(impl->equipRef.headIdx, eqBones) || !readIdx(impl->equipRef.carrierIdx, eqBones)) return std::nullopt;
            for (auto& s : impl->equipRef.sideIdx) {
                if (!readIdx(s.clavicle, eqBones) || !readIdx(s.biceps, eqBones) ||
                    !readIdx(s.forearm, eqBones) || !readIdx(s.wrist, eqBones)) return std::nullopt;
            }
            for (auto& fam : impl->equipRef.frames) {
                std::uint32_t fcount{};
                if (!r.ReadPod(fcount) || fcount == 0 || fcount > 4096) return std::nullopt;
                fam.resize(fcount);
                for (auto& row : fam) {
                    if (!r.ReadPodVec(row, 512) || row.size() != eqBones) return std::nullopt;
                }
            }
        }

        std::uint32_t presetCount{};
        if (!r.ReadPod(presetCount) || presetCount > 4096) return std::nullopt;
        impl->presets.reserve(presetCount);
        for (std::uint32_t p = 0; p < presetCount; ++p) {
            std::string name;
            if (!r.ReadString(name, 256) || name.empty()) return std::nullopt;
            CompiledPreset preset{};
            for (auto& side : preset.curves) {
                for (auto& c : side) {
                    if (!r.ReadCurve(c)) return std::nullopt;
                }
            }
            if (!r.ReadPod(preset.femBaseline)) return std::nullopt;
            if (!r.ReadPodVec(preset.visorReach, 64)) return std::nullopt;
            for (auto& eq : preset.equipOffsets) {
                std::uint8_t present{};
                if (!r.ReadPod(present)) return std::nullopt;
                if (present != 0) {
                    std::array<Curve, 6> arr{};
                    for (auto& c : arr) {
                        if (!r.ReadCurve(c)) return std::nullopt;
                    }
                    eq = std::move(arr);
                }
            }
            impl->presets.emplace(std::move(name), std::move(preset));
        }

        if (r.pos != bytes.size()) return std::nullopt;
        CompiledLibrary out;
        out.m_impl = std::move(impl);
        return out;
    }

    bool UsesBorrowedHelmetModel(std::span<const LibraryMatch> defaults, std::string_view ground,
        std::span<const std::string> wornPaths) noexcept
    {
        if (ground.empty() || wornPaths.empty()) return false;
        bool knownGround = false;
        for (const auto& entry : defaults) {
            if (!SameModelPath(ground, entry.ground)) continue;
            knownGround = true;
            // Some helmets have several variants or extra addons. Keep the
            // dropped model if any selected mesh belongs with it.
            for (const auto& expected : entry.meshes) {
                for (const auto& worn : wornPaths) {
                    if (SameModelPath(worn, expected)) return false;
                }
            }
        }
        return knownGround;
    }

    LibraryMatch ParseLibraryMatch(const Json& j, const CompiledLibrary& library)
    {
        LibraryMatch e;
        e.meshes = NormalizeLibraryPaths(j.at("wornMeshes").get<std::vector<std::string>>());
        if (e.meshes.empty() || e.meshes.size() > 64) throw std::runtime_error("expected one or more worn meshes");
        e.ground = NormalizeModelPath(j.value("ground", ""));
        e.preset = j.value("baseGrip", "constellation-v1");
        if (!library.HasPreset(e.preset)) throw std::runtime_error("unknown baseGrip: " + e.preset);
        e.edit = ReadAdjustment(j);
        if (j.contains("carriedAlignment")) {
            if (!IsValidLibraryMeshPath(e.ground) || IsSuitContainerModel(e.ground))
                throw std::runtime_error("Carried alignment requires an exact ground helmet mesh.");
            e.alignment = j.at("carriedAlignment").get<CarriedAlignment>();
        }
        return e;
    }

    LibraryPackage CompilePackage(const Json& libraryJson)
    {
        if (libraryJson.at("schema") != 1 || libraryJson.at("fps") != kLibraryFps || libraryJson.at("first") != kGripFirstFrame)
            throw std::runtime_error("invalid grip library");
        LibraryPackage pkg;
        pkg.outputNames = libraryJson.at("output").get<std::array<std::string, kOutputBones>>();
        pkg.library = CompileLibrary(libraryJson);
        const auto& labels = libraryJson.at("labels");
        if (!labels.is_object()) throw std::runtime_error("invalid grip library labels");
        for (const auto& [k, v] : labels.items()) {
            pkg.labels.emplace(k, v.get<std::string>());
        }
        const auto& matches = libraryJson.at("matches");
        if (!matches.is_array()) throw std::runtime_error("invalid grip library matches");
        pkg.matches.reserve(matches.size());
        for (const auto& entry : matches) {
            pkg.matches.push_back(ParseLibraryMatch(entry, pkg.library));
        }
        return pkg;
    }

    bool LibraryPackage::Serialize(std::vector<std::uint8_t>& out) const
    {
        if (!library) return false;
        std::vector<std::uint8_t> libBlob;
        if (!library.Serialize(libBlob)) return false;

        out.clear();
        out.reserve(libBlob.size() + 32 * 1024);
        out.insert(out.end(), std::begin(kGripPkgMagic), std::end(kGripPkgMagic));
        WritePod(out, kGripPkgVersion);
        for (const auto& name : outputNames) WriteStr(out, name);
        WritePod(out, static_cast<std::uint32_t>(labels.size()));
        for (const auto& [k, v] : labels) {
            WriteStr(out, k);
            WriteStr(out, v);
        }
        WritePod(out, static_cast<std::uint32_t>(matches.size()));
        for (const auto& e : matches) {
            WritePod(out, static_cast<std::uint32_t>(e.meshes.size()));
            for (const auto& m : e.meshes) WriteStr(out, m);
            WriteStr(out, e.ground);
            WriteStr(out, e.preset);
            WritePod(out, e.edit.hands);
            WritePod(out, e.edit.liftClearanceMm);
            const std::uint8_t flags = (e.edit.wideBrim ? 1U : 0U) | (e.female ? 2U : 0U) | (e.alignment ? 4U : 0U);
            WritePod(out, flags);
            if (e.alignment) {
                WritePod(out, e.alignment->positionMm);
                WritePod(out, e.alignment->rotationDegrees);
            }
        }
        WritePod(out, static_cast<std::uint32_t>(libBlob.size()));
        out.insert(out.end(), libBlob.begin(), libBlob.end());
        return true;
    }

    std::optional<LibraryPackage> LibraryPackage::Deserialize(std::span<const std::uint8_t> bytes)
    {
        BinReader r{ bytes, 0 };
        char magic[4]{};
        std::uint32_t ver{};
        if (!r.ReadPod(magic) || std::memcmp(magic, kGripPkgMagic, 4) != 0 ||
            !r.ReadPod(ver) || ver != kGripPkgVersion) {
            return std::nullopt;
        }
        LibraryPackage pkg;
        for (auto& n : pkg.outputNames) {
            if (!r.ReadString(n, 256) || n.empty()) return std::nullopt;
        }
        std::uint32_t labelCount{};
        if (!r.ReadPod(labelCount) || labelCount > 4096) return std::nullopt;
        for (std::uint32_t i = 0; i < labelCount; ++i) {
            std::string k, v;
            if (!r.ReadString(k, 256) || !r.ReadString(v, 512)) return std::nullopt;
            pkg.labels.emplace(std::move(k), std::move(v));
        }
        std::uint32_t matchCount{};
        if (!r.ReadPod(matchCount) || matchCount > 8192) return std::nullopt;
        pkg.matches.reserve(matchCount);
        for (std::uint32_t i = 0; i < matchCount; ++i) {
            LibraryMatch e{};
            std::uint32_t meshCount{};
            if (!r.ReadPod(meshCount) || meshCount > 256) return std::nullopt;
            e.meshes.resize(meshCount);
            for (auto& m : e.meshes) {
                if (!r.ReadString(m, 1024)) return std::nullopt;
            }
            if (!r.ReadString(e.ground, 1024) || !r.ReadString(e.preset, 256)) return std::nullopt;
            if (!r.ReadPod(e.edit.hands) || !r.ReadPod(e.edit.liftClearanceMm)) return std::nullopt;
            std::uint8_t flags{};
            if (!r.ReadPod(flags)) return std::nullopt;
            e.edit.wideBrim = (flags & 1U) != 0;
            e.female = (flags & 2U) != 0;
            if ((flags & 4U) != 0) {
                CarriedAlignment ca{};
                if (!r.ReadPod(ca.positionMm) || !r.ReadPod(ca.rotationDegrees)) return std::nullopt;
                e.alignment = ca;
            }
            pkg.matches.push_back(std::move(e));
        }
        std::uint32_t libSize{};
        if (!r.ReadPod(libSize) || libSize > bytes.size() - r.pos || r.pos + libSize != bytes.size()) return std::nullopt;
        auto lib = CompiledLibrary::Deserialize(bytes.subspan(r.pos, libSize));
        if (!lib) return std::nullopt;
        pkg.library = std::move(*lib);
        return pkg;
    }

    bool ApplyTetherReachShift(float* const* slots,
                               unsigned count,
                               const std::array<float, 3>& deltaActor,
                               float weight) noexcept
    {
        if (!slots || count < 3 || !slots[0] || !slots[1] || !slots[2] || !std::isfinite(weight) || weight <= 1e-4F) {
            return false;
        }
        const double w = std::clamp(static_cast<double>(weight), 0.0, 1.0);
        const Vec dActor{
            static_cast<double>(deltaActor[0]) * w,
            static_cast<double>(deltaActor[1]) * w,
            static_cast<double>(deltaActor[2]) * w,
        };
        if (!std::isfinite(dActor.x) || !std::isfinite(dActor.y) || !std::isfinite(dActor.z) || Length(dActor) <= 1e-5) {
            return false;
        }

        // Convert actor-root offset (+X right, +Y forward, +Z up) into R_Clavicle's neutral bind frame
        // (R_clav_bind^T * dActor, verified from Starfield human_skeleton.rig).
        const Vec shiftClav{
            +0.98014398 * dActor.x - 0.09204453 * dActor.y + 0.17562900 * dActor.z,
            +0.08894581 * dActor.x + 0.99571123 * dActor.y + 0.02545179 * dActor.z,
            -0.17721847 * dActor.x - 0.00932495 * dActor.y + 0.98412735 * dActor.z,
        };

        Pose b{}, f{}, wr{};
        if (!ReadPose(slots[0], b) || !ReadPose(slots[1], f) || !ReadPose(slots[2], wr)) return false;

        const Pose upper = b;
        const Pose lower = upper * f;
        const Pose wrist = lower * wr;
        const double a = Length(lower.p - upper.p);
        const double bLen = Length(wrist.p - lower.p);
        if (!std::isfinite(a) || !std::isfinite(bLen) || a < 1e-4 || bLen < 1e-4) return false;

        Vec targetP = wrist.p + shiftClav;
        const double maxReach = (a + bLen) * 0.97;
        const double dist = Length(targetP - upper.p);
        if (dist > maxReach && dist > 1e-6) {
            targetP = upper.p + (targetP - upper.p) * (maxReach / dist);
        }

        ArmPoses solved{};
        Pose ikDelta{ Q{}, targetP - wrist.p };
        if (!TrySolveArm({ upper, lower, wrist }, solved, ikDelta)) return false;

        WriteQ(slots[0], Normalized(solved.upper.q));
        WriteQ(slots[1], Normalized(solved.upper.q.Inverse() * solved.lower.q));
        WriteQ(slots[2], Normalized(solved.lower.q.Inverse() * solved.wrist.q));
        return true;
    }
} // namespace SuitProtocol::Grip
