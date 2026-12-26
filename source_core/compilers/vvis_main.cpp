#include "source_core/bsp.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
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
  std::vector<double> dists(npts);
  int front = 0, back = 0;
  for (size_t i = 0; i < npts; ++i) {
    dists[i] = in.pts[i].dot(n) - d;
    if (dists[i] > kOnEps) ++front;
    else if (dists[i] < -kOnEps) ++back;
  }
  if (front == 0) return out;  // entirely behind or coplanar
  if (back == 0) return in;    // entirely in front

  out.pts.reserve(npts + 2);
  for (size_t i = 0; i < npts; ++i) {
    size_t j = (i + 1) % npts;
    const Vec3 &p1 = in.pts[i];
    const Vec3 &p2 = in.pts[j];
    double d1 = dists[i], d2 = dists[j];
    if (d1 >= -kOnEps) out.pts.push_back(p1);
    if ((d1 > kOnEps && d2 < -kOnEps) || (d1 < -kOnEps && d2 > kOnEps)) {
      double t = d1 / (d1 - d2);
      out.pts.push_back(p1 + (p2 - p1) * t);
    }
  }
  if (out.pts.size() < 3) out.pts.clear();
  return out;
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

      // Verify all other vertices of `source` are on the same side of this plane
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

      // Check that all vertices of `source` are <= d + eps and all vertices of `pass` are >= d - eps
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
      break;  // found exact supporting plane for edge i
    }
  }
  return target;
}

