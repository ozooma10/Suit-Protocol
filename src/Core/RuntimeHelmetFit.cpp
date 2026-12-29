#include "Core/RuntimeHelmetFit.h"
#include "Core/StarfieldNif.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>

namespace SuitProtocol::Grip
{
    namespace
    {
        using Detail::BinaryReader;
        using Detail::IsFinite3;
        using Vec3 = std::array<double, 3>;
        using Mat3 = std::array<double, 9>;

        struct Rigid4
        {
            Mat3 r{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            Vec3 t{};
        };

        // Baked Constellation headFromGround (authoring/helmet-model-fits.json).
        constexpr Rigid4 kConstellationRef{
            .r = {
                -6.439019316301832e-05, -0.40250033619469944,  0.915419835494652,
                -2.0934794929842424e-05, 0.9154198377343327,   0.40250033570691923,
                -0.9999999977078184,     6.752947833661924e-06, -6.737032217453477e-05
            },
            .t = { -0.0874734312872034, -0.038461296063351726, 6.516261832399028e-06 }
        };

        bool EqualNoCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            }
            return true;
        }

        bool IsFinite(const Vec3& v) noexcept
        {
            return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
        }

        bool IsFinite(const Mat3& m) noexcept
        {
            for (double v : m)
                if (!std::isfinite(v)) return false;
            return true;
        }

        Vec3 MatVec(const Mat3& m, const Vec3& v) noexcept
        {
            return {
                m[0] * v[0] + m[1] * v[1] + m[2] * v[2],
                m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
                m[6] * v[0] + m[7] * v[1] + m[8] * v[2],
            };
        }

        Vec3 MatTVec(const Mat3& m, const Vec3& v) noexcept
        {
            return {
                m[0] * v[0] + m[3] * v[1] + m[6] * v[2],
                m[1] * v[0] + m[4] * v[1] + m[7] * v[2],
                m[2] * v[0] + m[5] * v[1] + m[8] * v[2],
            };
        }

        Mat3 Transpose(const Mat3& m) noexcept
        {
            return { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
        }

        Mat3 Mul(const Mat3& a, const Mat3& b) noexcept
        {
            Mat3 out{};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
            return out;
        }

        double Det(const Mat3& m) noexcept
        {
            return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
        }

        Rigid4 Compose(const Rigid4& a, const Rigid4& b) noexcept
        {
            const auto bt = MatVec(a.r, b.t);
            return { Mul(a.r, b.r), { a.t[0] + bt[0], a.t[1] + bt[1], a.t[2] + bt[2] } };
        }

        Rigid4 Inverse(const Rigid4& a) noexcept
        {
            const auto rt = Transpose(a.r);
            const auto nt = MatVec(rt, { -a.t[0], -a.t[1], -a.t[2] });
            return { rt, nt };
        }

        double RotationAngleRad(const Mat3& r) noexcept
        {
            const double tr = std::clamp((r[0] + r[4] + r[8] - 1.0) * 0.5, -1.0, 1.0);
            return std::acos(tr);
        }

        // Cyclic Jacobi eigensolver for small symmetric NxN matrices.
        template <std::size_t N>
        void JacobiEigen(std::array<std::array<double, N>, N> a,
                         std::array<double, N>& evals,
                         std::array<std::array<double, N>, N>& evecs) noexcept
        {
            evecs = {};
            for (std::size_t i = 0; i < N; ++i) evecs[i][i] = 1.0;

            for (int sweep = 0; sweep < 40; ++sweep) {
                double off = 0.0;
                for (std::size_t p = 0; p < N; ++p)
                    for (std::size_t q = p + 1; q < N; ++q) off += std::abs(a[p][q]);
                if (off < 1e-15) break;

                for (std::size_t p = 0; p < N; ++p) {
                    for (std::size_t q = p + 1; q < N; ++q) {
                        const double apq = a[p][q];
                        if (std::abs(apq) < 1e-16) continue;
                        const double tau = (a[q][q] - a[p][p]) / (2.0 * apq);
                        const double t = tau >= 0.0
                            ? 1.0 / (tau + std::sqrt(1.0 + tau * tau))
                            : -1.0 / (-tau + std::sqrt(1.0 + tau * tau));
                        const double c = 1.0 / std::sqrt(1.0 + t * t);
                        const double s = t * c;

                        const double app = a[p][p] - t * apq;
                        const double aqq = a[q][q] + t * apq;
                        a[p][p] = app;
                        a[q][q] = aqq;
                        a[p][q] = a[q][p] = 0.0;

                        for (std::size_t r = 0; r < N; ++r) {
                            if (r == p || r == q) continue;
                            const double arp = a[r][p];
                            const double arq = a[r][q];
                            a[r][p] = a[p][r] = c * arp - s * arq;
                            a[r][q] = a[q][r] = s * arp + c * arq;
                        }
                        for (std::size_t r = 0; r < N; ++r) {
                            const double vp = evecs[r][p];
                            const double vq = evecs[r][q];
                            evecs[r][p] = c * vp - s * vq;
                            evecs[r][q] = s * vp + c * vq;
                        }
                    }
                }
            }
            for (std::size_t i = 0; i < N; ++i) evals[i] = a[i][i];
        }

        // Exact global optimal proper rotation R in SO(3) maximizing trace(R * H)
        // via Horn's 4x4 quaternion eigendecomposition.
        Mat3 HornRotation(const Mat3& h) noexcept
        {
            const double h00 = h[0], h01 = h[1], h02 = h[2];
            const double h10 = h[3], h11 = h[4], h12 = h[5];
            const double h20 = h[6], h21 = h[7], h22 = h[8];

            std::array<std::array<double, 4>, 4> n{ {
                { h00 + h11 + h22, h12 - h21,        h20 - h02,        h01 - h10 },
                { h12 - h21,       h00 - h11 - h22,  h01 + h10,        h20 + h02 },
                { h20 - h02,       h01 + h10,       -h00 + h11 - h22,  h12 + h21 },
                { h01 - h10,       h20 + h02,        h12 + h21,       -h00 - h11 + h22 }
            } };

            std::array<double, 4> evals{};
            std::array<std::array<double, 4>, 4> evecs{};
            JacobiEigen<4>(n, evals, evecs);

            std::size_t best = 0;
            for (std::size_t i = 1; i < 4; ++i)
                if (evals[i] > evals[best]) best = i;

            double w = evecs[0][best], x = evecs[1][best], y = evecs[2][best], z = evecs[3][best];
            const double norm = std::sqrt(w * w + x * x + y * y + z * z);
            if (!std::isfinite(norm) || norm < 1e-12) return { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            w /= norm;
            x /= norm;
            y /= norm;
            z /= norm;

            return {
                1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z),       2.0 * (x * z + w * y),
                2.0 * (x * y + w * z),       1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x),
                2.0 * (x * z - w * y),       2.0 * (y * z + w * x),       1.0 - 2.0 * (x * x + y * y)
            };
        }

        // Nearest proper rotation in SO(3) to M (maximizes trace(R * M^T)).
        Mat3 Orthonormalize(const Mat3& m) noexcept
        {
            return HornRotation(Transpose(m));
        }

        bool IsNearProperRotation(const Mat3& m) noexcept
        {
            if (!IsFinite(m)) return false;
            const double det = Det(m);
            if (!std::isfinite(det) || det < 0.90 || det > 1.10) return false;
            const auto rtr = Mul(Transpose(m), m);
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    if (std::abs(rtr[r * 3 + c] - (r == c ? 1.0 : 0.0)) > 0.05) return false;
            return true;
        }

