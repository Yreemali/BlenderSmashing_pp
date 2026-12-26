#pragma once

#include "source_core/brush.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace source_core {

// Clean-room Valve Source Engine VPhysics (IVP) LUMP_PHYSCOLLIDE (lump 29) builder.
// Produces binary-compatible VPHY / IVPS compact surfaces with balanced ledgetree BVHs
// for world geometry (model 0) and dynamic brush submodels (*1..*N).
namespace vphysics {

constexpr float kHuToMeters = 1.0f / 39.37007874f;

inline void hu_to_ivp(double x, double y, double z, float out[3]) {
  // Source right-handed (X forward, Y left, Z up) -> IVP right-handed (X, -Z, Y) in meters
  out[0] = static_cast<float>(x) * kHuToMeters;
  out[1] = static_cast<float>(-z) * kHuToMeters;
  out[2] = static_cast<float>(y) * kHuToMeters;
}

#pragma pack(push, 1)
struct DPhysModel {
  int32_t modelIndex = 0;
  int32_t dataSize = 0;
  int32_t keydataSize = 0;
  int32_t solidCount = 0;
};

struct VphyCollideHeader {
  char vphysicsID[4] = {'V', 'P', 'H', 'Y'};
  int16_t version = 0x0100;
  int16_t modelType = 0;  // COLLIDE_POLY
  int32_t surfaceSize = 0;
  float dragAxisAreas[3] = {1.0f, 1.0f, 1.0f};
  int32_t axisMapSize = 0;
};

struct IvpCompactSurface {
  float mass_center[3] = {0, 0, 0};
  float rotation_inertia[3] = {1, 1, 1};
  float upper_limit_radius = 1.0f;
  uint32_t max_dev_and_byte_size = 0;  // low 8 bits: dev, high 24 bits: byte_size
  int32_t offset_ledgetree_root = 0;
  int32_t dummy[2] = {0, 0};
  char id[4] = {'I', 'V', 'P', 'S'};
};

struct IvpCompactLedgeHeader {
  int32_t c_point_offset = 0;
  int32_t client_data = 0;
  uint32_t flags_and_size = 0;  // bits 2..3: is_compact=1 (0x04), bits 8..31: size/16
  int16_t n_triangles = 0;
  int16_t for_future_use = 0;
};

struct IvpCompactTriangle {
  uint32_t tri_pierce_mat = 0;
  uint32_t edges[3] = {0, 0, 0};
};

struct IvpCompactPolyPoint {
  float x = 0, y = 0, z = 0, pad = 0;
};

struct IvpCompactLedgetreeNode {
  int32_t offset_right_node = 0;
  int32_t offset_compact_ledge = 0;
  float center[3] = {0, 0, 0};
  float radius = 0.0f;
  uint8_t box_sizes[3] = {255, 255, 255};
  uint8_t free_0 = 0;
};
#pragma pack(pop)

static_assert(sizeof(DPhysModel) == 16, "DPhysModel must be 16 bytes");
static_assert(sizeof(VphyCollideHeader) == 28, "VphyCollideHeader must be 28 bytes");
static_assert(sizeof(IvpCompactSurface) == 48, "IvpCompactSurface must be 48 bytes");
static_assert(sizeof(IvpCompactLedgeHeader) == 16, "IvpCompactLedgeHeader must be 16 bytes");
static_assert(sizeof(IvpCompactTriangle) == 16, "IvpCompactTriangle must be 16 bytes");
static_assert(sizeof(IvpCompactPolyPoint) == 16, "IvpCompactPolyPoint must be 16 bytes");
static_assert(sizeof(IvpCompactLedgetreeNode) == 28, "IvpCompactLedgetreeNode must be 28 bytes");

struct BuiltLedge {
  std::vector<uint8_t> bytes;
  float bmin[3] = {0, 0, 0};
  float bmax[3] = {0, 0, 0};
  float center[3] = {0, 0, 0};
  float radius = 0.0f;
  float volume = 0.0f;
};

// Build a guaranteed-valid 8-vertex, 12-triangle convex box IVP_Compact_Ledge in IVP space.
inline BuiltLedge build_box_ledge_ivp(const float mn[3], const float mx[3]) {
  BuiltLedge out;
  // Slightly inset if large enough to avoid zero-thickness degeneracy
  float bmn[3] = {mn[0], mn[1], mn[2]};
  float bmx[3] = {mx[0], mx[1], mx[2]};
  for (int a = 0; a < 3; ++a) {
    if (bmx[a] - bmn[a] < 0.01f) {
      float mid = 0.5f * (bmn[a] + bmx[a]);
      bmn[a] = mid - 0.005f;
      bmx[a] = mid + 0.005f;
    }
    out.bmin[a] = bmn[a];
    out.bmax[a] = bmx[a];
    out.center[a] = 0.5f * (bmn[a] + bmx[a]);
  }
  float dx = 0.5f * (bmx[0] - bmn[0]);
  float dy = 0.5f * (bmx[1] - bmn[1]);
  float dz = 0.5f * (bmx[2] - bmn[2]);
  out.radius = std::sqrt(dx * dx + dy * dy + dz * dz);
  out.volume = (bmx[0] - bmn[0]) * (bmx[1] - bmn[1]) * (bmx[2] - bmn[2]);

  // 8 corners
  IvpCompactPolyPoint pts[8] = {
      {bmn[0], bmn[1], bmn[2], 0},  // 0
      {bmx[0], bmn[1], bmn[2], 0},  // 1
      {bmx[0], bmx[1], bmn[2], 0},  // 2
      {bmn[0], bmx[1], bmn[2], 0},  // 3
      {bmn[0], bmn[1], bmx[2], 0},  // 4
      {bmx[0], bmn[1], bmx[2], 0},  // 5
      {bmx[0], bmx[1], bmx[2], 0},  // 6
      {bmn[0], bmx[1], bmx[2], 0},  // 7
  };

  // 12 outward CCW triangles (right-handed: (v1-v0)x(v2-v0) points outward)
  static constexpr uint16_t kTris[12][3] = {
      {0, 2, 1}, {0, 3, 2},  // -Z (0,1)
      {4, 5, 6}, {4, 6, 7},  // +Z (2,3)
      {0, 1, 5}, {0, 5, 4},  // -Y (4,5)
      {2, 3, 7}, {2, 7, 6},  // +Y (6,7)
      {0, 4, 7}, {0, 7, 3},  // -X (8,9)
      {1, 2, 6}, {1, 6, 5},  // +X (10,11)
  };
  static constexpr uint16_t kPierce[12] = {2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9};

  // Map directed half-edge (u, v) -> 4-byte word index in triangle array (tri*4 + 1 + e)
  std::map<std::pair<uint16_t, uint16_t>, int> edge_word;
  for (int t = 0; t < 12; ++t) {
    for (int e = 0; e < 3; ++e) {
      uint16_t u = kTris[t][e];
      uint16_t v = kTris[t][(e + 1) % 3];
      edge_word[{u, v}] = t * 4 + 1 + e;
    }
  }

  constexpr uint32_t kLedgeSize = sizeof(IvpCompactLedgeHeader) + 12 * sizeof(IvpCompactTriangle) +
                                  8 * sizeof(IvpCompactPolyPoint);  // 336 bytes (16-byte multiple)
  out.bytes.resize(kLedgeSize, 0);

  IvpCompactLedgeHeader hdr{};
  hdr.c_point_offset = static_cast<int32_t>(sizeof(IvpCompactLedgeHeader) + 12 * sizeof(IvpCompactTriangle));
  hdr.client_data = 0;
  hdr.flags_and_size = ((kLedgeSize / 16u) << 8) | 0x04u;
  hdr.n_triangles = 12;
  hdr.for_future_use = 0;
  std::memcpy(out.bytes.data(), &hdr, sizeof(hdr));

  for (int t = 0; t < 12; ++t) {
    IvpCompactTriangle tri{};
    tri.tri_pierce_mat = (static_cast<uint32_t>(t) & 0xFFFu) |
                         ((static_cast<uint32_t>(kPierce[t]) & 0xFFFu) << 12);
    for (int e = 0; e < 3; ++e) {
      uint16_t u = kTris[t][e];
      uint16_t v = kTris[t][(e + 1) % 3];
      int my_word = t * 4 + 1 + e;
      int opp_word = edge_word[{v, u}];
      int diff = opp_word - my_word;
      tri.edges[e] = static_cast<uint32_t>(u) |
                     ((static_cast<uint32_t>(diff) & 0x7FFFu) << 16);
    }
    std::memcpy(out.bytes.data() + sizeof(hdr) + static_cast<size_t>(t) * sizeof(tri), &tri, sizeof(tri));
  }
  std::memcpy(out.bytes.data() + hdr.c_point_offset, pts, sizeof(pts));
  return out;
}

// Build a convex IVP_Compact_Ledge from a BrushSolid (falls back to exact AABB box if non-manifold).
inline bool build_ledge_from_brush(const BrushSolid &brush, BuiltLedge &out) {
  BBox bb = brush.bounds();
  if (!bb.valid()) return false;

  // Convert brush AABB to IVP space
  float p0[3], p1[3];
  hu_to_ivp(bb.mins.x, bb.mins.y, bb.mins.z, p0);
  hu_to_ivp(bb.maxs.x, bb.maxs.y, bb.maxs.z, p1);
  float mn[3] = {std::min(p0[0], p1[0]), std::min(p0[1], p1[1]), std::min(p0[2], p1[2])};
  float mx[3] = {std::max(p0[0], p1[0]), std::max(p0[1], p1[1]), std::max(p0[2], p1[2])};

  // Deduplicate brush vertices in IVP space
  std::vector<IvpCompactPolyPoint> pts;
  auto add_pt = [&](const Vec3 &v) -> uint16_t {
    float iv[3];
    hu_to_ivp(v.x, v.y, v.z, iv);
    for (size_t i = 0; i < pts.size(); ++i) {
      if (std::abs(pts[i].x - iv[0]) < 1e-3f && std::abs(pts[i].y - iv[1]) < 1e-3f &&
          std::abs(pts[i].z - iv[2]) < 1e-3f) {
        return static_cast<uint16_t>(i);
      }
    }
    pts.push_back({iv[0], iv[1], iv[2], 0.0f});
    return static_cast<uint16_t>(pts.size() - 1);
  };

  struct RawTri {
    uint16_t a, b, c;
    float nx, ny, nz;
  };
  std::vector<RawTri> tris;
  for (const auto &s : brush.sides) {
    if (s.winding.size() < 3) continue;
    std::vector<uint16_t> poly;
    for (const auto &pt : s.winding.pts) {
      uint16_t idx = add_pt(pt);
      if (poly.empty() || poly.back() != idx) poly.push_back(idx);
    }
    if (poly.size() >= 2 && poly.front() == poly.back()) poly.pop_back();
    if (poly.size() < 3) continue;
    float sn[3];
    hu_to_ivp(s.plane.normal.x, s.plane.normal.y, s.plane.normal.z, sn);
    float sl = std::sqrt(sn[0] * sn[0] + sn[1] * sn[1] + sn[2] * sn[2]);
    if (sl > 1e-6f) { sn[0] /= sl; sn[1] /= sl; sn[2] /= sl; }
    for (size_t k = 1; k + 1 < poly.size(); ++k) {
      uint16_t a = poly[0], b = poly[k], c = poly[k + 1];
      if (a == b || b == c || c == a) continue;
      // Ensure outward CCW winding in IVP space
      const auto &pa = pts[a], &pb = pts[b], &pc = pts[c];
      float e1x = pb.x - pa.x, e1y = pb.y - pa.y, e1z = pb.z - pa.z;
      float e2x = pc.x - pa.x, e2y = pc.y - pa.y, e2z = pc.z - pa.z;
      float cx = e1y * e2z - e1z * e2y;
      float cy = e1z * e2x - e1x * e2z;
      float cz = e1x * e2y - e1y * e2x;
      if (cx * sn[0] + cy * sn[1] + cz * sn[2] < 0.0f) std::swap(b, c);
      tris.push_back({a, b, c, sn[0], sn[1], sn[2]});
    }
  }

  // Verify strict closed 2-manifold pairing (every directed edge has an exact reverse twin)
  bool manifold_ok = (pts.size() >= 4 && tris.size() >= 4 && tris.size() <= 512 && pts.size() <= 512);
  std::map<std::pair<uint16_t, uint16_t>, int> edge_word;
  if (manifold_ok) {
    for (size_t t = 0; t < tris.size(); ++t) {
      uint16_t v[3] = {tris[t].a, tris[t].b, tris[t].c};
      for (int e = 0; e < 3; ++e) {
        auto key = std::make_pair(v[e], v[(e + 1) % 3]);
        if (edge_word.count(key)) { manifold_ok = false; break; }
        edge_word[key] = static_cast<int>(t * 4 + 1 + e);
      }
      if (!manifold_ok) break;
    }
  }
  if (manifold_ok) {
    for (const auto &kv : edge_word) {
      if (!edge_word.count({kv.first.second, kv.first.first})) {
        manifold_ok = false;
        break;
      }
    }
  }

  if (!manifold_ok) {
    out = build_box_ledge_ivp(mn, mx);
    return true;
  }

  // Build exact convex polyhedron IVP_Compact_Ledge
  for (int a = 0; a < 3; ++a) {
    out.bmin[a] = mn[a];
    out.bmax[a] = mx[a];
    out.center[a] = 0.5f * (mn[a] + mx[a]);
  }
  float rad2 = 0.0f;
  for (const auto &p : pts) {
    float dx = p.x - out.center[0], dy = p.y - out.center[1], dz = p.z - out.center[2];
    rad2 = std::max(rad2, dx * dx + dy * dy + dz * dz);
  }
  out.radius = std::max(0.01f, std::sqrt(rad2));
  out.volume = std::max(1e-4f, (mx[0] - mn[0]) * (mx[1] - mn[1]) * (mx[2] - mn[2]));

  uint32_t ledge_size = static_cast<uint32_t>(
      sizeof(IvpCompactLedgeHeader) + tris.size() * sizeof(IvpCompactTriangle) +
      pts.size() * sizeof(IvpCompactPolyPoint));
  // All three structs are 16 bytes, so ledge_size is automatically a multiple of 16!
  out.bytes.assign(ledge_size, 0);

  IvpCompactLedgeHeader hdr{};
  hdr.c_point_offset = static_cast<int32_t>(
      sizeof(IvpCompactLedgeHeader) + tris.size() * sizeof(IvpCompactTriangle));
  hdr.client_data = 0;
  hdr.flags_and_size = ((ledge_size / 16u) << 8) | 0x04u;
  hdr.n_triangles = static_cast<int16_t>(tris.size());
  hdr.for_future_use = 0;
  std::memcpy(out.bytes.data(), &hdr, sizeof(hdr));

  for (size_t t = 0; t < tris.size(); ++t) {
    // Find opposite (pierce) triangle with most anti-parallel normal
    uint32_t pierce = static_cast<uint32_t>((t + 1) % tris.size());
    float best_dot = 2.0f;
    for (size_t j = 0; j < tris.size(); ++j) {
      if (j == t) continue;
      float d = tris[t].nx * tris[j].nx + tris[t].ny * tris[j].ny + tris[t].nz * tris[j].nz;
      if (d < best_dot) {
        best_dot = d;
        pierce = static_cast<uint32_t>(j);
      }
    }
    IvpCompactTriangle tri{};
    tri.tri_pierce_mat = (static_cast<uint32_t>(t) & 0xFFFu) | ((pierce & 0xFFFu) << 12);
    uint16_t v[3] = {tris[t].a, tris[t].b, tris[t].c};
    for (int e = 0; e < 3; ++e) {
      int my_word = static_cast<int>(t * 4 + 1 + e);
      int opp_word = edge_word[{v[(e + 1) % 3], v[e]}];
      int diff = opp_word - my_word;
      tri.edges[e] = static_cast<uint32_t>(v[e]) |
                     ((static_cast<uint32_t>(diff) & 0x7FFFu) << 16);
    }
    std::memcpy(out.bytes.data() + sizeof(hdr) + t * sizeof(tri), &tri, sizeof(tri));
  }
  std::memcpy(out.bytes.data() + hdr.c_point_offset, pts.data(), pts.size() * sizeof(IvpCompactPolyPoint));
  return true;
}

// Pack a group of BuiltLedges into one binary VPHY solid (excluding the leading 4-byte solidSize).
inline std::vector<uint8_t> build_vphy_solid(const std::vector<BuiltLedge> &ledges) {
  if (ledges.empty()) return {};

  // 1. Place all ledges sequentially starting at offset 48 (right after IvpCompactSurface)
  std::vector<int32_t> ledge_surf_ofs(ledges.size(), 0);
  int32_t cur_ofs = sizeof(IvpCompactSurface);  // 48
  float s_bmin[3] = {1e30f, 1e30f, 1e30f}, s_bmax[3] = {-1e30f, -1e30f, -1e30f};
  for (size_t i = 0; i < ledges.size(); ++i) {
    ledge_surf_ofs[i] = cur_ofs;
    cur_ofs += static_cast<int32_t>(ledges[i].bytes.size());
    for (int a = 0; a < 3; ++a) {
      s_bmin[a] = std::min(s_bmin[a], ledges[i].bmin[a]);
      s_bmax[a] = std::max(s_bmax[a], ledges[i].bmax[a]);
    }
  }
  int32_t lt_root_ofs = (cur_ofs + 15) & ~15;

  // 2. Build pre-order binary BVH of IvpCompactLedgetreeNode
  std::vector<int> indices(ledges.size());
  for (size_t i = 0; i < ledges.size(); ++i) indices[i] = static_cast<int>(i);
  std::vector<IvpCompactLedgetreeNode> nodes;
  nodes.reserve(ledges.size() * 2);

  auto build_bvh = [&](auto &&self, int start, int end) -> int {
    int ni = static_cast<int>(nodes.size());
    nodes.push_back(IvpCompactLedgetreeNode{});

    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    for (int i = start; i < end; ++i) {
      const auto &lg = ledges[static_cast<size_t>(indices[static_cast<size_t>(i)])];
      for (int a = 0; a < 3; ++a) {
        mn[a] = std::min(mn[a], lg.bmin[a]);
        mx[a] = std::max(mx[a], lg.bmax[a]);
      }
    }
    float c[3] = {0.5f * (mn[0] + mx[0]), 0.5f * (mn[1] + mx[1]), 0.5f * (mn[2] + mx[2])};
    float ex[3] = {0.5f * (mx[0] - mn[0]), 0.5f * (mx[1] - mn[1]), 0.5f * (mx[2] - mn[2])};
    float rad = std::max(0.01f, std::sqrt(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]));

    auto &nd = nodes[static_cast<size_t>(ni)];
    nd.center[0] = c[0];
    nd.center[1] = c[1];
    nd.center[2] = c[2];
    nd.radius = rad;
    for (int a = 0; a < 3; ++a) {
      int bs = static_cast<int>(std::ceil((ex[a] / rad) * 255.0f));
      nd.box_sizes[a] = static_cast<uint8_t>(std::clamp(bs, 1, 255));
    }

    if (end - start == 1) {
      int li = indices[static_cast<size_t>(start)];
      int32_t node_surf_ofs = lt_root_ofs + ni * static_cast<int32_t>(sizeof(IvpCompactLedgetreeNode));
      nd.offset_right_node = 0;
      nd.offset_compact_ledge = ledge_surf_ofs[static_cast<size_t>(li)] - node_surf_ofs;
      return ni;
    }

    // Split along longest axis
    int ax = (ex[0] >= ex[1] && ex[0] >= ex[2]) ? 0 : ((ex[1] >= ex[2]) ? 1 : 2);
    int mid = (start + end) / 2;
    std::nth_element(indices.begin() + start, indices.begin() + mid, indices.begin() + end,
                     [&](int a, int b) {
                       return ledges[static_cast<size_t>(a)].center[ax] <
                              ledges[static_cast<size_t>(b)].center[ax];
                     });
    // Left child is placed immediately after ni (at ni + 1)
    self(self, start, mid);
    int right_ni = self(self, mid, end);
    nodes[static_cast<size_t>(ni)].offset_right_node =
        (right_ni - ni) * static_cast<int32_t>(sizeof(IvpCompactLedgetreeNode));
    nodes[static_cast<size_t>(ni)].offset_compact_ledge = 0;
    return ni;
  };
  build_bvh(build_bvh, 0, static_cast<int>(indices.size()));

