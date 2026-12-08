#include "Core/RuntimeHelmetFit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_set>

namespace SuitProtocol::Grip
{
    namespace
    {
        using View = std::span<const std::uint8_t>;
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

        struct Reader
        {
            View rest;
            bool ok{ true };

            bool Skip(std::size_t n) noexcept
            {
                if (!ok || n > rest.size()) {
                    ok = false;
                    return false;
                }
                rest = rest.subspan(n);
                return true;
            }

            View Take(std::size_t n) noexcept
            {
                if (!ok || n > rest.size()) {
                    ok = false;
                    return {};
                }
                auto part = rest.first(n);
                rest = rest.subspan(n);
                return part;
            }

            template <class T>
            T Get() noexcept
            {
                T value{};
                auto part = Take(sizeof(T));
                if (ok) std::memcpy(&value, part.data(), sizeof(T));
                return value;
            }

            std::string_view SizedView32() noexcept
            {
                const auto len = Get<std::uint32_t>();
                if (!ok || len > 4096) {
                    ok = false;
                    return {};
                }
                auto part = Take(len);
                if (!ok) return {};
                return { reinterpret_cast<const char*>(part.data()), part.size() };
            }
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

        std::string NormalizeMeshResource(std::string_view raw)
        {
            if (raw.empty() || raw.size() > 256 || raw.find(':') != raw.npos || raw.find("..") != raw.npos || raw.find('\0') != raw.npos)
                return {};
            std::string path;
            path.reserve(raw.size() + 18);
            for (char c : raw) path.push_back(c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            while (!path.empty() && path.front() == '/') path.erase(path.begin());
            if (path.starts_with("data/")) path.erase(0, 5);
            if (!path.starts_with("geometries/")) path.insert(0, "geometries/");
            if (!path.ends_with(".mesh")) path += ".mesh";
            return path;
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

        // Compute optimal rigid transform mapping src[i] -> dst[i].
        Rigid4 SolveKabsch(std::span<const std::array<float, 3>> src,
                           std::span<const std::array<float, 3>> dst) noexcept
        {
            const std::size_t n = std::min(src.size(), dst.size());
            if (n < 3) return {};
            Vec3 sc{}, dc{};
            for (std::size_t i = 0; i < n; ++i) {
                for (int k = 0; k < 3; ++k) {
                    sc[k] += src[i][k];
                    dc[k] += dst[i][k];
                }
            }
            const double invN = 1.0 / static_cast<double>(n);
            for (int k = 0; k < 3; ++k) {
                sc[k] *= invN;
                dc[k] *= invN;
            }
            Mat3 h{};
            for (std::size_t i = 0; i < n; ++i) {
                const double px = src[i][0] - sc[0], py = src[i][1] - sc[1], pz = src[i][2] - sc[2];
                const double qx = dst[i][0] - dc[0], qy = dst[i][1] - dc[1], qz = dst[i][2] - dc[2];
                h[0] += px * qx; h[1] += px * qy; h[2] += px * qz;
                h[3] += py * qx; h[4] += py * qy; h[5] += py * qz;
                h[6] += pz * qx; h[7] += pz * qy; h[8] += pz * qz;
            }
            const Mat3 r = HornRotation(h);
            const Vec3 rsc = MatVec(r, sc);
            return { r, { dc[0] - rsc[0], dc[1] - rsc[1], dc[2] - rsc[2] } };
        }

        // Compute principal axes (columns sorted by ascending eigenvalue) of a point cloud.
        Mat3 PrincipalAxes(std::span<const std::array<float, 3>> pts, std::array<double, 3>& evalsOut) noexcept
        {
            if (pts.size() < 3) {
                evalsOut = {};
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
                evalsOut[col] = evals[order[col]];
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

        bool HasValid3DSpread(const CloudBounds& b, float minSpan = 0.02F, float maxSpan = 1.50F) noexcept
        {
            int wideAxes = 0;
            for (int k = 0; k < 3; ++k) {
                const float span = b.high[k] - b.low[k];
                if (!std::isfinite(span) || span > maxSpan) return false;
                if (span >= minSpan) ++wideAxes;
            }
            return wideAxes >= 2;
        }

        std::vector<std::array<float, 3>> VoxelDownsample(std::span<const std::array<float, 3>> pts, float cellSize, std::size_t maxPoints = 0)
        {
            std::vector<std::array<float, 3>> out;
            if (pts.empty() || cellSize <= 0.0F) return out;
            const float inv = 1.0F / cellSize;
            std::unordered_set<std::uint64_t> seen;
            seen.reserve(std::min<std::size_t>(pts.size(), 8192));
            out.reserve(std::min<std::size_t>(pts.size(), 8192));
            for (const auto& p : pts) {
                const auto ix = static_cast<std::int64_t>(std::floor(p[0] * inv)) + (1LL << 20);
                const auto iy = static_cast<std::int64_t>(std::floor(p[1] * inv)) + (1LL << 20);
                const auto iz = static_cast<std::int64_t>(std::floor(p[2] * inv)) + (1LL << 20);
                const std::uint64_t key = ((static_cast<std::uint64_t>(ix) & 0x1FFFFFULL) << 42) |
                                          ((static_cast<std::uint64_t>(iy) & 0x1FFFFFULL) << 21) |
                                          (static_cast<std::uint64_t>(iz) & 0x1FFFFFULL);
                if (seen.insert(key).second) out.push_back(p);
            }
            if (maxPoints > 0 && out.size() > maxPoints) {
                std::vector<std::array<float, 3>> sub;
                sub.reserve(maxPoints);
                const double step = static_cast<double>(out.size()) / static_cast<double>(maxPoints);
                for (std::size_t i = 0; i < maxPoints; ++i) sub.push_back(out[static_cast<std::size_t>(static_cast<double>(i) * step)]);
                return sub;
            }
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

        // Static median-split 3D KD-tree for fast nearest-neighbor ICP queries.
        class KdTree3D
        {
        public:
            void Build(std::span<const std::array<float, 3>> points)
            {
                m_pts.assign(points.begin(), points.end());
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
                        for (std::uint32_t i = n.begin; i < n.end; ++i) {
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
                        const std::uint32_t nearChild = diff < 0.0F ? n.left : n.right;
                        const std::uint32_t farChild = diff < 0.0F ? n.right : n.left;
                        if (diff2 < bestD2 && top < 63) stack[top++] = { farChild, diff2 };
                        if (top < 63) stack[top++] = { nearChild, 0.0F };
                    }
                }
                return { bestIdx, bestD2 };
            }

            const std::array<float, 3>& Point(std::uint32_t i) const noexcept { return m_pts[i]; }
            std::size_t Size() const noexcept { return m_pts.size(); }

        private:
            struct Node
            {
                std::uint32_t begin{};
                std::uint32_t end{};
                std::uint32_t left{};
                std::uint32_t right{};
                float splitVal{};
                std::uint8_t axis{};
                bool isLeaf{};
            };

            std::uint32_t BuildRange(std::uint32_t begin, std::uint32_t end)
            {
                const auto nodeIdx = static_cast<std::uint32_t>(m_nodes.size());
                m_nodes.emplace_back();
                if (end - begin <= 16) {
                    m_nodes[nodeIdx] = { begin, end, 0, 0, 0.0F, 0, true };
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
                m_nodes[nodeIdx] = { begin, end, left, right, splitVal, axis, false };
                return nodeIdx;
            }

            std::vector<std::array<float, 3>> m_pts;
            std::vector<Node> m_nodes;
        };

        // Trimmed point-to-point ICP querying target points in fixed sourceTree space:
        // q = R^T * (target - t) -> nearest p in sourceTree.
        Rigid4 RunTrimmedIcp(const KdTree3D& sourceTree,
                             std::span<const std::array<float, 3>> target,
                             Rigid4 xf,
                             int maxIters,
                             double trimFraction)
        {
            const std::size_t n = target.size();
            if (n < 16 || sourceTree.Size() < 16) return xf;
            const std::size_t keepCount = std::max<std::size_t>(16, static_cast<std::size_t>(static_cast<double>(n) * trimFraction));

            struct Match
            {
                float d2;
                std::uint32_t srcIdx;
                std::uint32_t dstIdx;
            };
            std::vector<Match> matches(n);
            std::vector<std::array<float, 3>> movedSrc(keepCount);
            std::vector<std::array<float, 3>> matchedDst(keepCount);

            for (int iter = 0; iter < maxIters; ++iter) {
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec3 shifted{
                        target[i][0] - xf.t[0],
                        target[i][1] - xf.t[1],
                        target[i][2] - xf.t[2]
                    };
                    const Vec3 q = MatTVec(xf.r, shifted);
                    const auto [srcIdx, d2] = sourceTree.Nearest({ static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2]) });
                    matches[i] = { d2, srcIdx, static_cast<std::uint32_t>(i) };
                }
                if (keepCount < n) {
                    std::nth_element(matches.begin(), matches.begin() + keepCount, matches.end(),
                        [](const Match& a, const Match& b) { return a.d2 < b.d2; });
                }
                for (std::size_t i = 0; i < keepCount; ++i) {
                    const auto& p = sourceTree.Point(matches[i].srcIdx);
                    const Vec3 mp = MatVec(xf.r, { p[0], p[1], p[2] });
                    movedSrc[i] = {
                        static_cast<float>(mp[0] + xf.t[0]),
                        static_cast<float>(mp[1] + xf.t[1]),
                        static_cast<float>(mp[2] + xf.t[2])
                    };
                    matchedDst[i] = target[matches[i].dstIdx];
                }
                const Rigid4 step = SolveKabsch(movedSrc, matchedDst);
                xf = Compose(step, xf);
                xf.r = Orthonormalize(xf.r);
                const double stepT = std::sqrt(step.t[0] * step.t[0] + step.t[1] * step.t[1] + step.t[2] * step.t[2]);
                if (stepT < 1e-6 && RotationAngleRad(step.r) < 1e-5) break;
            }
            return xf;
        }

        double TrimmedForwardRms(const KdTree3D& sourceTree,
                                 std::span<const std::array<float, 3>> target,
                                 const Rigid4& xf,
                                 double trimFraction)
        {
            std::vector<float> d2s;
            d2s.reserve(target.size());
            for (const auto& p : target) {
                const Vec3 q = MatTVec(xf.r, { p[0] - xf.t[0], p[1] - xf.t[1], p[2] - xf.t[2] });
                d2s.push_back(sourceTree.Nearest({ static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2]) }).second);
            }
            if (d2s.empty()) return std::numeric_limits<double>::max();
            const std::size_t k = std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(d2s.size()) * trimFraction));
            if (k < d2s.size()) std::nth_element(d2s.begin(), d2s.begin() + k, d2s.end());
            double sum = 0.0;
            for (std::size_t i = 0; i < k; ++i) sum += static_cast<double>(d2s[i]);
            return std::sqrt(sum / static_cast<double>(k));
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