        // Compute optimal rigid transform mapping getSrc(i) -> getDst(i) for i in [0, n).
        template <class GetSrc, class GetDst>
        Rigid4 SolveKabschImpl(std::size_t n, GetSrc&& getSrc, GetDst&& getDst) noexcept
        {
            if (n < 3) return {};
            Vec3 sc{}, dc{};
            for (std::size_t i = 0; i < n; ++i) {
                const auto& s = getSrc(i);
                const auto& d = getDst(i);
                sc[0] += s[0]; sc[1] += s[1]; sc[2] += s[2];
                dc[0] += d[0]; dc[1] += d[1]; dc[2] += d[2];
            }
            const double invN = 1.0 / static_cast<double>(n);
            for (int k = 0; k < 3; ++k) {
                sc[k] *= invN;
                dc[k] *= invN;
            }
            Mat3 h{};
            for (std::size_t i = 0; i < n; ++i) {
                const auto& s = getSrc(i);
                const auto& d = getDst(i);
                const double px = s[0] - sc[0], py = s[1] - sc[1], pz = s[2] - sc[2];
                const double qx = d[0] - dc[0], qy = d[1] - dc[1], qz = d[2] - dc[2];
                h[0] += px * qx; h[1] += px * qy; h[2] += px * qz;
                h[3] += py * qx; h[4] += py * qy; h[5] += py * qz;
                h[6] += pz * qx; h[7] += pz * qy; h[8] += pz * qz;
            }
            const Mat3 r = HornRotation(h);
            const Vec3 rsc = MatVec(r, sc);
            return { r, { dc[0] - rsc[0], dc[1] - rsc[1], dc[2] - rsc[2] } };
        }

        // Compute optimal rigid transform mapping src[i] -> dst[i].
        Rigid4 SolveKabsch(std::span<const std::array<float, 3>> src,
                           std::span<const std::array<float, 3>> dst) noexcept
        {
            return SolveKabschImpl(std::min(src.size(), dst.size()),
                [&](std::size_t i) -> const auto& { return src[i]; },
                [&](std::size_t i) -> const auto& { return dst[i]; });
        }

        // Compute principal axes (columns sorted by ascending eigenvalue) of a point cloud.
        Mat3 PrincipalAxes(std::span<const std::array<float, 3>> pts) noexcept
        {
            if (pts.size() < 3) {
                return { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            }
            Vec3 mean{};
            for (const auto& p : pts)
                for (int k = 0; k < 3; ++k) mean[k] += p[k];
            const double invN = 1.0 / static_cast<double>(pts.size());
            for (int k = 0; k < 3; ++k) mean[k] *= invN;

            std::array<std::array<double, 3>, 3> cov{};
            for (const auto& p : pts) {
                const double d[3]{ p[0] - mean[0], p[1] - mean[1], p[2] - mean[2] };
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) cov[r][c] += d[r] * d[c];
            }
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) cov[r][c] *= invN;

            std::array<double, 3> evals{};
            std::array<std::array<double, 3>, 3> evecs{};
            JacobiEigen<3>(cov, evals, evecs);

