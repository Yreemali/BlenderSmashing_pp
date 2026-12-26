#include "source_core/bsp.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <queue>
#include <sstream>
#include <thread>
#include <vector>

using namespace source_core;

namespace {

struct PrtPortal {
  int c0 = 0;
  int c1 = 0;
  Vec3 center{};
  Vec3 normal{};
  double radius = 0.0;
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

bool parse_prt1(const std::filesystem::path &prt_p, int32_t &num_clusters,
                std::vector<PrtPortal> &portals) {
  std::ifstream ifs(prt_p);
  if (!ifs) return false;
  std::string magic;
  int32_t n_portals = 0;
  if (!(ifs >> magic >> num_clusters >> n_portals) || magic != "PRT1" || num_clusters <= 0) {
    return false;
  }
  std::string line;
  std::getline(ifs, line);  // finish header line
  portals.reserve(static_cast<size_t>(std::max(0, n_portals)));

  while (std::getline(ifs, line)) {
    if (line.empty()) continue;
    // Strip '(' and ')' for clean parsing
    for (char &ch : line) {
      if (ch == '(' || ch == ')') ch = ' ';
    }
    std::istringstream iss(line);
    int npts = 0, c0 = 0, c1 = 0;
    if (!(iss >> npts >> c0 >> c1) || npts < 3) continue;
    std::vector<Vec3> pts;
    pts.reserve(static_cast<size_t>(npts));
    for (int i = 0; i < npts; ++i) {
      Vec3 p{};
      if (iss >> p.x >> p.y >> p.z) pts.push_back(p);
    }
    if (pts.size() < 3) continue;

    Vec3 cen{};
    for (const auto &p : pts) cen += p;
    cen = cen / static_cast<double>(pts.size());
    double rad = 0.0;
    for (const auto &p : pts) rad = std::max(rad, (p - cen).length());

    Vec3 e1 = pts[1] - pts[0];
    Vec3 e2 = pts[2] - pts[0];
    Vec3 n = e1.cross(e2);
    double nl = n.length();
    if (nl > 1e-6) n = n / nl;

    portals.push_back({c0, c1, cen, n, rad});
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

  std::cout << "Valve Software - vvis (BlenderSmashing++ Native C++20 Multi-Threaded)\n";
  std::cout << num_threads << " threads" << (fast_vis ? " (fastvis = true)" : "") << "\n";
  std::cout << "reading " << p.string() << "\n";

  std::string err;
  BspFile bsp;
  if (!bsp.load(p.string(), &err)) {
    std::cerr << "Error loading BSP: " << err << "\n";
    return 1;
  }

  int32_t num_clusters = 1;
  std::vector<PrtPortal> portals;
  if (!parse_prt1(prt_p, num_clusters, portals)) {
    // Fallback to leaf cluster count in BSP
    auto leafs = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);
    int max_c = 0;
    for (const auto &lf : leafs) {
      if (lf.cluster > max_c) max_c = lf.cluster;
    }
    num_clusters = max_c + 1;
  }

  std::cout << num_clusters << " portalclusters\n";
  std::cout << portals.size() << " numportals\n";

  // Build cluster adjacency list & cluster centers
  struct AdjEdge {
    int target;
    size_t portal_idx;
  };
  std::vector<std::vector<AdjEdge>> adj(static_cast<size_t>(num_clusters));
  std::vector<Vec3> cluster_center(static_cast<size_t>(num_clusters));
  {
    auto leafs = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);
    for (const auto &lf : leafs) {
      if (lf.cluster >= 0 && lf.cluster < num_clusters) {
        cluster_center[static_cast<size_t>(lf.cluster)] = {
            0.5 * (lf.mins[0] + lf.maxs[0]),
            0.5 * (lf.mins[1] + lf.maxs[1]),
            0.5 * (lf.mins[2] + lf.maxs[2]),
        };
      }
    }
  }
  for (size_t pi = 0; pi < portals.size(); ++pi) {
    int a = portals[pi].c0, b = portals[pi].c1;
    if (a >= 0 && a < num_clusters && b >= 0 && b < num_clusters && a != b) {
      adj[static_cast<size_t>(a)].push_back({b, pi});
      adj[static_cast<size_t>(b)].push_back({a, pi});
    }
  }

  // Multi-threaded PVS calculation via portal-flow BFS with forward-hemisphere culling
  int32_t row_bytes = (num_clusters + 7) / 8;
  std::vector<std::vector<uint8_t>> pvs(static_cast<size_t>(num_clusters),
                                        std::vector<uint8_t>(static_cast<size_t>(row_bytes), 0));

  auto set_bit = [](std::vector<uint8_t> &row, int c) {
    row[static_cast<size_t>(c >> 3)] |= static_cast<uint8_t>(1u << (c & 7));
  };
  auto get_bit = [](const std::vector<uint8_t> &row, int c) -> bool {
    return (row[static_cast<size_t>(c >> 3)] & static_cast<uint8_t>(1u << (c & 7))) != 0;
  };

  auto compute_range = [&](int c_start, int c_end) {
    for (int src = c_start; src < c_end; ++src) {
      auto &row = pvs[static_cast<size_t>(src)];
      set_bit(row, src);
      if (portals.empty()) {
        // Single-cluster or no-portal fallback: mark all clusters visible
        std::fill(row.begin(), row.end(), 0xFF);
        continue;
      }

      // BFS through connected portals (fast_vis: max 2 hops; full: directional flow up to 6 hops)
      const int max_hops = fast_vis ? 2 : 6;
      struct State {
        int cluster;
        int hops;
        Vec3 entry_dir;
      };
      std::vector<int> best_hop(static_cast<size_t>(num_clusters), 999);
      std::queue<State> q;
      best_hop[static_cast<size_t>(src)] = 0;
      q.push({src, 0, {0, 0, 0}});

      while (!q.empty()) {
        State cur = q.front();
        q.pop();
        if (cur.hops >= max_hops) continue;

        for (const auto &e : adj[static_cast<size_t>(cur.cluster)]) {
          int nxt = e.target;
          if (best_hop[static_cast<size_t>(nxt)] <= cur.hops + 1) continue;

          Vec3 step_dir = cluster_center[static_cast<size_t>(nxt)] - cluster_center[static_cast<size_t>(cur.cluster)];
          double sl = step_dir.length();
          if (sl > 1e-3) step_dir = step_dir / sl;

          // Prevent U-turn portal sightlines (can't see back behind an opaque corner after 2+ hops!)
          if (cur.hops >= 2 && cur.entry_dir.dot(step_dir) < -0.25) {
            continue;
          }

          best_hop[static_cast<size_t>(nxt)] = cur.hops + 1;
          set_bit(row, nxt);
          Vec3 next_dir = (cur.hops == 0) ? step_dir : (cur.entry_dir * 0.65 + step_dir * 0.35);
          double nl = next_dir.length();
          if (nl > 1e-6) next_dir = next_dir / nl;
          q.push({nxt, cur.hops + 1, next_dir});
        }
      }
    }
  };

  int workers = std::min(num_threads, std::max(1, num_clusters));
  std::vector<std::thread> threads;
  int chunk = (num_clusters + workers - 1) / workers;
  for (int t = 0; t < workers; ++t) {
    int s = t * chunk;
    int e = std::min(num_clusters, s + chunk);
    if (s < e) threads.emplace_back(compute_range, s, e);
  }
  for (auto &th : threads) th.join();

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