  int32_t surface_size =
      lt_root_ofs + static_cast<int32_t>(nodes.size() * sizeof(IvpCompactLedgetreeNode));
  int32_t total_size = static_cast<int32_t>(sizeof(VphyCollideHeader)) + surface_size;

  std::vector<uint8_t> solid(static_cast<size_t>(total_size), 0);

  VphyCollideHeader vhdr{};
  vhdr.surfaceSize = surface_size;
  std::memcpy(solid.data(), &vhdr, sizeof(vhdr));

  IvpCompactSurface surf{};
  for (int a = 0; a < 3; ++a) {
    surf.mass_center[a] = 0.5f * (s_bmin[a] + s_bmax[a]);
  }
  float sx = std::max(0.1f, s_bmax[0] - s_bmin[0]);
  float sy = std::max(0.1f, s_bmax[1] - s_bmin[1]);
  float sz = std::max(0.1f, s_bmax[2] - s_bmin[2]);
  surf.rotation_inertia[0] = (sy * sy + sz * sz) / 12.0f;
  surf.rotation_inertia[1] = (sx * sx + sz * sz) / 12.0f;
  surf.rotation_inertia[2] = (sx * sx + sy * sy) / 12.0f;
  surf.upper_limit_radius = std::max(0.05f, 0.5f * std::sqrt(sx * sx + sy * sy + sz * sz));
  surf.max_dev_and_byte_size = (static_cast<uint32_t>(surface_size) << 8) | 0x01u;
  surf.offset_ledgetree_root = lt_root_ofs;
  std::memcpy(solid.data() + sizeof(VphyCollideHeader), &surf, sizeof(surf));