bool parse_prt1(const std::filesystem::path &prt_p, int32_t &num_clusters,
                const std::vector<Vec3> &cluster_centers,
                std::vector<DirPortal> &dir_portals) {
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

    // Orient forward portal (c0 -> c1) so normal points toward c1's center
    if (static_cast<size_t>(c1) < cluster_centers.size() &&
        static_cast<size_t>(c0) < cluster_centers.size()) {
      Vec3 dir01 = cluster_centers[static_cast<size_t>(c1)] - cluster_centers[static_cast<size_t>(c0)];
      if (n.dot(dir01) < 0.0) {
        n = n * -1.0;
        d = -d;
        std::reverse(w.pts.begin(), w.pts.end());
      }
    }

    // Forward directed portal: c0 -> c1
    dir_portals.push_back({c0, c1, w, n, d});
    // Reverse directed portal: c1 -> c0
    PolyWinding rw = w;
    std::reverse(rw.pts.begin(), rw.pts.end());
    dir_portals.push_back({c1, c0, std::move(rw), n * -1.0, -d});
  }
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  auto t0 = std::chrono::steady_clock::now();
  std::string bsp_path;
  bool fast_vis = false;
  int num_threads = std::max(1u, std::thread::hardware_concurrency());

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-fast") {
      fast_vis = true;
    } else if (arg == "-threads" && i + 1 < argc) {
      num_threads = std::max(1, std::atoi(argv[++i]));
    } else if (arg == "-game" && i + 1 < argc) {
      ++i;
    } else if (!arg.empty() && arg[0] != '-') {
      bsp_path = arg;
    }
  }
  if (bsp_path.empty()) {
    std::cerr << "Usage: vvis [-fast] [-threads N] <map.bsp>\n";
    return 1;
  }

  std::filesystem::path p(bsp_path);
  if (p.extension() != ".bsp") p.replace_extension(".bsp");
  std::filesystem::path prt_p = p;
  prt_p.replace_extension(".prt");

  std::cout << "Valve Software - vvis (BlenderSmashing++ Native C++20 3D PortalFlow)\n";
  std::cout << num_threads << " threads" << (fast_vis ? " (fastvis = true)" : "") << "\n";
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
  for (const auto &lf : leafs) {
    if (lf.cluster >= 0 && lf.cluster <= max_c) {
      cluster_centers[static_cast<size_t>(lf.cluster)] = {
          0.5 * (lf.mins[0] + lf.maxs[0]),
          0.5 * (lf.mins[1] + lf.maxs[1]),
          0.5 * (lf.mins[2] + lf.maxs[2]),
      };
    }
  }

  int32_t num_clusters = max_c + 1;
  std::vector<DirPortal> dir_portals;
  if (!parse_prt1(prt_p, num_clusters, cluster_centers, dir_portals)) {
    num_clusters = max_c + 1;
  }

  std::cout << num_clusters << " portalclusters\n";
  std::cout << (dir_portals.size() / 2) << " numportals\n";

  std::vector<std::vector<size_t>> out_portals(static_cast<size_t>(num_clusters));
  for (size_t pi = 0; pi < dir_portals.size(); ++pi) {
    out_portals[static_cast<size_t>(dir_portals[pi].from_cluster)].push_back(pi);
  }

  int32_t row_bytes = (num_clusters + 7) / 8;
  std::vector<std::vector<uint8_t>> pvs(static_cast<size_t>(num_clusters),
                                        std::vector<uint8_t>(static_cast<size_t>(row_bytes), 0));
  auto set_bit = [](std::vector<uint8_t> &row, int c) {
    row[static_cast<size_t>(c >> 3)] |= static_cast<uint8_t>(1u << (c & 7));
  };
  auto get_bit = [](const std::vector<uint8_t> &row, int c) -> bool {
    return (row[static_cast<size_t>(c >> 3)] & static_cast<uint8_t>(1u << (c & 7))) != 0;
  };

  // Multi-threaded 3D Frustum-Clipped PortalFlow (Valve BasePortalVis + RecursiveLeafFlow)
  std::atomic<int> next_cluster{0};
  const int max_depth = fast_vis ? 2 : 7;
  const int max_steps_per_portal = fast_vis ? 256 : 4096;

  auto worker = [&]() {
    std::vector<uint8_t> in_path(static_cast<size_t>(num_clusters), 0);
    while (true) {
      int src = next_cluster.fetch_add(1);
      if (src >= num_clusters) break;
      auto &row = pvs[static_cast<size_t>(src)];
      set_bit(row, src);
      if (dir_portals.empty()) {
        std::fill(row.begin(), row.end(), 0xFF);
        continue;
      }

      for (size_t p_idx : out_portals[static_cast<size_t>(src)]) {
        const auto &src_portal = dir_portals[p_idx];
        set_bit(row, src_portal.to_cluster);
        int steps = 0;

        std::fill(in_path.begin(), in_path.end(), 0);
        in_path[static_cast<size_t>(src)] = 1;
        in_path[static_cast<size_t>(src_portal.to_cluster)] = 1;

        auto flow = [&](auto &&self, int cur_leaf, const PolyWinding &source_w,
                        const PolyWinding &pass_w, int depth) -> void {
          if (depth >= max_depth || steps >= max_steps_per_portal) return;
          for (size_t np_idx : out_portals[static_cast<size_t>(cur_leaf)]) {
            const auto &np = dir_portals[np_idx];
            if (in_path[static_cast<size_t>(np.to_cluster)]) continue;
            if (++steps > max_steps_per_portal) return;

            // 1. Target portal must have geometry in front of the source portal's plane
            PolyWinding target = clip_winding_front(np.winding, src_portal.normal, src_portal.dist);
            if (target.pts.size() < 3) continue;

            // 2. Source portal must have geometry behind the target portal's plane (facing into it)
            PolyWinding back_src = clip_winding_front(source_w, np.normal * -1.0, -np.dist);
            if (back_src.pts.size() < 3) continue;

            // 3. Exact 3D separating-plane frustum clipping (source -> pass -> target)
            if (!fast_vis && depth >= 1) {
              target = clip_to_seperator(back_src, pass_w, std::move(target), false);
              if (target.pts.size() < 3) continue;
              target = clip_to_seperator(pass_w, back_src, std::move(target), true);
              if (target.pts.size() < 3) continue;
            }

            set_bit(row, np.to_cluster);
            in_path[static_cast<size_t>(np.to_cluster)] = 1;
            self(self, np.to_cluster, back_src, target, depth + 1);
            in_path[static_cast<size_t>(np.to_cluster)] = 0;
          }
        };

        flow(flow, src_portal.to_cluster, src_portal.winding, src_portal.winding, 1);
      }
    }
  };

  {
    int workers = std::min(num_threads, std::max(1, num_clusters));
    std::vector<std::thread> threads;
    for (int t = 0; t < workers; ++t) threads.emplace_back(worker);
    for (auto &th : threads) th.join();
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