            std::array<std::size_t, 3> order{ 0, 1, 2 };
            std::ranges::sort(order, [&](std::size_t a, std::size_t b) { return evals[a] < evals[b]; });
            Mat3 axes{};
            for (std::size_t col = 0; col < 3; ++col) {
                for (std::size_t row = 0; row < 3; ++row) axes[row * 3 + col] = evecs[row][order[col]];
            }
            if (Det(axes) < 0.0) {
                for (std::size_t row = 0; row < 3; ++row) axes[row * 3 + 2] = -axes[row * 3 + 2];
            }
            return axes;
        }

        struct CloudBounds
        {
            std::array<float, 3> low{};
            std::array<float, 3> high{};
            Vec3 mean{};
        };

        CloudBounds ComputeBounds(std::span<const std::array<float, 3>> pts) noexcept
        {
            CloudBounds b{};
            if (pts.empty()) return b;
            b.low = pts[0];
            b.high = pts[0];
            for (const auto& p : pts) {
                for (int k = 0; k < 3; ++k) {
                    b.low[k] = std::min(b.low[k], p[k]);
                    b.high[k] = std::max(b.high[k], p[k]);
                    b.mean[k] += p[k];
                }
            }
            const double invN = 1.0 / static_cast<double>(pts.size());
            for (int k = 0; k < 3; ++k) b.mean[k] *= invN;
            return b;
        }

        bool HasValid3DSpread(std::span<const std::array<float, 3>> pts, const CloudBounds& b,
                              float minSpan = 0.02F, float maxSpan = 1.50F) noexcept
        {
            int wideAxes = 0;
            int longestAxis = 0;
            for (int k = 0; k < 3; ++k) {
                const float span = b.high[k] - b.low[k];
                if (!std::isfinite(span) || span > maxSpan) return false;
                if (span >= minSpan) ++wideAxes;
                if (span > b.high[longestAxis] - b.low[longestAxis]) longestAxis = k;
            }
            if (wideAxes < 2) return false;
            // A diagonal line can span all three AABB axes while leaving the
            // rotation about the line undetermined. Require support at least
            // 1 mm off the line through the extremes of the widest axis.
            const auto ends = std::ranges::minmax_element(pts, {}, [longestAxis](const auto& p) { return p[longestAxis]; });
            const auto& a = *ends.min;
            const auto& z = *ends.max;
            const Vec3 d{ z[0] - a[0], z[1] - a[1], z[2] - a[2] };
            const double threshold = 1.e-6 * (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            return std::ranges::any_of(pts, [&](const auto& p) {
                const Vec3 v{ p[0] - a[0], p[1] - a[1], p[2] - a[2] };
                const double x = d[1] * v[2] - d[2] * v[1];
                const double y = d[2] * v[0] - d[0] * v[2];
                const double zCross = d[0] * v[1] - d[1] * v[0];
                return x * x + y * y + zCross * zCross >= threshold;
            });
        }

        std::vector<std::array<float, 3>> VoxelDownsample(std::span<const std::array<float, 3>> pts, float cellSize, std::size_t maxPoints = 0)
        {
            std::vector<std::array<float, 3>> out;
            if (pts.empty() || cellSize <= 0.0F) return out;
            const float inv = 1.0F / cellSize;
            struct KeyedIndex
            {
                std::uint64_t key;
                std::uint32_t idx;
            };
            std::vector<KeyedIndex> keyed;
            keyed.reserve(pts.size());
            for (std::size_t i = 0; i < pts.size(); ++i) {
                const auto& p = pts[i];
                if (!IsFinite3(p) || std::abs(p[0]) > 500.0F || std::abs(p[1]) > 500.0F || std::abs(p[2]) > 500.0F)
                    continue;
                const auto ix = static_cast<std::int64_t>(std::floor(p[0] * inv)) + (1LL << 20);
                const auto iy = static_cast<std::int64_t>(std::floor(p[1] * inv)) + (1LL << 20);
                const auto iz = static_cast<std::int64_t>(std::floor(p[2] * inv)) + (1LL << 20);
                const std::uint64_t key = ((static_cast<std::uint64_t>(ix) & 0x1FFFFFULL) << 42) |
                                          ((static_cast<std::uint64_t>(iy) & 0x1FFFFFULL) << 21) |
                                          (static_cast<std::uint64_t>(iz) & 0x1FFFFFULL);
                keyed.push_back({ key, static_cast<std::uint32_t>(i) });
            }
            if (keyed.empty()) return out;
            std::ranges::sort(keyed, [](const KeyedIndex& a, const KeyedIndex& b) {
                return a.key != b.key ? a.key < b.key : a.idx < b.idx;
            });
            std::vector<std::uint32_t> kept;
            kept.reserve(keyed.size());
            kept.push_back(keyed[0].idx);
            for (std::size_t i = 1; i < keyed.size(); ++i) {
                if (keyed[i].key != keyed[i - 1].key) kept.push_back(keyed[i].idx);
            }
            std::ranges::sort(kept);
            if (maxPoints > 0 && kept.size() > maxPoints) {
                out.reserve(maxPoints);
                const double step = static_cast<double>(kept.size()) / static_cast<double>(maxPoints);
                for (std::size_t i = 0; i < maxPoints; ++i)
                    out.push_back(pts[kept[static_cast<std::size_t>(static_cast<double>(i) * step)]]);
                return out;
            }
            out.reserve(kept.size());
            for (const std::uint32_t idx : kept) out.push_back(pts[idx]);
            return out;
        }

        std::vector<std::array<float, 3>> StrideSample(std::span<const std::array<float, 3>> pts, std::size_t maxPoints)
        {
            if (pts.size() <= maxPoints) return { pts.begin(), pts.end() };
            std::vector<std::array<float, 3>> out;
            out.reserve(maxPoints);
            const double step = static_cast<double>(pts.size()) / static_cast<double>(maxPoints);
            for (std::size_t i = 0; i < maxPoints; ++i) out.push_back(pts[static_cast<std::size_t>(static_cast<double>(i) * step)]);
            return out;
        }

        // Static median-split 3D KD-tree with compact 16-byte nodes for fast ICP queries.
        class KdTree3D
        {
        public:
            void Build(std::span<const std::array<float, 3>> points)
            {
                m_pts.clear();
                m_pts.reserve(points.size());
                for (const auto& p : points)
                    if (IsFinite3(p)) m_pts.push_back(p);
                m_nodes.clear();
                if (m_pts.empty()) return;
                m_nodes.reserve(m_pts.size() / 8 + 16);
                BuildRange(0, static_cast<std::uint32_t>(m_pts.size()));
            }

            std::pair<std::uint32_t, float> Nearest(const std::array<float, 3>& query) const noexcept
            {
                if (m_nodes.empty()) return { 0, std::numeric_limits<float>::max() };
                std::uint32_t bestIdx = 0;
                float bestD2 = std::numeric_limits<float>::max();

                struct Frame
                {
                    std::uint32_t node;
                    float minD2;
                };
                Frame stack[64];
                int top = 0;
                stack[top++] = { 0, 0.0F };

                while (top > 0) {
                    const auto cur = stack[--top];
                    if (cur.minD2 >= bestD2) continue;
                    const auto& n = m_nodes[cur.node];
                    if (n.isLeaf) {
                        for (std::uint32_t i = n.a; i < n.b; ++i) {
                            const float dx = m_pts[i][0] - query[0];
                            const float dy = m_pts[i][1] - query[1];
                            const float dz = m_pts[i][2] - query[2];
                            const float d2 = dx * dx + dy * dy + dz * dz;
                            if (d2 < bestD2) {
                                bestD2 = d2;
                                bestIdx = i;
                            }
                        }
                    } else {
                        const float diff = query[n.axis] - n.splitVal;
                        const float diff2 = diff * diff;
                        const std::uint32_t nearChild = diff < 0.0F ? n.a : n.b;
                        const std::uint32_t farChild = diff < 0.0F ? n.b : n.a;
                        if (diff2 < bestD2 && top < 62) stack[top++] = { farChild, diff2 };
                        if (top < 64) stack[top++] = { nearChild, cur.minD2 };
                    }
                }
                return { bestIdx, bestD2 };
            }

            const std::array<float, 3>& Point(std::uint32_t i) const noexcept { return m_pts[i]; }
            std::size_t Size() const noexcept { return m_pts.size(); }

        private:
            struct Node
            {
                std::uint32_t a{}; // begin (leaf) or left child (internal)
                std::uint32_t b{}; // end (leaf) or right child (internal)
                float splitVal{};
                std::uint8_t axis{};
                std::uint8_t isLeaf{};
            };

            std::uint32_t BuildRange(std::uint32_t begin, std::uint32_t end)
            {
                const auto nodeIdx = static_cast<std::uint32_t>(m_nodes.size());
                m_nodes.emplace_back();
                if (end - begin <= 16) {
                    m_nodes[nodeIdx] = { begin, end, 0.0F, 0, 1 };
                    return nodeIdx;
                }
                std::array<float, 3> lo = m_pts[begin], hi = m_pts[begin];
                for (std::uint32_t i = begin + 1; i < end; ++i) {
                    for (int k = 0; k < 3; ++k) {
                        lo[k] = std::min(lo[k], m_pts[i][k]);
                        hi[k] = std::max(hi[k], m_pts[i][k]);
                    }
                }
                std::uint8_t axis = 0;
                float bestSpan = hi[0] - lo[0];
                if (hi[1] - lo[1] > bestSpan) { axis = 1; bestSpan = hi[1] - lo[1]; }
                if (hi[2] - lo[2] > bestSpan) { axis = 2; }
                const std::uint32_t mid = begin + (end - begin) / 2;
                std::nth_element(m_pts.begin() + begin, m_pts.begin() + mid, m_pts.begin() + end,
                    [axis](const auto& a, const auto& b) { return a[axis] < b[axis]; });
                const float splitVal = m_pts[mid][axis];
                const auto left = BuildRange(begin, mid);
                const auto right = BuildRange(mid, end);
                m_nodes[nodeIdx] = { left, right, splitVal, axis, 0 };
                return nodeIdx;
            }

            std::vector<std::array<float, 3>> m_pts;
            std::vector<Node> m_nodes;
        };

        struct IcpMatch
        {
            float d2;
            std::uint32_t srcIdx;
            std::uint32_t dstIdx;
        };

        struct IcpResult
        {
            Rigid4 xf{};
            double rms{ std::numeric_limits<double>::max() };
        };

        // Direct Kabsch from indexed raw sourceTree points to target points (no temporary copies,
        // no float truncation, and exact SO(3) output without extra orthonormalization).
        Rigid4 SolveKabschIndexed(const KdTree3D& sourceTree,
                                  std::span<const std::array<float, 3>> target,
                                  std::span<const IcpMatch> matches,
                                  std::size_t count) noexcept
        {
            return SolveKabschImpl(count,
                [&](std::size_t i) -> const auto& { return sourceTree.Point(matches[i].srcIdx); },
                [&](std::size_t i) -> const auto& { return target[matches[i].dstIdx]; });
        }

        // Precomputed float inverse rigid transform q = R^T * p + (-R^T * t) for fast ICP queries.
        struct FloatInverseRigid
        {
            float rt[9];
            float negRtT[3];

            explicit FloatInverseRigid(const Rigid4& xf) noexcept
            {
                const Vec3 nt = MatTVec(xf.r, { -xf.t[0], -xf.t[1], -xf.t[2] });
                rt[0] = static_cast<float>(xf.r[0]); rt[1] = static_cast<float>(xf.r[3]); rt[2] = static_cast<float>(xf.r[6]);
                rt[3] = static_cast<float>(xf.r[1]); rt[4] = static_cast<float>(xf.r[4]); rt[5] = static_cast<float>(xf.r[7]);
                rt[6] = static_cast<float>(xf.r[2]); rt[7] = static_cast<float>(xf.r[5]); rt[8] = static_cast<float>(xf.r[8]);
                negRtT[0] = static_cast<float>(nt[0]);
                negRtT[1] = static_cast<float>(nt[1]);
                negRtT[2] = static_cast<float>(nt[2]);
            }

            std::array<float, 3> Apply(const std::array<float, 3>& p) const noexcept
            {
                return {
                    rt[0] * p[0] + rt[1] * p[1] + rt[2] * p[2] + negRtT[0],
                    rt[3] * p[0] + rt[4] * p[1] + rt[5] * p[2] + negRtT[1],
                    rt[6] * p[0] + rt[7] * p[1] + rt[8] * p[2] + negRtT[2],
                };
            }
        };

        // Trimmed point-to-point ICP querying target points in fixed sourceTree space:
        // q = R^T * (target - t) -> nearest p in sourceTree.
        IcpResult RunTrimmedIcp(const KdTree3D& sourceTree,
                                std::span<const std::array<float, 3>> target,
                                Rigid4 xf,
                                int maxIters,
                                double trimFraction,
                                std::vector<IcpMatch>& matches,
                                bool computeFinalRms = false)
        {
            const std::size_t n = target.size();
            if (n < 16 || sourceTree.Size() < 16) return { xf, std::numeric_limits<double>::max() };
            const std::size_t keepCount = std::max<std::size_t>(16, static_cast<std::size_t>(static_cast<double>(n) * trimFraction));
            matches.resize(n);

            bool converged = false;
            for (int iter = 0; iter < maxIters; ++iter) {
                const FloatInverseRigid invXf(xf);
                for (std::size_t i = 0; i < n; ++i) {
                    const auto [srcIdx, d2] = sourceTree.Nearest(invXf.Apply(target[i]));
                    matches[i] = { d2, srcIdx, static_cast<std::uint32_t>(i) };
                }
                if (keepCount < n) {
                    std::nth_element(matches.begin(), matches.begin() + keepCount, matches.end(),
                        [](const IcpMatch& a, const IcpMatch& b) { return a.d2 < b.d2; });
                }
                const Rigid4 nextXf = SolveKabschIndexed(sourceTree, target, matches, keepCount);
                const double dt = std::sqrt(
                    (nextXf.t[0] - xf.t[0]) * (nextXf.t[0] - xf.t[0]) +
                    (nextXf.t[1] - xf.t[1]) * (nextXf.t[1] - xf.t[1]) +
                    (nextXf.t[2] - xf.t[2]) * (nextXf.t[2] - xf.t[2]));
                const double da = RotationAngleRad(Mul(Transpose(xf.r), nextXf.r));
                xf = nextXf;
                if (dt < 1e-6 && da < 1e-5) {
                    converged = true;
                    break;
                }
            }

            double rms = std::numeric_limits<double>::max();
            if (computeFinalRms) {
                if (!converged) {
                    const FloatInverseRigid invXf(xf);
                    for (std::size_t i = 0; i < n; ++i) {
                        matches[i].d2 = sourceTree.Nearest(invXf.Apply(target[i])).second;
                    }
                    if (keepCount < n) {
                        std::nth_element(matches.begin(), matches.begin() + keepCount, matches.end(),
                            [](const IcpMatch& a, const IcpMatch& b) { return a.d2 < b.d2; });
                    }
                }
                double sum = 0.0;
                for (std::size_t i = 0; i < keepCount; ++i) sum += static_cast<double>(matches[i].d2);
                rms = std::sqrt(sum / static_cast<double>(keepCount));
            }
            return { xf, rms };
        }

        std::optional<HelmetModelFit> BuildCorrectionFit(const Rigid4& skin, const Rigid4& fit, const char* id) noexcept
        {
            const Rigid4 headFromGround = Compose(skin, fit);
            Rigid4 delta = Compose(Inverse(kConstellationRef), headFromGround);
            delta.r = Orthonormalize(delta.r);
            if (!IsFinite(delta.r) || !IsFinite(delta.t)) return std::nullopt;
            for (double v : delta.t)
                if (std::abs(v) > 2.0) return std::nullopt;

            HelmetModelFit out{};
            out.id = id;
            for (std::size_t i = 0; i < 9; ++i) out.rotation[i] = static_cast<float>(delta.r[i]);
            for (std::size_t i = 0; i < 3; ++i) out.translation[i] = static_cast<float>(delta.t[i]);
            return out;
        }

        double MaxCornerDisplacement(const CloudBounds& groundBounds, const Rigid4& a, const Rigid4& b) noexcept
        {
            double worst = 0.0;
            for (int sx : { 0, 1 })
                for (int sy : { 0, 1 })
                    for (int sz : { 0, 1 }) {
                        const Vec3 p{
                            sx ? groundBounds.high[0] : groundBounds.low[0],
                            sy ? groundBounds.high[1] : groundBounds.low[1],
                            sz ? groundBounds.high[2] : groundBounds.low[2]
                        };
                        const Vec3 pa = MatVec(a.r, p);
                        const Vec3 pb = MatVec(b.r, p);
                        const double dx = (pa[0] + a.t[0]) - (pb[0] + b.t[0]);
                        const double dy = (pa[1] + a.t[1]) - (pb[1] + b.t[1]);
                        const double dz = (pa[2] + a.t[2]) - (pb[2] + b.t[2]);
                        worst = std::max(worst, std::sqrt(dx * dx + dy * dy + dz * dz));
                    }
            return worst;
        }

        Mat3 AxisRotation(int axis, double radians) noexcept
        {
            const double c = std::cos(radians), s = std::sin(radians);
            if (axis == 0) return { 1, 0, 0, 0, c, -s, 0, s, c };
            if (axis == 1) return { c, 0, s, 0, 1, 0, -s, 0, c };
            return { c, -s, 0, s, c, 0, 0, 0, 1 };
        }
    } // namespace

    std::vector<WornGeometryPart> ParseWornNifGeometry(std::span<const std::uint8_t> nif, bool includeEmbedded)
    {
        const auto parsed = Detail::ParseNifContainer(nif, true, false);
            if (!parsed) return {};
            const auto blockCount = static_cast<std::uint32_t>(parsed->blocks.size());

            auto nodeName = [&](std::int32_t blockId) -> std::string_view {
                if (blockId < 0 || static_cast<std::uint32_t>(blockId) >= blockCount) return {};
                const auto type = parsed->BlockType(static_cast<std::uint32_t>(blockId));
                if (!Detail::IsNiNodeType(type) && type != "BSGeometry")
                    return {};
                BinaryReader nr{ parsed->blocks[static_cast<std::uint32_t>(blockId)] };
                const auto nameIdx = nr.Get<std::uint32_t>();
                return nr.ok && nameIdx < parsed->strings.size() ? parsed->strings[nameIdx] : std::string_view{};
            };

            std::vector<WornGeometryPart> parts;
            auto remainingEmbedded = Detail::kMaxFitVertices;
            std::vector<std::int32_t> extras;
            for (std::uint32_t id = 0; id < blockCount; ++id) {
                if (parsed->BlockType(id) != "BSGeometry") continue;
                BinaryReader geo{ parsed->blocks[id] };
                extras.clear();
                std::uint32_t flags{};
                if (!Detail::ReadAVObjectHeader(geo, nullptr, &extras, &flags)) continue;
                const bool embedded = (flags & 0x200U) != 0;
                if (embedded && !includeEmbedded) continue;
                // Skip bounding sphere (16), AABB center (12) + half-extents (12).
                if (!geo.Skip(16 + 12 + 12)) continue;
                const auto skinId = geo.Get<std::int32_t>();
                (void)geo.Get<std::int32_t>();  // shader
                (void)geo.Get<std::uint32_t>(); // geo flags
                if (!geo.ok || skinId < 0 || static_cast<std::uint32_t>(skinId) >= blockCount) continue;
                if (parsed->BlockType(static_cast<std::uint32_t>(skinId)) != "BSSkin::Instance") continue;

                WornGeometryPart part{};
                if (embedded) {
                    // The outer LOD counts can be stale. The inline mesh after
                    // numIndices, numVertices and flags has its own header.
                    if (geo.Get<std::uint8_t>() != 1 || !geo.Skip(12)) continue;
                } else {
                    Detail::ReadLod0ExternalMesh(geo, part.lod0Vertices, part.lod0MeshPath);
                    if (part.lod0MeshPath.empty()) continue;
                }

                BinaryReader skin{ parsed->blocks[static_cast<std::uint32_t>(skinId)] };
                (void)skin.Get<std::int32_t>(); // skeleton root
                const auto boneDataId = skin.Get<std::int32_t>();
                const auto numBones = skin.Get<std::uint32_t>();
                if (!skin.ok || numBones == 0 || numBones > 512 || boneDataId < 0 ||
                    static_cast<std::uint32_t>(boneDataId) >= blockCount ||
                    parsed->BlockType(static_cast<std::uint32_t>(boneDataId)) != "BSSkin::BoneData")
                    continue;

                std::vector<std::string> boneNames(numBones);
                for (std::uint32_t b = 0; b < numBones; ++b) {
                    const auto boneRef = skin.Get<std::int32_t>();
                    if (!skin.ok) break;
                    boneNames[b] = std::string(nodeName(boneRef));
                }
                if (!skin.ok) continue;

                // Fill missing bone names from SkinAttach extraData (common in modded NIFs
                // where BSSkin::Instance bone refs are -1).
                for (const auto eid : extras) {
                    if (eid < 0 || static_cast<std::uint32_t>(eid) >= blockCount) continue;
                    if (parsed->BlockType(static_cast<std::uint32_t>(eid)) != "SkinAttach") continue;
                    BinaryReader sa{ parsed->blocks[static_cast<std::uint32_t>(eid)] };
                    (void)sa.Get<std::uint32_t>(); // extra data name index
                    const auto saCount = sa.Get<std::uint32_t>();
                    if (!sa.ok || saCount != numBones) continue;
                    std::vector<std::string_view> saNames;
                    saNames.reserve(saCount);
                    for (std::uint32_t b = 0; b < saCount; ++b) {
                        saNames.push_back(sa.SizedView32());
                        if (!sa.ok) break;
                    }
                    if (sa.ok) {
                        for (std::uint32_t b = 0; b < numBones; ++b) {
                            if (boneNames[b].empty() && !saNames[b].empty()) boneNames[b] = std::string(saNames[b]);
                        }
                    }
                }

                BinaryReader bd{ parsed->blocks[static_cast<std::uint32_t>(boneDataId)] };
                const auto bdCount = bd.Get<std::uint32_t>();
                if (!bd.ok || bdCount != numBones) continue;
                part.bones.reserve(numBones);
                bool bdOk = true;
                for (std::uint32_t b = 0; b < numBones; ++b) {
                    if (!bd.Skip(16)) { bdOk = false; break; } // bounding sphere
                    WornBoneSkin bone{};
                    bone.boneName = std::move(boneNames[b]);
                    for (float& v : bone.rotation) v = bd.Get<float>();
                    for (float& v : bone.translation) v = bd.Get<float>();
                    bone.scale = bd.Get<float>();
                    if (!bd.ok) { bdOk = false; break; }
                    part.bones.push_back(std::move(bone));
                }
                if (bdOk && !part.bones.empty()) {
                    if (embedded) {
                        const auto head = std::ranges::find_if(part.bones, [](const WornBoneSkin& bone) {
                            return EqualNoCase(bone.boneName, "C_Head");
                        });
                        if (head == part.bones.end()) continue;
                        const auto header = Detail::ParseMeshHeader(geo.rest);
                        if (!header || header->count > remainingEmbedded) return {};
                        remainingEmbedded -= header->count;
                        const auto mesh = ReadSkinnedMeshBone(geo.rest, static_cast<std::uint16_t>(head - part.bones.begin()));
                        if (!mesh) return {};
                        part.lod0Vertices = header->count;
                        part.embeddedHeadVertices = mesh->rigidCount;
                    }
                    part.shape = nodeName(id);
                    parts.push_back(std::move(part));
                }
            }
            return parts;
    }

    namespace
    {
        ModelPlacement AsPlacement(const Rigid4& transform) noexcept
        {
            ModelPlacement placement{ .scale = 1.0F };
            for (std::size_t i = 0; i < 9; ++i) placement.rotation[i] = static_cast<float>(transform.r[i]);
            for (std::size_t i = 0; i < 3; ++i) placement.translation[i] = static_cast<float>(transform.t[i]);
            return placement;
        }

        std::optional<Rigid4> SkinTransform(const WornBoneSkin& bone) noexcept
        {
            if (!std::isfinite(bone.scale) || std::abs(bone.scale - 1.0F) > 0.05F) return {};
            Rigid4 skin{};
            std::ranges::copy(bone.rotation, skin.r.begin());
            std::ranges::copy(bone.translation, skin.t.begin());
            if (!IsFinite(skin.t) || !IsNearProperRotation(skin.r)) return {};
            skin.r = Orthonormalize(skin.r);
            return skin;
        }
    }

    std::vector<HeadPiece> RigidHeadPieces(std::span<const WornGeometryPart> parts, const MeshBytesLoader& load)
    {
        if (parts.size() > 128) return {};
        std::vector<HeadPiece> result;
        const auto isHead = [](const WornBoneSkin& bone) { return EqualNoCase(bone.boneName, "C_Head"); };
        std::uint32_t headVertices{};
        auto remaining = Detail::kMaxFitVertices;
        for (const auto& part : parts) {
            const auto head = std::ranges::find_if(part.bones, isHead);
            if (head == part.bones.end()) continue;
            const auto headSkin = SkinTransform(*head);
            if (!headSkin) return {};
            HeadPiece piece{ part.shape, static_cast<std::uint32_t>(part.bones.size()), {} };
            if (part.lod0Vertices > remaining) return {};
            auto vertices = part.lod0Vertices;
            auto rigid = part.embeddedHeadVertices.value_or(vertices);
            const bool mixed = !std::ranges::all_of(part.bones, isHead);
            if (mixed && !part.embeddedHeadVertices) {
                if (!load) return {};
                const auto index = static_cast<std::uint16_t>(head - part.bones.begin());
                const auto mesh = ReadSkinnedMeshBone(load(part.lod0MeshPath), index);
                if (!mesh || mesh->vertices.size() > remaining) return {};
                vertices = static_cast<std::uint32_t>(mesh->vertices.size());
                rigid = mesh->rigidCount;
            }
            remaining -= vertices;
            // Keep small rigid trim, but leave neck- and torso-dominated shapes on the suit.
            if (!rigid || rigid * 2 < vertices) continue;
            headVertices += rigid;
            if (mixed) {
                // Keep the bind pose rigid. For each mesh-to-bone transform B,
                // its anchor A satisfies A * B = propFromHead * headFromMesh.
                const auto propFromMesh = Compose(Inverse(kConstellationRef), *headSkin);
                for (std::uint32_t i = 0; i < piece.boneCount; ++i) {
                    if (isHead(part.bones[i])) continue;
                    const auto bone = SkinTransform(part.bones[i]);
                    if (!bone || piece.fixed.size() >= kMaxFixedAnchors) return {};
                    piece.fixed.push_back({ i, AsPlacement(Compose(propFromMesh, Inverse(*bone))) });
                }
            }
            // The engine can reorder children. Reject ambiguous matches instead of using block order.
            if (part.shape.empty() || part.shape.contains('\0') ||
                std::ranges::count(parts, part.shape, &WornGeometryPart::shape) != 1) return {};
            result.push_back(std::move(piece));
        }
        // A separate face-light addon can have a four-vertex dummy head skin.
        if (headVertices < 100) return {};
        return result;
    }

    ModelPlacement HeadInPropSpace() noexcept
    {
        // The skin already maps its vertices into C_Head space. The animation
        // and belt both use the Constellation dropped helmet as their origin.
        return AsPlacement(Inverse(kConstellationRef));
    }

    namespace
    {
        std::optional<SkinnedMeshData> DecodeSkinnedMeshBone(const Detail::QuantizedMeshHeader& header,
                                                             std::uint16_t boneIndex)
        {
            if (header.weightsPerVertex == 0 || header.weightsPerVertex > 16) return std::nullopt;
            auto in = header.afterVerts;

            // Skip uv1, uv2, vertex colors, normals, tangents (4 bytes per element each).
            for (int attr = 0; attr < 5; ++attr) {
                const auto count = in.Get<std::uint32_t>();
                if (!in.ok) return std::nullopt;
                const auto bytes = std::uint64_t(count) * 4ULL;
                if (bytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(bytes))) return std::nullopt;
            }

            const auto weightCount = in.Get<std::uint32_t>();
            const auto expectedWeights = std::uint64_t(header.count) * std::uint64_t(header.weightsPerVertex);
            const auto weightBytes = expectedWeights * 4ULL;
            if (!in.ok || weightCount != expectedWeights || weightBytes > in.rest.size()) return std::nullopt;
            const auto rawWeights = in.Take(static_cast<std::size_t>(weightBytes));

            SkinnedMeshData out{};
            out.vertices.resize(header.count);
            out.rigidMask.resize(header.count, 0);
            const float scale = header.scale;
            const auto* vPtr = header.rawVerts.data();
            const auto* wPtr = rawWeights.data();

            for (std::uint32_t i = 0; i < header.count; ++i) {
                std::int16_t xyz[3]{};
                std::memcpy(xyz, vPtr + std::size_t(i) * 6, 6);
                out.vertices[i] = { float(xyz[0]) * scale, float(xyz[1]) * scale, float(xyz[2]) * scale };

                std::uint32_t headWeight = 0;
                const std::size_t base = std::size_t(i) * std::size_t(header.weightsPerVertex) * 4;
                for (std::uint32_t k = 0; k < header.weightsPerVertex; ++k) {
                    std::uint16_t pair[2]{};
                    std::memcpy(pair, wPtr + base + std::size_t(k) * 4, 4);
                    if (pair[0] == boneIndex) headWeight += pair[1];
                }
                if (headWeight >= 65470U) {
                    out.rigidMask[i] = 1;
                    ++out.rigidCount;
                }
            }
            return out;
        }
    }

    std::optional<SkinnedMeshData> ReadSkinnedMeshBone(std::span<const std::uint8_t> mesh,
                                                      std::uint16_t boneIndex)
    {
        const auto header = Detail::ParseMeshHeader(mesh);
        return header ? DecodeSkinnedMeshBone(*header, boneIndex) : std::nullopt;
    }

    namespace
    {
        struct WornCandidate
        {
            std::string wornPath;
            Rigid4 skin;
            std::size_t totalVertCount{};
            std::vector<std::uint8_t> rigidMask;
            std::vector<std::array<float, 3>> rigidVerts;
        };

        struct IndexedFit
        {
            std::optional<RuntimeFitResult> exact;
            std::vector<WornCandidate> candidates;
        };

        IndexedFit MatchIndexedHelmet(std::span<const std::vector<std::array<float, 3>>> groundPartVertices,
                                      std::span<const std::string> wornNifPaths,
                                      const MeshBytesLoader& loadResource)
        {
            if (groundPartVertices.empty() || wornNifPaths.empty() || !loadResource) return {};

            std::size_t totalGroundVerts = 0;
            for (const auto& verts : groundPartVertices) {
                if (verts.size() > Detail::kMaxFitVertices - totalGroundVerts) return {};
                totalGroundVerts += verts.size();
            }
            if (totalGroundVerts < 100) return {};

            std::vector<WornCandidate> wornCandidates;

            auto remainingWornVertices = Detail::kMaxFitVertices;
            for (const auto& wornPath : wornNifPaths) {
                if (wornPath.empty()) continue;
                const auto nifBytes = loadResource("meshes/" + wornPath);
                if (nifBytes.empty()) continue;
                const auto wornParts = ParseWornNifGeometry(nifBytes);
                for (const auto& wp : wornParts) {
                    std::vector<std::uint16_t> headBones;
                    for (std::size_t b = 0; b < wp.bones.size(); ++b) {
                        if (EqualNoCase(wp.bones[b].boneName, "C_Head")) headBones.push_back(static_cast<std::uint16_t>(b));
                    }
                    if (headBones.empty()) continue;
                    const auto meshBytes = loadResource(wp.lod0MeshPath);
                    const auto header = Detail::ParseMeshHeader(meshBytes);
                    if (!header) continue;
                    for (const std::uint16_t hi : headBones) {
                        const auto skin = SkinTransform(wp.bones[hi]);
                        if (!skin) continue;

                        if (header->count > remainingWornVertices) return {};
                        remainingWornVertices -= header->count;
                        auto skinned = DecodeSkinnedMeshBone(*header, hi);
                        if (!skinned || skinned->rigidCount < 100) continue;

                        WornCandidate cand{};
                        cand.wornPath = wornPath;
                        cand.skin = *skin;
                        cand.rigidVerts.reserve(skinned->rigidCount);
                        for (std::size_t i = 0; i < skinned->vertices.size(); ++i) {
                            if (skinned->rigidMask[i] && IsFinite3(skinned->vertices[i]))
                                cand.rigidVerts.push_back(skinned->vertices[i]);
                        }
                        if (cand.rigidVerts.size() < 100 || !HasValid3DSpread(cand.rigidVerts, ComputeBounds(cand.rigidVerts))) continue;
                        cand.totalVertCount = skinned->vertices.size();
                        cand.rigidMask = std::move(skinned->rigidMask);
                        wornCandidates.push_back(std::move(cand));
                    }
                }
            }
            if (wornCandidates.empty()) return {};

            // Tier 1: Exact indexed vertex-correspondence Kabsch fit.
            std::optional<RuntimeFitResult> bestExact;
            for (const auto& worn : wornCandidates) {
                for (const auto& groundVerts : groundPartVertices) {
                    if (groundVerts.empty() || groundVerts.size() != worn.totalVertCount) continue;
                    std::vector<std::array<float, 3>> srcRigid;
                    srcRigid.reserve(worn.rigidVerts.size());
                    for (std::size_t i = 0; i < groundVerts.size(); ++i) {
                        if (worn.rigidMask[i]) srcRigid.push_back(groundVerts[i]);
                    }
                    if (srcRigid.size() != worn.rigidVerts.size() || !HasValid3DSpread(srcRigid, ComputeBounds(srcRigid))) continue;
                    const Rigid4 fit = SolveKabsch(srcRigid, worn.rigidVerts);

                    double maxD2 = 0.0;
                    double sqSum = 0.0;
                    for (std::size_t i = 0; i < srcRigid.size(); ++i) {
                        const Vec3 mp = MatVec(fit.r, { srcRigid[i][0], srcRigid[i][1], srcRigid[i][2] });
                        const double dx = (mp[0] + fit.t[0]) - worn.rigidVerts[i][0];
                        const double dy = (mp[1] + fit.t[1]) - worn.rigidVerts[i][1];
                        const double dz = (mp[2] + fit.t[2]) - worn.rigidVerts[i][2];
                        const double d2 = dx * dx + dy * dy + dz * dz;
                        sqSum += d2;
                        maxD2 = std::max(maxD2, d2);
                    }
                    const double maxMm = std::sqrt(maxD2) * 1000.0;
                    const double rmsMm = std::sqrt(sqSum / static_cast<double>(srcRigid.size())) * 1000.0;
                    if (maxMm > 2.0 || rmsMm > 1.0) continue;

                    const auto correction = BuildCorrectionFit(worn.skin, fit, "runtime-exact");
                    if (!correction) continue;

                    const auto rigidCount = static_cast<std::uint32_t>(srcRigid.size());
                    if (!bestExact || rigidCount > bestExact->rigidVertices ||
                        (rigidCount == bestExact->rigidVertices && maxMm < bestExact->residualMm)) {
                        bestExact = RuntimeFitResult{
                            .fit = *correction,
                            .matchedWorn = worn.wornPath,
                            .exact = true,
                            .residualMm = static_cast<float>(maxMm),
                            .reverseCoverage = 1.0F,
                            .rigidVertices = rigidCount
                        };
                    }
                }
            }
            if (bestExact) return { std::move(bestExact), {} };
            return { {}, std::move(wornCandidates) };
        }

        std::optional<RuntimeFitResult> SolveGeometricHelmet(
            std::span<const std::vector<std::array<float, 3>>> groundPartVertices,
            std::vector<WornCandidate>& wornCandidates)
        {
            // Tier 2: Multi-start KD-tree trimmed ICP for non-identical vertex order / counts.
            std::vector<std::array<float, 3>> combinedGround;
            std::size_t totalGroundVerts{};
            for (const auto& verts : groundPartVertices) totalGroundVerts += verts.size();
            combinedGround.reserve(totalGroundVerts);
            for (const auto& verts : groundPartVertices)
                combinedGround.insert(combinedGround.end(), verts.begin(), verts.end());

            std::ranges::sort(wornCandidates, [](const WornCandidate& a, const WornCandidate& b) {
                return a.rigidVerts.size() > b.rigidVerts.size();
            });

            const auto groundFull = VoxelDownsample(combinedGround, 0.0005F);
            const auto groundBounds = ComputeBounds(groundFull);
            if (groundFull.size() < 100 || !HasValid3DSpread(groundFull, groundBounds, 0.05F, 1.20F)) return std::nullopt;

            const auto srcCoarse = VoxelDownsample(groundFull, 0.012F, 600);
            const auto srcMed = VoxelDownsample(groundFull, 0.006F, 2500);
            if (srcCoarse.size() < 40) return std::nullopt;

            KdTree3D coarseTree, medTree, fullTree;
            coarseTree.Build(srcCoarse);
            medTree.Build(srcMed);
            fullTree.Build(groundFull);

            const Mat3 srcAxes = PrincipalAxes(srcCoarse);
            const auto srcCoarseBounds = ComputeBounds(srcCoarse);
            const auto groundRevSample = StrideSample(groundFull, 2000);

            std::vector<std::vector<std::array<float, 3>>> partRevSamples;
            for (const auto& verts : groundPartVertices) {
                if (verts.size() >= 100) partRevSamples.push_back(StrideSample(verts, 1000));
            }

            std::vector<IcpMatch> icpMatches;
            const std::size_t maxWornChecks = std::min<std::size_t>(wornCandidates.size(), 3);
            for (std::size_t wi = 0; wi < maxWornChecks; ++wi) {
                const auto& worn = wornCandidates[wi];
                const auto wornFull = VoxelDownsample(worn.rigidVerts, 0.0005F);
                const auto wornBounds = ComputeBounds(wornFull);
                if (wornFull.size() < 100 || !HasValid3DSpread(wornFull, wornBounds, 0.05F, 1.20F)) continue;

                const auto dstCoarse = VoxelDownsample(wornFull, 0.012F, 500);
                const auto dstMed = VoxelDownsample(wornFull, 0.006F, 1200);
                const auto dstFine = StrideSample(wornFull, 1200);
                if (dstCoarse.size() < 40) continue;

                const Mat3 dstAxes = PrincipalAxes(dstCoarse);
                const auto dstCoarseBounds = ComputeBounds(dstCoarse);

                // Candidate starting rotations: identity, Constellation prior, PCA permutations,
                // and 90/180-degree axis flips around the Constellation prior (deduplicated).
                std::vector<Mat3> starts;
                starts.reserve(16);
                auto addStart = [&](const Mat3& cand) {
                    for (const auto& prev : starts) {
                        if (RotationAngleRad(Mul(Transpose(prev), cand)) < 0.15) return;
                    }
                    starts.push_back(cand);
                };
                const Mat3 constPrior = Orthonormalize(Mul(Transpose(worn.skin.r), kConstellationRef.r));
                addStart({ 1, 0, 0, 0, 1, 0, 0, 0, 1 });
                addStart(constPrior);
                constexpr std::array<std::array<double, 3>, 4> kSigns{ {
                    { 1, 1, 1 }, { 1, -1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }
                } };
                const Mat3 srcAxesT = Transpose(srcAxes);
                for (const auto& s : kSigns) {
                    Mat3 scaled{};
                    for (int r = 0; r < 3; ++r)
                        for (int c = 0; c < 3; ++c) scaled[r * 3 + c] = dstAxes[r * 3 + c] * s[c];
                    addStart(Orthonormalize(Mul(scaled, srcAxesT)));
                }
                for (int axis = 0; axis < 3; ++axis) {
                    for (double angle : { 0.5 * std::numbers::pi, -0.5 * std::numbers::pi, std::numbers::pi }) {
                        addStart(Orthonormalize(Mul(constPrior, AxisRotation(axis, angle))));
                    }
                }

                struct CandidatePose
                {
                    double score{};
                    Rigid4 xf{};
                };
                std::vector<CandidatePose> coarsePoses;
                coarsePoses.reserve(starts.size());
                for (const auto& r0 : starts) {
                    const Vec3 rsc = MatVec(r0, srcCoarseBounds.mean);
                    const Rigid4 init{ r0, { dstCoarseBounds.mean[0] - rsc[0], dstCoarseBounds.mean[1] - rsc[1], dstCoarseBounds.mean[2] - rsc[2] } };
                    const auto res = RunTrimmedIcp(coarseTree, dstCoarse, init, 20, 0.90, icpMatches, true);
                    coarsePoses.push_back({ res.rms, res.xf });
                }
                std::ranges::sort(coarsePoses, [](const CandidatePose& a, const CandidatePose& b) { return a.score < b.score; });

                // Deduplicate coarse clusters and refine the top 3 distinct poses.
                std::vector<Rigid4> distinct;
                for (const auto& cp : coarsePoses) {
                    bool dup = false;
                    for (const auto& prev : distinct) {
                        const double dt = std::sqrt(
                            (cp.xf.t[0] - prev.t[0]) * (cp.xf.t[0] - prev.t[0]) +
                            (cp.xf.t[1] - prev.t[1]) * (cp.xf.t[1] - prev.t[1]) +
                            (cp.xf.t[2] - prev.t[2]) * (cp.xf.t[2] - prev.t[2]));
                        const double da = RotationAngleRad(Mul(Transpose(prev.r), cp.xf.r));
                        if (dt < 0.008 && da < 0.10) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        distinct.push_back(cp.xf);
                        if (distinct.size() >= 3) break;
                    }
                }

                KdTree3D wornTree;
                wornTree.Build(wornFull);
                const auto fwdEval = StrideSample(wornFull, 2000);

                struct ValidatedPose
                {
                    Rigid4 xf{};
                    float p95Mm{};
                    float revCov{};
                };
                std::vector<ValidatedPose> accepted;

                for (const auto& seed : distinct) {
                    Rigid4 xf = RunTrimmedIcp(medTree, dstMed, seed, 25, 0.95, icpMatches).xf;
                    xf = RunTrimmedIcp(fullTree, dstFine, xf, 20, 0.95, icpMatches).xf;

                    // Forward shell quality: worn C_Head rigid vertices -> ground model.
                    std::vector<float> fwdMm;
                    fwdMm.reserve(fwdEval.size());
                    std::size_t fwdWithin3 = 0;
                    for (const auto& p : fwdEval) {
                        const Vec3 q = MatTVec(xf.r, { p[0] - xf.t[0], p[1] - xf.t[1], p[2] - xf.t[2] });
                        const float dMm = std::sqrt(fullTree.Nearest({ static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2]) }).second) * 1000.0F;
                        fwdMm.push_back(dMm);
                        if (dMm <= 3.0F) ++fwdWithin3;
                    }
                    if (fwdMm.empty()) continue;
                    const std::size_t medIdx = fwdMm.size() / 2;
                    std::nth_element(fwdMm.begin(), fwdMm.begin() + medIdx, fwdMm.end());
                    const float medMm = fwdMm[medIdx];
                    const std::size_t p95Idx = static_cast<std::size_t>(0.95 * static_cast<double>(fwdMm.size() - 1));
                    std::nth_element(fwdMm.begin() + medIdx, fwdMm.begin() + p95Idx, fwdMm.end());
                    const float p95Mm = fwdMm[p95Idx];
                    const float fwdCov = static_cast<float>(fwdWithin3) / static_cast<float>(fwdMm.size());
                    if (p95Mm > 2.0F || medMm > 0.8F || fwdCov < 0.85F) continue;

                    // Reverse coverage: transformed ground vertices -> worn C_Head shell.
                    auto measureRevCov = [&](std::span<const std::array<float, 3>> sample) {
                        std::size_t hit = 0;
                        for (const auto& p : sample) {
                            const Vec3 mp = MatVec(xf.r, { p[0], p[1], p[2] });
                            const std::array<float, 3> q{
                                static_cast<float>(mp[0] + xf.t[0]),
                                static_cast<float>(mp[1] + xf.t[1]),
                                static_cast<float>(mp[2] + xf.t[2])
                            };
                            if (wornTree.Nearest(q).second <= 0.003F * 0.003F) ++hit;
                        }
                        return sample.empty() ? 0.0F : static_cast<float>(hit) / static_cast<float>(sample.size());
                    };
                    const float combinedRev = measureRevCov(groundRevSample);
                    float bestPartRev = 0.0F;
                    for (const auto& partSample : partRevSamples) bestPartRev = std::max(bestPartRev, measureRevCov(partSample));
                    if (combinedRev < 0.45F && bestPartRev < 0.75F) continue;

                    accepted.push_back({ xf, p95Mm, std::max(combinedRev, bestPartRev) });
                }

                if (accepted.empty()) continue;
                std::ranges::sort(accepted, [](const ValidatedPose& a, const ValidatedPose& b) { return a.p95Mm < b.p95Mm; });
                bool ambiguous = false;
                for (std::size_t i = 1; i < accepted.size(); ++i) {
                    if (MaxCornerDisplacement(groundBounds, accepted[0].xf, accepted[i].xf) > 0.005) {
                        ambiguous = true;
                        break;
                    }
                }
                if (ambiguous) continue;

                if (const auto correction = BuildCorrectionFit(worn.skin, accepted[0].xf, "runtime-icp")) {
                    return RuntimeFitResult{
                        .fit = *correction,
                        .matchedWorn = worn.wornPath,
                        .exact = false,
                        .residualMm = accepted[0].p95Mm,
                        .reverseCoverage = accepted[0].revCov,
                        .rigidVertices = static_cast<std::uint32_t>(worn.rigidVerts.size())
                    };
                }
            }

            return std::nullopt;
        }
    }

    std::optional<RuntimeFitResult> SolveRuntimeHelmetFitFromVertices(
        std::span<const std::vector<std::array<float, 3>>> groundPartVertices,
        std::span<const std::string> wornNifPaths,
        const MeshBytesLoader& loadResource)
    {
        auto indexed = MatchIndexedHelmet(groundPartVertices, wornNifPaths, loadResource);
        if (indexed.candidates.empty()) return indexed.exact;
        return SolveGeometricHelmet(groundPartVertices, indexed.candidates);
    }

    std::optional<RuntimeFitResult> PrepareRuntimeHelmetFit(
        std::shared_ptr<const GroundPartVertices> ground,
        std::span<const std::string> wornPaths,
        const MeshBytesLoader& loadResource,
        GeometricHelmetFitJob& geometric)
    {
        geometric = nullptr;
        if (!ground) return {};
        auto indexed = MatchIndexedHelmet(*ground, wornPaths, loadResource);
        if (!indexed.candidates.empty()) {
            geometric = [ground = std::move(ground), candidates = std::move(indexed.candidates)]() mutable {
                return SolveGeometricHelmet(*ground, candidates);
            };
        }
        return indexed.exact;
    }

    std::optional<RuntimeFitResult> SolveRuntimeHelmetFit(
        std::span<const GroundGeometryPart> groundParts,
        std::span<const std::string> wornNifPaths,
        const MeshBytesLoader& loadResource)
    {
        if (groundParts.empty() || wornNifPaths.empty() || !loadResource) return std::nullopt;
        const auto partVerts = LoadGroundPartVertices(groundParts, loadResource);
        return SolveRuntimeHelmetFitFromVertices(partVerts, wornNifPaths, loadResource);
    }
} // namespace SuitProtocol::Grip