  for (size_t i = 0; i < ledges.size(); ++i) {
    std::memcpy(solid.data() + sizeof(VphyCollideHeader) + ledge_surf_ofs[i],
                ledges[i].bytes.data(), ledges[i].bytes.size());
  }
  std::memcpy(solid.data() + sizeof(VphyCollideHeader) + lt_root_ofs,
              nodes.data(), nodes.size() * sizeof(IvpCompactLedgetreeNode));
  return solid;
}

// Append a complete model entry (model 0 = world, model 1..N = brush submodels) to LUMP_PHYSCOLLIDE.
inline void append_phys_model(std::vector<uint8_t> &lump, int32_t model_index,
                              const std::vector<BrushSolid> &brushes, bool is_world) {
  std::vector<BuiltLedge> all_ledges;
  all_ledges.reserve(brushes.size());
  double total_vol_hu3 = 0.0;
  for (const auto &b : brushes) {
    BuiltLedge lg;
    if (build_ledge_from_brush(b, lg)) {
      total_vol_hu3 += static_cast<double>(lg.volume) / (kHuToMeters * kHuToMeters * kHuToMeters);
      all_ledges.push_back(std::move(lg));
    }
  }
  if (all_ledges.empty()) return;

  // Split into chunks of up to 128 ledges per VPHY solid (matches Valve vbsp chunking)
  constexpr size_t kMaxLedgesPerSolid = 128;
  std::vector<std::vector<uint8_t>> solids;
  for (size_t i = 0; i < all_ledges.size(); i += kMaxLedgesPerSolid) {
    size_t end = std::min(all_ledges.size(), i + kMaxLedgesPerSolid);
    std::vector<BuiltLedge> chunk(all_ledges.begin() + static_cast<ptrdiff_t>(i),
                                  all_ledges.begin() + static_cast<ptrdiff_t>(end));
    auto s = build_vphy_solid(chunk);
    if (!s.empty()) solids.push_back(std::move(s));
  }
  if (solids.empty()) return;

  int32_t data_size = 0;
  for (const auto &s : solids) data_size += 4 + static_cast<int32_t>(s.size());

  std::ostringstream kd;
  for (size_t i = 0; i < solids.size(); ++i) {
    if (is_world) {
      kd << "staticsolid {\n\"index\" \"" << i << "\"\n";
      if (i == 0) kd << "\"contents\" \"33570827\"\n";
      kd << "}\n";
    } else {
      double vol = std::max(1.0, total_vol_hu3);
      kd << "solid {\n\"index\" \"" << i << "\"\n\"mass\" \"50000.000000\"\n"
         << "\"surfaceprop\" \"default\"\n\"volume\" \"" << vol << "\"\n}\n";
    }
  }
  std::string kd_str = kd.str();
  kd_str.push_back('\0');

  DPhysModel hdr{};
  hdr.modelIndex = model_index;
  hdr.dataSize = data_size;
  hdr.keydataSize = static_cast<int32_t>(kd_str.size());
  hdr.solidCount = static_cast<int32_t>(solids.size());

  auto append_raw = [&](const void *p, size_t n) {
    const auto *b = static_cast<const uint8_t *>(p);
    lump.insert(lump.end(), b, b + n);
  };
  append_raw(&hdr, sizeof(hdr));
  for (const auto &s : solids) {
    int32_t ssz = static_cast<int32_t>(s.size());
    append_raw(&ssz, sizeof(ssz));
    append_raw(s.data(), s.size());
  }
  append_raw(kd_str.data(), kd_str.size());
}

inline void finalize_phys_lump(std::vector<uint8_t> &lump) {
  if (lump.empty()) return;
  DPhysModel sentinel{};
  sentinel.modelIndex = -1;
  sentinel.dataSize = -1;
  sentinel.keydataSize = 0;
  sentinel.solidCount = 0;
  const auto *b = reinterpret_cast<const uint8_t *>(&sentinel);
  lump.insert(lump.end(), b, b + sizeof(sentinel));
}

}  // namespace vphysics
}  // namespace source_core
