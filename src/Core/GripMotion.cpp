#include "Core/GripMotion.h"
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
        // Prototype scapulohumeral shoulder relief for Lin 3P equip's +8 cm clearance apex (F24..F71).
        // Mirrors refine_helmet_clearance.py's smoothstep envelope so endpoints and seated fit stay exact;
        // once tuned in-game, bake these values back into refine_helmet_clearance.py and the shipped AFs.
        constexpr double kLinApexClavicleLiftDeg = 12.0;
        constexpr double kLinApexClavicleProtractDeg = 6.0;
        constexpr double kLinApexClavicleRollDeg = 20.0;
        constexpr double kLinApexElbowPoleDropDeg = 12.0;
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
        Pose SolveArm(ArmPoses in, ArmPoses& out, Pose delta, double poleRollRad = 0.0)
        {
            const auto shoulder = in.upper.p, elbow = in.lower.p;
            auto target = delta * in.wrist;
            const double a = Length(elbow - shoulder), b = Length(in.wrist.p - elbow);
            const auto dir = Unit(target.p - shoulder), old = Unit(in.wrist.p - shoulder);
            // Clamp an author's extreme nudge to reachable limb length.
            const double distance = std::clamp(Length(target.p - shoulder), std::abs(a - b) + 1.e-5, a + b - 1.e-5);
            target.p = shoulder + dir * distance;
            delta.p = target.p - delta.q * in.wrist.p;
            auto pole = Unit(Swing(old, dir) * ((elbow - shoulder) - old * Dot(elbow - shoulder, old)));
            if (std::abs(poleRollRad) > 1.e-9) pole = Unit(Turn(dir, poleRollRad) * pole);
            const double travel = (a * a - b * b + distance * distance) / (2 * distance);
            const auto e = shoulder + dir * travel + pole * std::sqrt(std::max(0., a * a - travel * travel));
            const auto oldU = Unit(elbow - shoulder), newU = Unit(e - shoulder);
            const auto oldL = Unit(in.wrist.p - elbow), newL = Unit(target.p - e);
            const Q swingU = Swing(oldU, newU);
            if (std::abs(poleRollRad) > 1.e-9) {
                // Keep the elbow hinge axis aligned with the new arm plane so forearm twist stays unchanged.
                const Vec nOld = Cross(oldU, oldL), nNew = Cross(newU, newL);
                if (Length(nOld) > 1.e-6 && Length(nNew) > 1.e-6) {
                    const Vec nSw = swingU * Unit(nOld), nTgt = Unit(nNew);
                    const double rollAngle = std::atan2(Dot(newU, Cross(nSw, nTgt)), std::clamp(Dot(nSw, nTgt), -1.0, 1.0));
                    const Q upperStep = Normalized(Turn(newU, rollAngle) * swingU);
                    out.upper = { Normalized(upperStep * in.upper.q), shoulder };
                    const Q lowerPre = Normalized(upperStep * in.lower.q);
                    out.lower = { Normalized(Swing(upperStep * oldL, newL) * lowerPre), e };
                    out.wrist = target;
                    return delta;
                }
            }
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
        Q MixRotation(Q a, Q b, double weight)
        {
            const double t = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0 ? -weight : weight;
            return Normalized(
                { (1 - weight) * a.w + t * b.w, (1 - weight) * a.x + t * b.x, (1 - weight) * a.y + t * b.y, (1 - weight) * a.z + t * b.z });
        }
        Q GripQ(const std::array<double, 4>& r)
        {
            return Normalized({ r[0], r[1], r[2], r[3] });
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
            return MixRotation(GripQ(deltas[i][joint]), GripQ(deltas[j][joint]), t);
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
        std::vector<EquipFrame> PrepareEquip(EquipClip family, const Json* keys, const Json& reference, const std::vector<std::string>& bones,
                                             const std::array<Pose, 2>& crownPose, const std::array<double, 2>& crownLateralDelta,
                                             std::vector<std::array<std::array<double, 4>, kArmBones>>* equipDeltasOut = nullptr)
        {
            std::array<Curve, 6> curves;
            if (keys) {
                for (const auto& row : *keys) {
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
            }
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
            if (equipDeltasOut) {
                equipDeltasOut->clear();
                equipDeltasOut->reserve(reference.size());
            }
            for (const auto& row : reference) {
                const auto f = static_cast<double>(result.size());
                ReadReferencePose(row, w);
                out = w;
                auto& frame = result.emplace_back();
                // Lin shares the removal crown grasp during lift and seat (F40-F74);
                // Heller grips the lower rim (F32-F74) and receives the helmet's lateral width delta.
                const double carry = family == EquipClip::Lin
                    ? Smooth((f - 28.0) / 12.0) * Smooth((82.0 - f) / 8.0)
                    : Smooth((f - 20.0) / 12.0) * Smooth((82.0 - f) / 8.0);
                // Matches refine_helmet_clearance.py's smoothstep lift envelope (F24..F71) on Lin 3P equip.
                const double apex = family == EquipClip::Lin
                    ? Smooth((f - 24.0) / 18.0) * Smooth((71.0 - f) / 11.0)
                    : 0.0;
                frame.fingerWeight = carry;
                for (size_t s = 0; s < 2; ++s) {
                    const auto& idx = sideIdx[s];
                    const auto i = s * 3;
                    Vec mm{};
                    if (keys) mm = Vec{ curves[i].At(f), curves[i + 1].At(f), curves[i + 2].At(f) } * (1.0 - carry);
                    const bool hasOffset = Length(mm) > 1.e-6;
                    if (carry > 0 || hasOffset || apex > 0) {
                        frame.active[s] = true;
                        Pose baseWrist = w[idx.wrist];
                        if (hasOffset) baseWrist.p = baseWrist.p + w[headIdx].q * (mm * .001);
                        Pose target = baseWrist;
                        if (carry > 0) {
                            if (family == EquipClip::Lin) {
                                const Pose crownTarget = w[carrierIdx] * crownPose[s];
                                target = { MixRotation(baseWrist.q, crownTarget.q, carry),
                                           baseWrist.p + (crownTarget.p - baseWrist.p) * carry };
                            } else {
                                target.p = target.p + w[carrierIdx].q * Vec{ crownLateralDelta[s] * carry, 0.0, 0.0 };
                            }
                        }
                        ArmPoses armIn{ w[idx.biceps], w[idx.forearm], w[idx.wrist] };
                        double poleRollRad = 0.0;
                        if (apex > 0) {
                            const double sideSign = s ? 1.0 : -1.0;
                            const Q liftQ = Turn({ 0.0, -1.0, 0.0 }, kLinApexClavicleLiftDeg * apex * kRadians);
                            const Q protractQ = Turn({ 0.0, 0.0, 1.0 }, sideSign * kLinApexClavicleProtractDeg * apex * kRadians);
                            const Q rollQ = Turn({ 1.0, 0.0, 0.0 }, sideSign * kLinApexClavicleRollDeg * apex * kRadians);
                            const Q clavDeltaLocal = Normalized(liftQ * protractQ * rollQ);
                            frame.clavicles[s] = { clavDeltaLocal.w, clavDeltaLocal.x, clavDeltaLocal.y, clavDeltaLocal.z };
                            const Pose newClav{ Normalized(w[idx.clavicle].q * clavDeltaLocal), w[idx.clavicle].p };
                            out[idx.clavicle] = newClav;
                            // Carry the arm rigidly with the shrugged clavicle so upper/lower bone lengths stay exact.
                            const Pose clavWorldDelta = newClav * w[idx.clavicle].Inverse();
                            armIn = { clavWorldDelta * w[idx.biceps], clavWorldDelta * w[idx.forearm], clavWorldDelta * w[idx.wrist] };
                            poleRollRad = sideSign * kLinApexElbowPoleDropDeg * apex * kRadians;
                        }
                        ArmPoses armOut{};
                        SolveArm(armIn, armOut, target * armIn.wrist.Inverse(), poleRollRad);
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
                    if (equipDeltasOut) {
                        auto& deltaRow = s == 0 ? equipDeltasOut->emplace_back() : equipDeltasOut->back();
                        if (!hasOffset) {
                            for (size_t k = 0; k < 3; ++k) deltaRow[i + k] = { 1.0, 0.0, 0.0, 0.0 };
                        } else {
                            // First-person playback performs its own crown-carry IK and uses its own 1P clavicle,
                            // so keep equipFirstPersonDeltas offset-only from the un-shrugged base pose.
                            ArmPoses offsetArm{};
                            SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, offsetArm,
                                { {}, w[headIdx].q * (mm * .001) });
                            const std::array<Pose, 3> offsetPoses{ offsetArm.upper, offsetArm.lower, offsetArm.wrist };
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
                const auto c = out[sideIdx[1].wrist].Inverse() * w[carrierIdx];
                const auto cq = Normalized(c.q);
                frame.carrier = { { cq.w, cq.x, cq.y, cq.z }, { c.p.x, c.p.y, c.p.z } };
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
        std::array<std::array<Curve, 21>, 2> curves;
        std::array<double, 2> femBaseline{};
        for (size_t s = 0; s < 2; ++s) {
            const char* side = s ? "R" : "L";
            auto& c = curves[s];
            for (const auto& key : preset.at("keys"))
                for (size_t i = 0; i < 21; ++i) {
                    c[i].x.push_back(key.at("frame"));
                    c[i].y.push_back(key.at(side).at(i));
                }
            for (auto& curve : c) curve.Finish();
            if (female && preset.contains("femaleOutwardClearanceMm")) {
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
                femBaseline[s] = std::max(0.0, femClr.At(62.0) - maleClr.At(62.0));
            }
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
        if (reference.size() != kGripFrames) throw std::runtime_error("unexpected grip reference frame count");
        // Solve the grounded surface-contact grasp at F62 (last worn frame, before
        // any lift drift). Both wrists and all 20 finger joints lock to this pose
        // in carried-helmet space throughout the two-handed lift in 3P and 1P.
        std::vector<Pose> w(names.size()), out(names.size());
        ReadReferencePose(reference.at(62 - kGripFirstFrame), w);
        out = w;
        std::array<Pose, 2> crownPose{};
        std::array<Vec, 2> crownNormalHelmet{};
        std::array<double, 2> crownLateralDelta{};
        for (size_t s = 0; s < 2; ++s) {
            Hand key{};
            for (size_t i = 0; i < 21; ++i) key[i] = curves[s][i].At(62.0) + edit.hands[s][i];
            key[2] -= femBaseline[s];
            SolveHand(w, out, headIdx, sideIdx[s], key);
            crownPose[s] = w[carrierIdx].Inverse() * out[sideIdx[s].wrist];
            const auto cq = Normalized(crownPose[s].q);
            motion->crown[s] = { { cq.w, cq.x, cq.y, cq.z }, { crownPose[s].p.x, crownPose[s].p.y, crownPose[s].p.z } };
            crownNormalHelmet[s] = w[carrierIdx].q.Inverse() * PalmNormal(w, headIdx, sideIdx[s]);
            const auto baseCrown = w[carrierIdx].Inverse() * w[sideIdx[s].wrist];
            crownLateralDelta[s] = crownPose[s].p.x - baseCrown.p.x;
        }
        for (size_t i = kArmBones; i < kShellBone; ++i) {
            const auto q = Normalized(out[parentIdx[i]].q.Inverse() * out[outputIdx[i]].q);
            motion->crownFingers[i - kArmBones] = { q.w, q.x, q.y, q.z };
        }
        motion->frames.reserve(reference.size());
        motion->removeFirstPersonDeltas.reserve(reference.size());
        for (const auto& row : reference) {
            const double f = kGripFirstFrame + static_cast<double>(motion->frames.size());
            const double approach = Smooth((f - kGripFirstFrame) / 10);
            ReadReferencePose(row, w);
            out = w;
            auto& frame = motion->frames.emplace_back();
            auto& fpDelta = motion->removeFirstPersonDeltas.emplace_back();
            if (f <= 62.0) {
                for (size_t s = 0; s < 2; ++s) {
                    Hand key{};
                    for (size_t i = 0; i < 21; ++i) key[i] = curves[s][i].At(f) + approach * edit.hands[s][i];
                    key[2] -= femBaseline[s] * approach;
                    SolveHand(w, out, headIdx, sideIdx[s], key);
                }
                for (size_t i = 0; i < outputIdx.size(); ++i) {
                    const auto p = out[parentIdx[i]].Inverse() * out[outputIdx[i]];
                    const auto q = Normalized(p.q);
                    frame[i] = { { q.w, q.x, q.y, q.z }, { p.p.x, p.p.y, p.p.z } };
                }
            } else {
                // Hold the helmet-space grasp rigidly through F79, then blend smoothly
                // back to the base clip by F87 so F87 -> F88 has zero pop.
                const double lock = Smooth((kGripLastFrame - f) / 8.0);
                const double liftCurve = Smooth((f - 62.0) / 5.0) * Smooth((kGripLastFrame - f) / 9.0);
                for (size_t s = 0; s < 2; ++s) {
                    const auto& idx = sideIdx[s];
                    Pose target = w[carrierIdx] * crownPose[s];
                    if (edit.liftClearanceMm[s] > 0)
                        target.p = target.p - (w[carrierIdx].q * crownNormalHelmet[s]) * (edit.liftClearanceMm[s] * 0.001 * liftCurve);
                    const Pose blended{ MixRotation(w[idx.wrist].q, target.q, lock),
                                        w[idx.wrist].p + (target.p - w[idx.wrist].p) * lock };
                    ArmPoses armOut{};
                    SolveArm({ w[idx.biceps], w[idx.forearm], w[idx.wrist] }, armOut, blended * w[idx.wrist].Inverse());
                    out[idx.biceps] = armOut.upper;
                    out[idx.forearm] = armOut.lower;
                    out[idx.wrist] = armOut.wrist;
                }
                for (size_t i = 0; i < outputIdx.size(); ++i) {
                    if (i >= kArmBones && i < kShellBone) {
                        const auto baseLocal = w[parentIdx[i]].Inverse() * w[outputIdx[i]];
                        const auto q = MixRotation(Normalized(baseLocal.q), GripQ(motion->crownFingers[i - kArmBones]), lock);
                        frame[i] = { { q.w, q.x, q.y, q.z }, { baseLocal.p.x, baseLocal.p.y, baseLocal.p.z } };
                    } else {
                        const auto p = out[parentIdx[i]].Inverse() * out[outputIdx[i]];
                        const auto q = Normalized(p.q);
                        frame[i] = { { q.w, q.x, q.y, q.z }, { p.p.x, p.p.y, p.p.z } };
                    }
                }
            }
            for (size_t i = 0; i < kShellBone; ++i) {
                const auto origQ = Normalized(w[parentIdx[i]].q.Inverse() * w[outputIdx[i]].q);
                const auto dq = Normalized(origQ.Inverse() * GripQ(frame[i].rotation));
                fpDelta[i] = { dq.w, dq.x, dq.y, dq.z };
            }
        }
        if (!motion->visorReach.empty() && lib.contains("visorReachReference")) {
            const auto& vrRef = lib.at("visorReachReference");
            const int vrFirst = vrRef.at("first").get<int>();
            const auto& vrFrames = vrRef.at("frames");
            constexpr size_t kReachRefFrames = static_cast<size_t>(kGripFirstFrame - kFirstPersonRouteOffset + 1);
            if (vrFirst != kFirstPersonRouteOffset || vrFrames.size() != kReachRefFrames)
                throw std::runtime_error("unexpected visor reach reference window");
            const int reachStart = kGripFirstFrame + 1 - static_cast<int>(motion->visorReach.size());
            motion->visorReachFirstPersonDeltas.resize(kReachRefFrames);
            for (size_t k = 0; k < kReachRefFrames; ++k) {
                const int src = kFirstPersonRouteOffset + static_cast<int>(k);
                for (size_t j = 0; j < kArmBones; ++j) {
                    if (src >= reachStart) {
                        const auto& r = vrFrames.at(k).at(j);
                        const auto origQ = Normalized({ r.at(0), r.at(1), r.at(2), r.at(3) });
                        const auto fitQ = GripQ(motion->visorReach.at(static_cast<size_t>(src - reachStart))[j]);
                        const auto dq = Normalized(origQ.Inverse() * fitQ);
                        motion->visorReachFirstPersonDeltas[k][j] = { dq.w, dq.x, dq.y, dq.z };
                    } else {
                        motion->visorReachFirstPersonDeltas[k][j] = { 1.0, 0.0, 0.0, 0.0 };
                    }
                }
            }
        }
        if (lib.contains("equipReference")) {
            const auto& ref = lib.at("equipReference");
            const auto bones = ref.at("bones").get<std::vector<std::string>>();
            const Json* offsets = preset.contains("equipOffsets") ? &preset.at("equipOffsets") : nullptr;
            for (auto family : { EquipClip::Lin, EquipClip::Heller }) {
                const auto name = family == EquipClip::Lin ? "lin" : "heller";
                const Json* keys = offsets && offsets->contains(name) ? &offsets->at(name) : nullptr;
                motion->equip[static_cast<size_t>(family)] = PrepareEquip(
                    family, keys, ref.at(name), bones, crownPose, crownLateralDelta,
                    family == EquipClip::Lin ? &motion->equipFirstPersonDeltas : nullptr);
            }
        }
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
        float* const* outSlots = slots + 2;
        for (size_t side = 0; side < 2; ++side) {
            if (!a.active[side] && !b.active[side]) continue;
            const auto first = side * 3;
            if (!outSlots[first] || !outSlots[first + 1] || !outSlots[first + 2] || (side && !outSlots[kShellBone])) continue;
            if (slots[side]) {
                Q baseClav{};
                if (ReadRotation(slots[side], baseClav)) {
                    const Q clavDelta = MixRotation(GripQ(a.clavicles[side]), GripQ(b.clavicles[side]), t);
                    if (std::abs(clavDelta.w) < 1.0 - 1.e-9) WriteQ(slots[side], Normalized(baseClav * clavDelta));
                }
            }
            for (size_t j = first; j < first + 3; ++j) WriteRotation(outSlots[j], a.arms[j], b.arms[j], t);
            if (side) {
                WriteRotation(outSlots[kShellBone], a.carrier.rotation, b.carrier.rotation, t);
                for (size_t k = 0; k < 3; ++k)
                    outSlots[kShellBone][12 + k] = float((1 - t) * a.carrier.position[k] + t * b.carrier.position[k]);
            }
        }
        const double fw = (1 - t) * a.fingerWeight + t * b.fingerWeight;
        if (fw > 1.e-6) {
            for (size_t n = kArmBones; n < kShellBone; ++n) {
                if (!outSlots[n]) continue;
                const auto& cf = crownFingers[n - kArmBones];
                const Q target{ cf[0], cf[1], cf[2], cf[3] };
                Q base{};
                if (fw < 1.0 - 1.e-6 && ReadRotation(outSlots[n], base)) WriteQ(outSlots[n], MixRotation(base, target, fw));
                else WriteQ(outSlots[n], target);
            }
        }
    }
    void Motion::ApplyFirstPerson(float seconds, bool equipClip, float* const* slots, unsigned count) const noexcept
    {
        if (count != kFirstPersonBones || !slots || !std::isfinite(seconds) || frames.size() != kGripFrames ||
            std::any_of(slots, slots + count, [](const float* slot) { return !slot; }))
            return;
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

        if (equipClip && carryL == 0.0 && (equipFirstPersonDeltas.empty() || src > double(equipFirstPersonDeltas.size() - 1))) return;

        std::array<Pose, 2> clavicles{};
        if (!ReadPose(slots[0], clavicles[0]) || !ReadPose(slots[1], clavicles[1])) return;
        std::array<Pose, kOutputBones> base{}, pose{};
        for (size_t j = 0; j < kOutputBones; ++j)
            if (!ReadPose(slots[2 + j], base[j])) return;
        pose = base;

        for (size_t j = 0; j < kShellBone; ++j) {
            if (equipClip) {
                if (j < kArmBones && !equipFirstPersonDeltas.empty() && src <= double(equipFirstPersonDeltas.size() - 1)) {
                    pose[j].q = Normalized(base[j].q * SampleDelta(equipFirstPersonDeltas, src, j));
                }
            } else if (src >= kGripFirstFrame && src <= kGripLastFrame && removeFirstPersonDeltas.size() == kGripFrames) {
                pose[j].q = Normalized(base[j].q * SampleDelta(removeFirstPersonDeltas, src - kGripFirstFrame, j));
            } else if (j < kArmBones && src >= kFirstPersonRouteOffset && src < kGripFirstFrame && !visorReachFirstPersonDeltas.empty()) {
                pose[j].q = Normalized(base[j].q * SampleDelta(visorReachFirstPersonDeltas, src - kFirstPersonRouteOffset, j));
            }
            if (j >= kArmBones) {
                const double fingerCarry = j < kArmBones + kFingerBones / 2 ? carryL : carryR;
                if (fingerCarry > 0.0) pose[j].q = MixRotation(pose[j].q, GripQ(crownFingers[j - kArmBones]), fingerCarry);
            }
        }

        // L_Clavicle and R_Clavicle share C_Chest as their parent, so C_Chest's world
        // transform cancels identically in rigid two-bone IK and relative shell compensation.
        const Pose shell = clavicles[1] * base[3] * base[4] * base[5] * base[kShellBone];
        Pose right{};
        for (size_t side = 0; side < 2; ++side) {
            const size_t first = side * 3;
            const double carry = side ? carryR : carryL;
            Pose parent = clavicles[side];
            const Pose upper = parent * pose[first];
            const Pose lower = upper * pose[first + 1];
            const Pose wrist = lower * pose[first + 2];
            if (carry > 0.0) {
                const auto& grip = crown[side];
                const auto& p = grip.position;
                Pose target = shell * Pose{ GripQ(grip.rotation), { p[0], p[1], p[2] } };
                target.q = MixRotation(wrist.q, target.q, carry);
                target.p = wrist.p + (target.p - wrist.p) * carry;
                ArmPoses solved{};
                try {
                    SolveArm({ upper, lower, wrist }, solved, target * wrist.Inverse());
                } catch (...) {
                    return;
                }
                for (auto [j, bonePose] : { std::pair{ first, &solved.upper }, { first + 1, &solved.lower }, { first + 2, &solved.wrist } }) {
                    pose[j].q = Normalized(parent.q.Inverse() * bonePose->q);
                    parent = *bonePose;
                }
            } else {
                parent = wrist;
            }
            if (side) right = parent;
        }
        pose[kShellBone] = right.Inverse() * shell;

        for (size_t j = 0; j < kShellBone; ++j) WriteQ(slots[2 + j], pose[j].q);
        WriteQ(slots[2 + kShellBone], pose[kShellBone].q);
        slots[2 + kShellBone][12] = float(pose[kShellBone].p.x);
        slots[2 + kShellBone][13] = float(pose[kShellBone].p.y);
        slots[2 + kShellBone][14] = float(pose[kShellBone].p.z);
    }

} // namespace SuitProtocol::Grip
