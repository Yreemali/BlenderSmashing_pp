#include "source_core/bsp.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <queue>
#include <sstream>
#include <thread>
#include <vector>

using namespace source_core;

namespace {

constexpr double kOnEps = 0.1;

struct PolyWinding {
  std::vector<Vec3> pts;
};

struct DirPortal {
  int from_cluster = 0;
  int to_cluster = 0;
  PolyWinding winding;
  Vec3 normal{};  // points FROM from_cluster INTO to_cluster
  double dist = 0.0;
  Vec3 origin{};
  double radius = 0.0;

  // Stage 1 (BasePortalVis) & Stage 2 (PortalFlow) word-packed bitsets
  std::vector<uint64_t> mightsee;
  std::vector<uint64_t> visbits;
  int nummightsee = 0;
  std::atomic<bool> done{false};
};

// Standard Valve Source Engine RLE visibility compression (0x00 <run_count> for zero runs)
std::vector<uint8_t> compress_vis_rle(const std::vector<uint8_t> &uncompressed) {
  std::vector<uint8_t> out;
  out.reserve(uncompressed.size());
  size_t i = 0;
  while (i < uncompressed.size()) {
    uint8_t b = uncompressed[i];
    out.push_back(b);
    if (b != 0) {
      ++i;
      continue;
    }
    size_t run = 1;
    while (i + run < uncompressed.size() && uncompressed[i + run] == 0 && run < 255) {
      ++run;
    }
    out.push_back(static_cast<uint8_t>(run));
    i += run;
  }
  return out;
}

// Clip convex 3D polygon to the half-space (p . n >= d - eps)
PolyWinding clip_winding_front(const PolyWinding &in, const Vec3 &n, double d) {
  PolyWinding out;
  if (in.pts.size() < 3) return out;
  const size_t npts = in.pts.size();
  double dists[64];
  std::vector<double> dyn_dists;
  double *dp = (npts <= 64) ? dists : (dyn_dists.resize(npts), dyn_dists.data());
  int front = 0, back = 0;
  for (size_t i = 0; i < npts; ++i) {
    dp[i] = in.pts[i].dot(n) - d;
    if (dp[i] > kOnEps) ++front;
    else if (dp[i] < -kOnEps) ++back;
  }
  if (front == 0) return out;
  if (back == 0) return in;

  out.pts.reserve(npts + 2);
  for (size_t i = 0; i < npts; ++i) {
    size_t j = (i + 1) % npts;
    const Vec3 &p1 = in.pts[i];
    const Vec3 &p2 = in.pts[j];
    double d1 = dp[i], d2 = dp[j];
    if (d1 >= -kOnEps) out.pts.push_back(p1);
    if ((d1 > kOnEps && d2 < -kOnEps) || (d1 < -kOnEps && d2 > kOnEps)) {
      double t = d1 / (d1 - d2);
      out.pts.push_back(p1 + (p2 - p1) * t);
    }
  }
  if (out.pts.size() < 3) out.pts.clear();
  return out;
}

bool winding_has_point_front(const PolyWinding &w, const Vec3 &n, double d) {
  for (const auto &pt : w.pts) {
    if (pt.dot(n) - d > kOnEps) return true;
  }
  return false;
}

bool winding_has_point_back(const PolyWinding &w, const Vec3 &n, double d) {
  for (const auto &pt : w.pts) {
    if (pt.dot(n) - d < -kOnEps) return true;
  }
  return false;
}

// Valve / Quake ClipToSeperator:
// Forms 3D separating planes from edges of `source` and vertices of `pass` (all of `source` behind,
// all of `pass` in front), and clips `target` to the visible 3D frustum cone!
PolyWinding clip_to_seperator(const PolyWinding &source, const PolyWinding &pass,
                              PolyWinding target, bool flip_clip) {
  if (source.pts.size() < 3 || pass.pts.size() < 3 || target.pts.size() < 3) return target;
  const size_t ns = source.pts.size();
  const size_t np = pass.pts.size();

  for (size_t i = 0; i < ns; ++i) {
    const Vec3 &p1 = source.pts[i];
    const Vec3 &p2 = source.pts[(i + 1) % ns];
    Vec3 v1 = p2 - p1;
    if (v1.length_sq() < 1e-4) continue;

    for (size_t j = 0; j < np; ++j) {
      Vec3 v2 = pass.pts[j] - p1;
      Vec3 n = v1.cross(v2);
      double nl = n.length();
      if (nl < 1e-3) continue;
      n = n / nl;
      double d = pass.pts[j].dot(n);

      bool fliptest = false;
      bool valid = true;
      for (size_t k = 0; k < ns; ++k) {
        if (k == i || k == (i + 1) % ns) continue;
        double dd = source.pts[k].dot(n) - d;
        if (dd < -kOnEps) {
          fliptest = false;
          break;
        } else if (dd > kOnEps) {
          fliptest = true;
          break;
        }
      }
      if (fliptest) {
        n = n * -1.0;
        d = -d;
      }

      for (size_t k = 0; k < ns; ++k) {
        if (source.pts[k].dot(n) - d > kOnEps) {
          valid = false;
          break;
        }
      }
      if (!valid) continue;
      int pass_front = 0;
      for (size_t k = 0; k < np; ++k) {
        double dd = pass.pts[k].dot(n) - d;
        if (dd < -kOnEps) {
          valid = false;
          break;
        }
        if (dd > kOnEps) ++pass_front;
      }
      if (!valid || pass_front == 0) continue;

      if (flip_clip) {
        n = n * -1.0;
        d = -d;
      }
      target = clip_winding_front(target, n, d);
      if (target.pts.size() < 3) return target;
      break;
    }
  }
  return target;
}

bool parse_prt1(const std::filesystem::path &prt_p, int32_t &num_clusters,
                const std::vector<Vec3> &cluster_centers,
                std::vector<std::unique_ptr<DirPortal>> &dir_portals) {
  std::ifstream ifs(prt_p);
  if (!ifs) return false;
  std::string magic;
  int32_t n_portals = 0;
  if (!(ifs >> magic >> num_clusters >> n_portals) || magic != "PRT1" || num_clusters <= 0) {
    return false;
  }
  std::string line;
  std::getline(ifs, line);
  dir_portals.reserve(static_cast<size_t>(std::max(0, n_portals)) * 2);

  while (std::getline(ifs, line)) {
    if (line.empty()) continue;
    for (char &ch : line) {
      if (ch == '(' || ch == ')') ch = ' ';
    }
    std::istringstream iss(line);
    int npts = 0, c0 = 0, c1 = 0;
    if (!(iss >> npts >> c0 >> c1) || npts < 3) continue;
    if (c0 < 0 || c0 >= num_clusters || c1 < 0 || c1 >= num_clusters || c0 == c1) continue;

    PolyWinding w;
    w.pts.reserve(static_cast<size_t>(npts));
    for (int i = 0; i < npts; ++i) {
      Vec3 pt{};
      if (iss >> pt.x >> pt.y >> pt.z) w.pts.push_back(pt);
    }
    if (w.pts.size() < 3) continue;

    Vec3 n = (w.pts[1] - w.pts[0]).cross(w.pts[2] - w.pts[0]);
    double nl = n.length();
    if (nl < 1e-6) continue;
    n = n / nl;
    double d = w.pts[0].dot(n);

    if (static_cast<size_t>(c1) < cluster_centers.size() &&
        static_cast<size_t>(c0) < cluster_centers.size()) {
      Vec3 dir01 = cluster_centers[static_cast<size_t>(c1)] - cluster_centers[static_cast<size_t>(c0)];
      if (n.dot(dir01) < 0.0) {
        n = n * -1.0;
        d = -d;
        std::reverse(w.pts.begin(), w.pts.end());
      }
    }

    Vec3 org{};
    for (const auto &pt : w.pts) org += pt;
    org = org / static_cast<double>(w.pts.size());
    double rad = 0.0;
    for (const auto &pt : w.pts) rad = std::max(rad, (pt - org).length());

    auto fwd = std::make_unique<DirPortal>();
    fwd->from_cluster = c0;
    fwd->to_cluster = c1;
    fwd->winding = w;
    fwd->normal = n;
    fwd->dist = d;
    fwd->origin = org;
    fwd->radius = rad;
    dir_portals.push_back(std::move(fwd));

    auto rev = std::make_unique<DirPortal>();
    rev->from_cluster = c1;
    rev->to_cluster = c0;
    rev->winding = std::move(w);
    std::reverse(rev->winding.pts.begin(), rev->winding.pts.end());
    rev->normal = n * -1.0;
    rev->dist = -d;
    rev->origin = org;
    rev->radius = rad;
    dir_portals.push_back(std::move(rev));
  }
  return true;
}

inline void bitset_set(std::vector<uint64_t> &bs, int bit) {
  bs[static_cast<size_t>(bit >> 6)] |= (1ull << (bit & 63));
}
inline bool bitset_get(const std::vector<uint64_t> &bs, int bit) {
  return (bs[static_cast<size_t>(bit >> 6)] & (1ull << (bit & 63))) != 0;
}

}  // namespace