    std::vector<WornGeometryPart> ParseWornNifGeometry(std::span<const std::uint8_t> nif) noexcept
    {
        try {
            Reader in{ nif };
            constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
            auto sig = in.Take(kMagic.size());
            if (!in.ok || !std::equal(sig.begin(), sig.end(), kMagic.begin())) return {};
            if (in.Get<std::uint32_t>() != 0x14020007U || in.Get<std::uint8_t>() != 1 || in.Get<std::uint32_t>() != 12) return {};
            const auto blockCount = in.Get<std::uint32_t>();
            const auto bsVer = in.Get<std::uint32_t>();
            if (!in.ok || !blockCount || blockCount > 65535 || bsVer < 170 || bsVer > 180) return {};

            if (!in.Skip(in.Get<std::uint8_t>())) return {};
            if (!in.Skip(4)) return {};
            if (!in.Skip(in.Get<std::uint8_t>())) return {};
            if (!in.Skip(in.Get<std::uint8_t>())) return {};

            const auto typeCount = in.Get<std::uint16_t>();
            if (!in.ok || !typeCount || typeCount > 4096) return {};
            std::vector<std::string_view> types;
            types.reserve(typeCount);
            for (std::uint16_t i = 0; i < typeCount; ++i) {
                types.push_back(in.SizedView32());
                if (!in.ok) return {};
            }

            std::vector<std::uint16_t> typeIds(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) {
                typeIds[i] = in.Get<std::uint16_t>();
                if (!in.ok || typeIds[i] >= typeCount) return {};
            }
            std::vector<std::uint32_t> sizes(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) sizes[i] = in.Get<std::uint32_t>();
            if (!in.ok) return {};

            const auto stringCount = in.Get<std::uint32_t>();
            (void)in.Get<std::uint32_t>(); // maxStringLength
            if (!in.ok || stringCount > 100000) return {};
            std::vector<std::string_view> strings;
            strings.reserve(stringCount);
            for (std::uint32_t i = 0; i < stringCount; ++i) {
                const auto len = in.Get<std::uint32_t>();
                if (!in.ok || len > 65536) return {};
                const auto bytes = in.Take(len);
                if (!in.ok) return {};
                strings.emplace_back(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            }
            const auto groupCount = in.Get<std::uint32_t>();
            if (!in.ok || groupCount > 1024 || !in.Skip(std::size_t(groupCount) * 4)) return {};

            std::vector<View> blocks;
            blocks.reserve(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) {
                blocks.push_back(in.Take(sizes[i]));
                if (!in.ok) return {};
            }

            auto nodeName = [&](std::int32_t blockId) -> std::string_view {
                if (blockId < 0 || static_cast<std::uint32_t>(blockId) >= blockCount) return {};
                const auto type = types[typeIds[static_cast<std::uint32_t>(blockId)]];
                if (type != "NiNode" && type != "BSFadeNode" && type != "BSMultiBoundNode" &&
                    type != "BSOrderedNode" && type != "BSGeometry")
                    return {};
                Reader nr{ blocks[static_cast<std::uint32_t>(blockId)] };
                const auto nameIdx = nr.Get<std::uint32_t>();
                return nr.ok && nameIdx < strings.size() ? strings[nameIdx] : std::string_view{};
            };

            std::vector<WornGeometryPart> parts;
            for (std::uint32_t id = 0; id < blockCount; ++id) {
                if (types[typeIds[id]] != "BSGeometry") continue;
                Reader geo{ blocks[id] };
                (void)geo.Get<std::uint32_t>(); // name index
                const auto extraCount = geo.Get<std::uint32_t>();
                if (!geo.ok || extraCount > 1024) continue;
                std::vector<std::int32_t> extras(extraCount);
                for (std::uint32_t e = 0; e < extraCount; ++e) extras[e] = geo.Get<std::int32_t>();
                // Skip controller (4), flags (4), T (12), R (36), S (4), collision (4),
                // bounding sphere (16), AABB center (12) + half-extents (12).
                if (!geo.Skip(4 + 4 + 12 + 36 + 4 + 4 + 16 + 12 + 12)) continue;
                const auto skinId = geo.Get<std::int32_t>();
                (void)geo.Get<std::int32_t>();  // shader
                (void)geo.Get<std::uint32_t>(); // geo flags
                if (!geo.ok || skinId < 0 || static_cast<std::uint32_t>(skinId) >= blockCount) continue;
                if (types[typeIds[static_cast<std::uint32_t>(skinId)]] != "BSSkin::Instance") continue;

                WornGeometryPart part{};
                if (!geo.rest.empty()) {
                    const auto hasMesh = geo.Get<std::uint8_t>();
                    if (geo.ok && hasMesh == 1) {
                        (void)geo.Get<std::uint32_t>(); // numIndices
                        const auto numVerts = geo.Get<std::uint32_t>();
                        const auto meshFlags = geo.Get<std::uint32_t>();
                        if (geo.ok && (meshFlags & 0x40U) != 0) {
                            const auto meshStr = geo.SizedView32();
                            if (geo.ok) {
                                part.lod0Vertices = numVerts;
                                part.lod0MeshPath = NormalizeMeshResource(meshStr);
                            }
                        }
                    }
                }
                if (part.lod0MeshPath.empty()) continue;

                Reader skin{ blocks[static_cast<std::uint32_t>(skinId)] };
                (void)skin.Get<std::int32_t>(); // skeleton root
                const auto boneDataId = skin.Get<std::int32_t>();
                const auto numBones = skin.Get<std::uint32_t>();
                if (!skin.ok || numBones == 0 || numBones > 512 || boneDataId < 0 ||
                    static_cast<std::uint32_t>(boneDataId) >= blockCount ||
                    types[typeIds[static_cast<std::uint32_t>(boneDataId)]] != "BSSkin::BoneData")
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
                    if (types[typeIds[static_cast<std::uint32_t>(eid)]] != "SkinAttach") continue;
                    Reader sa{ blocks[static_cast<std::uint32_t>(eid)] };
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

                Reader bd{ blocks[static_cast<std::uint32_t>(boneDataId)] };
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
                if (bdOk && !part.bones.empty()) parts.push_back(std::move(part));
            }
            return parts;
        } catch (...) {
            return {};
        }
    }

    std::optional<SkinnedMeshData> ReadSkinnedMeshBone(std::span<const std::uint8_t> mesh,
                                                       std::uint16_t boneIndex) noexcept
    {
        try {
            Reader in{ mesh };
            const auto version = in.Get<std::uint32_t>();
            const auto numIndices = in.Get<std::uint32_t>();
            if (!in.ok || (version != 1U && version != 2U)) return std::nullopt;
            const auto indexBytes = std::uint64_t(numIndices) * 2ULL;
            if (indexBytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(indexBytes))) return std::nullopt;

            const auto maxBorder = in.Get<float>();
            const auto weightsPerVertex = in.Get<std::uint32_t>();
            const auto numVerts = in.Get<std::uint32_t>();
            if (!in.ok || !std::isfinite(maxBorder) || maxBorder <= 0.0F || maxBorder > 100.0F ||
                weightsPerVertex == 0 || weightsPerVertex > 16 || numVerts == 0 || numVerts > 2'000'000U)
                return std::nullopt;

            const auto vertBytes = std::uint64_t(numVerts) * 6ULL;
            if (vertBytes > in.rest.size()) return std::nullopt;
            const auto rawVerts = in.Take(static_cast<std::size_t>(vertBytes));

            // Skip uv1, uv2, vertex colors, normals, tangents (4 bytes per element each).
            for (int attr = 0; attr < 5; ++attr) {
                const auto count = in.Get<std::uint32_t>();
                if (!in.ok) return std::nullopt;
                const auto bytes = std::uint64_t(count) * 4ULL;
                if (bytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(bytes))) return std::nullopt;
            }

            const auto weightCount = in.Get<std::uint32_t>();
            const auto expectedWeights = std::uint64_t(numVerts) * std::uint64_t(weightsPerVertex);
            const auto weightBytes = expectedWeights * 4ULL;
            if (!in.ok || weightCount != expectedWeights || weightBytes > in.rest.size()) return std::nullopt;
            const auto rawWeights = in.Take(static_cast<std::size_t>(weightBytes));

            SkinnedMeshData out{};
            out.vertices.resize(numVerts);
            out.rigidMask.resize(numVerts, 0);
            const float scale = maxBorder / 32767.0F;
            const auto* vPtr = rawVerts.data();
            const auto* wPtr = rawWeights.data();

            for (std::uint32_t i = 0; i < numVerts; ++i) {
                std::int16_t xyz[3]{};
                std::memcpy(xyz, vPtr + std::size_t(i) * 6, 6);
                out.vertices[i] = { float(xyz[0]) * scale, float(xyz[1]) * scale, float(xyz[2]) * scale };

                std::uint32_t headWeight = 0;
                const std::size_t base = std::size_t(i) * std::size_t(weightsPerVertex) * 4;
                for (std::uint32_t k = 0; k < weightsPerVertex; ++k) {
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
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<RuntimeFitResult> SolveRuntimeHelmetFit(
        std::span<const GroundGeometryPart> groundParts,
        std::span<const std::string> wornNifPaths,
        const MeshBytesLoader& loadResource) noexcept
    {
        try {
            if (groundParts.empty() || wornNifPaths.empty() || !loadResource) return std::nullopt;

            struct LoadedGroundPart
            {
                std::vector<std::array<float, 3>> verts;
            };
            std::vector<LoadedGroundPart> loadedGround;
            std::vector<std::array<float, 3>> combinedGround;

            for (const auto& part : groundParts) {
                if (part.lod0MeshPath.empty()) continue;
                const auto meshBytes = loadResource(part.lod0MeshPath);
                if (meshBytes.empty()) continue;
                auto verts = ReadMeshVertices(meshBytes);
                if (verts.empty()) continue;
                for (auto& v : verts) {
                    const float sx = part.scale * v[0];
                    const float sy = part.scale * v[1];
                    const float sz = part.scale * v[2];
                    v = {
                        part.translation[0] + part.rotation[0] * sx + part.rotation[1] * sy + part.rotation[2] * sz,
                        part.translation[1] + part.rotation[3] * sx + part.rotation[4] * sy + part.rotation[5] * sz,
                        part.translation[2] + part.rotation[6] * sx + part.rotation[7] * sy + part.rotation[8] * sz,
                    };
                }
                combinedGround.insert(combinedGround.end(), verts.begin(), verts.end());
                loadedGround.push_back({ std::move(verts) });
            }
            if (loadedGround.empty() || combinedGround.size() < 100) return std::nullopt;

            struct WornCandidate
            {
                std::string wornPath;
                Rigid4 skin;
                std::vector<std::array<float, 3>> allVerts;
                std::vector<std::uint8_t> rigidMask;
                std::vector<std::array<float, 3>> rigidVerts;
            };
            std::vector<WornCandidate> wornCandidates;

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
                    if (meshBytes.empty()) continue;
                    for (const std::uint16_t hi : headBones) {
                        const auto& bone = wp.bones[hi];
                        if (!std::isfinite(bone.scale) || std::abs(bone.scale - 1.0F) > 0.05F) continue;
                        Rigid4 skin{};
                        for (std::size_t k = 0; k < 9; ++k) skin.r[k] = bone.rotation[k];
                        for (std::size_t k = 0; k < 3; ++k) skin.t[k] = bone.translation[k];
                        if (!IsFinite(skin.t) || !IsNearProperRotation(skin.r)) continue;
                        skin.r = Orthonormalize(skin.r);

                        auto skinned = ReadSkinnedMeshBone(meshBytes, hi);
                        if (!skinned || skinned->rigidCount < 100) continue;

                        WornCandidate cand{};
                        cand.wornPath = wornPath;
                        cand.skin = skin;
                        cand.rigidVerts.reserve(skinned->rigidCount);
                        for (std::size_t i = 0; i < skinned->vertices.size(); ++i) {
                            if (skinned->rigidMask[i]) cand.rigidVerts.push_back(skinned->vertices[i]);
                        }
                        if (!HasValid3DSpread(ComputeBounds(cand.rigidVerts))) continue;
                        cand.allVerts = std::move(skinned->vertices);
                        cand.rigidMask = std::move(skinned->rigidMask);
                        wornCandidates.push_back(std::move(cand));
                    }
                }
            }
            if (wornCandidates.empty()) return std::nullopt;

            // Tier 1: Exact indexed vertex-correspondence Kabsch fit.
            std::optional<RuntimeFitResult> bestExact;
            for (const auto& worn : wornCandidates) {
                for (const auto& ground : loadedGround) {
                    if (ground.verts.size() != worn.allVerts.size()) continue;
                    std::vector<std::array<float, 3>> srcRigid;
                    srcRigid.reserve(worn.rigidVerts.size());
                    for (std::size_t i = 0; i < ground.verts.size(); ++i) {
                        if (worn.rigidMask[i]) srcRigid.push_back(ground.verts[i]);
                    }
                    if (!HasValid3DSpread(ComputeBounds(srcRigid))) continue;
                    const Rigid4 fit = SolveKabsch(srcRigid, worn.rigidVerts);

                    double maxErr = 0.0;
                    double sqSum = 0.0;
                    for (std::size_t i = 0; i < srcRigid.size(); ++i) {
                        const Vec3 mp = MatVec(fit.r, { srcRigid[i][0], srcRigid[i][1], srcRigid[i][2] });
                        const double dx = (mp[0] + fit.t[0]) - worn.rigidVerts[i][0];
                        const double dy = (mp[1] + fit.t[1]) - worn.rigidVerts[i][1];
                        const double dz = (mp[2] + fit.t[2]) - worn.rigidVerts[i][2];
                        const double d2 = dx * dx + dy * dy + dz * dz;
                        sqSum += d2;
                        maxErr = std::max(maxErr, std::sqrt(d2));
                    }
                    const double maxMm = maxErr * 1000.0;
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
            if (bestExact) return bestExact;

            // Tier 2: Multi-start KD-tree trimmed ICP for non-identical vertex order / counts.
            std::ranges::sort(wornCandidates, [](const WornCandidate& a, const WornCandidate& b) {
                return a.rigidVerts.size() > b.rigidVerts.size();
            });

            const auto groundFull = VoxelDownsample(combinedGround, 0.0005F);
            const auto groundBounds = ComputeBounds(groundFull);
            if (groundFull.size() < 100 || !HasValid3DSpread(groundBounds, 0.05F, 1.20F)) return std::nullopt;

            const auto srcCoarse = VoxelDownsample(groundFull, 0.012F, 600);
            const auto srcMed = VoxelDownsample(groundFull, 0.006F, 2500);
            if (srcCoarse.size() < 40) return std::nullopt;

            KdTree3D coarseTree, medTree, fullTree;
            coarseTree.Build(srcCoarse);
            medTree.Build(srcMed);
            fullTree.Build(groundFull);

            std::array<double, 3> srcEvals{};
            const Mat3 srcAxes = PrincipalAxes(srcCoarse, srcEvals);
            const auto srcCoarseBounds = ComputeBounds(srcCoarse);
            const auto groundRevSample = StrideSample(groundFull, 2000);

            std::vector<std::vector<std::array<float, 3>>> partRevSamples;
            for (const auto& gp : loadedGround) {
                if (gp.verts.size() >= 100) partRevSamples.push_back(StrideSample(gp.verts, 1000));
            }

            constexpr double kPi = 3.14159265358979323846;
            const std::size_t maxWornChecks = std::min<std::size_t>(wornCandidates.size(), 3);
            for (std::size_t wi = 0; wi < maxWornChecks; ++wi) {
                const auto& worn = wornCandidates[wi];
                const auto wornFull = VoxelDownsample(worn.rigidVerts, 0.0005F);
                const auto wornBounds = ComputeBounds(wornFull);
                if (wornFull.size() < 100 || !HasValid3DSpread(wornBounds, 0.05F, 1.20F)) continue;

                const auto dstCoarse = VoxelDownsample(wornFull, 0.012F, 500);
                const auto dstMed = VoxelDownsample(wornFull, 0.006F, 1200);
                const auto dstFine = StrideSample(wornFull, 1200);
                if (dstCoarse.size() < 40) continue;

                std::array<double, 3> dstEvals{};
                const Mat3 dstAxes = PrincipalAxes(dstCoarse, dstEvals);
                const auto dstCoarseBounds = ComputeBounds(dstCoarse);

                // Candidate starting rotations: identity, Constellation prior, PCA permutations,
                // and 90/180-degree axis flips around the Constellation prior.
                std::vector<Mat3> starts;
                starts.reserve(16);
                const Mat3 constPrior = Orthonormalize(Mul(Transpose(worn.skin.r), kConstellationRef.r));
                starts.push_back({ 1, 0, 0, 0, 1, 0, 0, 0, 1 });
                starts.push_back(constPrior);
                constexpr std::array<std::array<double, 3>, 4> kSigns{ {
                    { 1, 1, 1 }, { 1, -1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }
                } };
                const Mat3 srcAxesT = Transpose(srcAxes);
                for (const auto& s : kSigns) {
                    Mat3 scaled{};
                    for (int r = 0; r < 3; ++r)
                        for (int c = 0; c < 3; ++c) scaled[r * 3 + c] = dstAxes[r * 3 + c] * s[c];
                    starts.push_back(Orthonormalize(Mul(scaled, srcAxesT)));
                }
                for (int axis = 0; axis < 3; ++axis) {
                    for (double angle : { 0.5 * kPi, -0.5 * kPi, kPi }) {
                        starts.push_back(Orthonormalize(Mul(constPrior, AxisRotation(axis, angle))));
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
                    const Rigid4 solved = RunTrimmedIcp(coarseTree, dstCoarse, init, 20, 0.90);
                    const double rms = TrimmedForwardRms(coarseTree, dstCoarse, solved, 0.90);
                    coarsePoses.push_back({ rms, solved });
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
                    Rigid4 xf = RunTrimmedIcp(medTree, dstMed, seed, 25, 0.95);
                    xf = RunTrimmedIcp(fullTree, dstFine, xf, 20, 0.95);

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
                    std::nth_element(fwdMm.begin(), fwdMm.begin() + p95Idx, fwdMm.end());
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
        } catch (...) {
            return std::nullopt;
        }
    }
} // namespace SuitProtocol::Grip