int main(int argc, char **argv) {
  auto t0 = std::chrono::steady_clock::now();
  std::string bsp_path;
  bool fast_vis = false;
  bool verbose = false;
  double radius_override = 0.0;  // 0 = unlimited visibility distance
  int num_threads = std::max(1u, std::thread::hardware_concurrency());

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-fast") {
      fast_vis = true;
    } else if (arg == "-radius_override" && i + 1 < argc) {
      radius_override = std::max(0.0, std::atof(argv[++i]));
    } else if (arg == "-threads" && i + 1 < argc) {
      num_threads = std::max(1, std::atoi(argv[++i]));
    } else if (arg == "-v" || arg == "-verbose") {
      verbose = true;
    } else if (arg == "-low" || arg == "-nosort" || arg == "-tmpin" || arg == "-tmpout") {
      // Standard Valve vvis flags
    } else if (arg == "-game" && i + 1 < argc) {
      ++i;
    } else if (!arg.empty() && arg[0] != '-') {
      bsp_path = arg;
    }
  }
  if (bsp_path.empty()) {
    std::cerr << "Usage: vvis [-fast] [-radius_override N] [-threads N] <map.bsp>\n";
    return 1;
  }

  std::filesystem::path p(bsp_path);
  if (p.extension() != ".bsp") p.replace_extension(".bsp");
  std::filesystem::path prt_p = p;
  prt_p.replace_extension(".prt");

  std::cout << "Valve Software - vvis (Hammer++ Native C++20 BasePortalVis + PortalFlow)\n";
  std::cout << num_threads << " threads" << (fast_vis ? " (fastvis = true)" : "")
            << (radius_override > 0.0 ? (" radius_override=" + std::to_string(static_cast<int>(radius_override))) : "")
            << "\n";
  std::cout << "reading " << p.string() << "\n";

  std::string err;
  BspFile bsp;
  if (!bsp.load(p.string(), &err)) {
    std::cerr << "Error loading BSP: " << err << "\n";
    return 1;
  }

  auto leafs = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);
  int max_c = 0;
  for (const auto &lf : leafs) {
    if (lf.cluster > max_c) max_c = lf.cluster;
  }
  std::vector<Vec3> cluster_centers(static_cast<size_t>(max_c + 1));
  std::vector<int> cluster_counts(static_cast<size_t>(max_c + 1), 0);
  for (const auto &lf : leafs) {
    if (lf.cluster >= 0 && lf.cluster <= max_c) {
      cluster_centers[static_cast<size_t>(lf.cluster)] += Vec3{
          0.5 * (lf.mins[0] + lf.maxs[0]),
          0.5 * (lf.mins[1] + lf.maxs[1]),
          0.5 * (lf.mins[2] + lf.maxs[2]),
      };
      cluster_counts[static_cast<size_t>(lf.cluster)]++;
    }
  }
  for (int c = 0; c <= max_c; ++c) {
    if (cluster_counts[static_cast<size_t>(c)] > 1) {
      cluster_centers[static_cast<size_t>(c)] =
          cluster_centers[static_cast<size_t>(c)] / static_cast<double>(cluster_counts[static_cast<size_t>(c)]);
    }
  }

  int32_t num_clusters = max_c + 1;
  std::vector<std::unique_ptr<DirPortal>> dir_portals;
  if (!parse_prt1(prt_p, num_clusters, cluster_centers, dir_portals)) {
    num_clusters = max_c + 1;
  }

  const size_t n_portals = dir_portals.size();
  const size_t n_words = static_cast<size_t>((num_clusters + 63) / 64);
  std::cout << num_clusters << " portalclusters\n";
  std::cout << (n_portals / 2) << " numportals\n";

  std::vector<std::vector<size_t>> out_portals(static_cast<size_t>(num_clusters));
  for (size_t pi = 0; pi < n_portals; ++pi) {
    out_portals[static_cast<size_t>(dir_portals[pi]->from_cluster)].push_back(pi);
    dir_portals[pi]->mightsee.assign(n_words, 0ull);
    dir_portals[pi]->visbits.assign(n_words, 0ull);
  }

  // ==================== STAGE 1: Valve BasePortalVis ====================
  // Exact half-space flood-fill per directed portal to compute tight `mightsee` bitsets.
  {
    std::atomic<size_t> next_p{0};
    auto base_worker = [&]() {
      std::vector<uint8_t> visited(static_cast<size_t>(num_clusters), 0);
      std::vector<int> q;
      q.reserve(static_cast<size_t>(num_clusters));
      while (true) {
        size_t pi = next_p.fetch_add(1);
        if (pi >= n_portals) break;
        DirPortal &src = *dir_portals[pi];
        std::fill(visited.begin(), visited.end(), 0);
        q.clear();
        visited[static_cast<size_t>(src.from_cluster)] = 1;
        visited[static_cast<size_t>(src.to_cluster)] = 1;
        bitset_set(src.mightsee, src.to_cluster);
        q.push_back(src.to_cluster);

        for (size_t head = 0; head < q.size(); ++head) {
          int cur = q[head];
          for (size_t npi : out_portals[static_cast<size_t>(cur)]) {
            const DirPortal &np = *dir_portals[npi];
            if (visited[static_cast<size_t>(np.to_cluster)]) continue;
            // Bounding sphere quick reject against radius_override
            if (radius_override > 0.0) {
              double dist = (np.origin - src.origin).length() - src.radius - np.radius;
              if (dist > radius_override) continue;
            }
            // Target portal must lie (at least partially) in front of source portal plane
            if (!winding_has_point_front(np.winding, src.normal, src.dist)) continue;
            // Source portal must lie (at least partially) behind target portal plane
            if (!winding_has_point_back(src.winding, np.normal, np.dist)) continue;

            visited[static_cast<size_t>(np.to_cluster)] = 1;
            bitset_set(src.mightsee, np.to_cluster);
            q.push_back(np.to_cluster);
          }
        }
        int cnt = 0;
        for (uint64_t w : src.mightsee) cnt += std::popcount(w);
        src.nummightsee = cnt;
      }
    };
    int workers = std::min<int>(num_threads, std::max<int>(1, static_cast<int>(n_portals)));
    std::vector<std::thread> threads;
    for (int t = 0; t < workers; ++t) threads.emplace_back(base_worker);
    for (auto &th : threads) th.join();
    if (verbose) std::cout << "BasePortalVis complete\n";
  }

  // ==================== STAGE 2: Valve PortalSort + Exact Unlimited-Depth PortalFlow ====================
  if (!fast_vis && n_portals > 0) {
    // Sort portals by nummightsee ascending so simpler portals finish first and tighten downstream mightsee!
    std::vector<size_t> sorted_portals(n_portals);
    std::iota(sorted_portals.begin(), sorted_portals.end(), 0);
    std::sort(sorted_portals.begin(), sorted_portals.end(), [&](size_t a, size_t b) {
      return dir_portals[a]->nummightsee < dir_portals[b]->nummightsee;
    });

    std::atomic<size_t> next_sorted{0};
    auto flow_worker = [&]() {
      while (true) {
        size_t si = next_sorted.fetch_add(1);
        if (si >= n_portals) break;
        size_t pi = sorted_portals[si];
        DirPortal &src = *dir_portals[pi];
        std::vector<uint64_t> pvis(n_words, 0ull);
        bitset_set(pvis, src.to_cluster);

        // Exact unlimited-depth RecursiveLeafFlow with mightsee bitset intersection pruning
        auto recurse = [&](auto &&self, int leaf_num, const PolyWinding &source_w,
                           const PolyWinding &pass_w, const std::vector<uint64_t> &cur_might,
                           int depth) -> void {
          for (size_t npi : out_portals[static_cast<size_t>(leaf_num)]) {
            const DirPortal &np = *dir_portals[npi];
            if (!bitset_get(cur_might, np.to_cluster)) continue;

            // Intersect current `might` with either exact finished `visbits` or `mightsee` of target portal!
            const auto &np_bits = np.done.load(std::memory_order_acquire) ? np.visbits : np.mightsee;
            std::vector<uint64_t> next_might(n_words, 0ull);
            bool has_new = false;
            for (size_t w = 0; w < n_words; ++w) {
              uint64_t m = cur_might[w] & np_bits[w];
              next_might[w] = m;
              if ((m & ~pvis[w]) != 0ull) has_new = true;
            }
            if (!has_new && bitset_get(pvis, np.to_cluster)) continue;

            // Optional -radius_override cull
            if (radius_override > 0.0) {
              double dist = (np.origin - src.origin).length() - src.radius - np.radius;
              if (dist > radius_override) continue;
            }

            // 1. Target portal must have geometry in front of source portal plane
            PolyWinding target = clip_winding_front(np.winding, src.normal, src.dist);
            if (target.pts.size() < 3) continue;

            // 2. Source portal must have geometry behind target portal plane
            PolyWinding back_src = clip_winding_front(source_w, np.normal * -1.0, -np.dist);
            if (back_src.pts.size() < 3) continue;

            // 3. Exact 3D separating-plane frustum clipping
            if (depth >= 1) {
              target = clip_to_seperator(back_src, pass_w, std::move(target), false);
              if (target.pts.size() < 3) continue;
              target = clip_to_seperator(pass_w, back_src, std::move(target), true);
              if (target.pts.size() < 3) continue;
            }

            bitset_set(pvis, np.to_cluster);
            if (has_new) {
              self(self, np.to_cluster, back_src, target, next_might, depth + 1);
            }
          }
        };

        recurse(recurse, src.to_cluster, src.winding, src.winding, src.mightsee, 0);
        src.visbits = std::move(pvis);
        src.done.store(true, std::memory_order_release);
      }
    };

    int workers = std::min<int>(num_threads, std::max<int>(1, static_cast<int>(n_portals)));
    std::vector<std::thread> threads;
    for (int t = 0; t < workers; ++t) threads.emplace_back(flow_worker);
    for (auto &th : threads) th.join();
    if (verbose) std::cout << "PortalFlow complete\n";
  }

  // Assemble per-cluster byte PVS from outgoing portals
  int32_t row_bytes = (num_clusters + 7) / 8;
  std::vector<std::vector<uint8_t>> pvs(static_cast<size_t>(num_clusters),
                                        std::vector<uint8_t>(static_cast<size_t>(row_bytes), 0));
  auto set_bit = [](std::vector<uint8_t> &row, int c) {
    row[static_cast<size_t>(c >> 3)] |= static_cast<uint8_t>(1u << (c & 7));
  };
  auto get_bit = [](const std::vector<uint8_t> &row, int c) -> bool {
    return (row[static_cast<size_t>(c >> 3)] & static_cast<uint8_t>(1u << (c & 7))) != 0;
  };

  for (int c = 0; c < num_clusters; ++c) {
    auto &row = pvs[static_cast<size_t>(c)];
    set_bit(row, c);
    if (n_portals == 0) {
      std::fill(row.begin(), row.end(), 0xFF);
      continue;
    }
    for (size_t pi : out_portals[static_cast<size_t>(c)]) {
      const auto &bits = fast_vis ? dir_portals[pi]->mightsee : dir_portals[pi]->visbits;
      for (int t = 0; t < num_clusters; ++t) {
        if (bitset_get(bits, t)) set_bit(row, t);
      }
    }
  }

  // Symmetrize PVS (required by Source Engine: if A sees B, B sees A)
  for (int a = 0; a < num_clusters; ++a) {
    for (int b = a + 1; b < num_clusters; ++b) {
      if (get_bit(pvs[static_cast<size_t>(a)], b) || get_bit(pvs[static_cast<size_t>(b)], a)) {
        set_bit(pvs[static_cast<size_t>(a)], b);
        set_bit(pvs[static_cast<size_t>(b)], a);
      }
    }
  }

  // Compute PAS (1-hop union of PVS)
  std::vector<std::vector<uint8_t>> pas(static_cast<size_t>(num_clusters),
                                        std::vector<uint8_t>(static_cast<size_t>(row_bytes), 0));
  int64_t total_vis = 0, total_aud = 0;
  for (int a = 0; a < num_clusters; ++a) {
    pas[static_cast<size_t>(a)] = pvs[static_cast<size_t>(a)];
    for (int b = 0; b < num_clusters; ++b) {
      if (get_bit(pvs[static_cast<size_t>(a)], b)) {
        ++total_vis;
        for (int k = 0; k < row_bytes; ++k) {
          pas[static_cast<size_t>(a)][static_cast<size_t>(k)] |= pvs[static_cast<size_t>(b)][static_cast<size_t>(k)];
        }
      }
    }
    for (int b = 0; b < num_clusters; ++b) {
      if (get_bit(pas[static_cast<size_t>(a)], b)) ++total_aud;
    }
  }

  // Pack Valve dvis_t with genuine RLE compression
  size_t header_sz = sizeof(int32_t) + static_cast<size_t>(num_clusters) * 2 * sizeof(int32_t);
  std::vector<uint8_t> vis_lump(header_sz, 0);
  std::memcpy(vis_lump.data(), &num_clusters, sizeof(int32_t));
  size_t raw_bytes_total = static_cast<size_t>(num_clusters) * 2 * static_cast<size_t>(row_bytes);

  for (int32_t c = 0; c < num_clusters; ++c) {
    auto pvs_rle = compress_vis_rle(pvs[static_cast<size_t>(c)]);
    int32_t pvs_ofs = static_cast<int32_t>(vis_lump.size());
    vis_lump.insert(vis_lump.end(), pvs_rle.begin(), pvs_rle.end());

    auto pas_rle = compress_vis_rle(pas[static_cast<size_t>(c)]);
    int32_t pas_ofs = static_cast<int32_t>(vis_lump.size());
    vis_lump.insert(vis_lump.end(), pas_rle.begin(), pas_rle.end());

    size_t entry_off = sizeof(int32_t) + static_cast<size_t>(c) * 2 * sizeof(int32_t);
    std::memcpy(vis_lump.data() + entry_off, &pvs_ofs, sizeof(int32_t));
    std::memcpy(vis_lump.data() + entry_off + sizeof(int32_t), &pas_ofs, sizeof(int32_t));
  }

  bsp.lumps[LUMP_VISIBILITY] = std::move(vis_lump);
  if (!bsp.save(p.string(), &err)) {
    std::cerr << "Error writing BSP: " << err << "\n";
    return 1;
  }

  auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "Average clusters visible: " << (num_clusters > 0 ? total_vis / num_clusters : 0) << "\n";
  std::cout << "Average clusters audible: " << (num_clusters > 0 ? total_aud / num_clusters : 0) << "\n";
  std::cout << "visdatasize:" << bsp.lumps[LUMP_VISIBILITY].size()
            << "  compressed from " << (header_sz + raw_bytes_total) << "\n";
  std::cout << "writing " << p.string() << "\n";
  std::cout << elapsed << " seconds elapsed\n";
  return 0;
}
