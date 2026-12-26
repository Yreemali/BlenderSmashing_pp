#include "source_core/bsp.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>

using namespace source_core;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Vec3f {
  float x = 0, y = 0, z = 0;
  Vec3f operator+(const Vec3f &o) const { return {x + o.x, y + o.y, z + o.z}; }
  Vec3f operator-(const Vec3f &o) const { return {x - o.x, y - o.y, z - o.z}; }
  Vec3f operator*(float s) const { return {x * s, y * s, z * s}; }
  float dot(const Vec3f &o) const { return x * o.x + y * o.y + z * o.z; }
  Vec3f cross(const Vec3f &o) const {
    return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
  }
  float len() const { return std::sqrt(x * x + y * y + z * z); }
  Vec3f norm() const {
    float l = len();
    return l > 1e-6f ? Vec3f{x / l, y / l, z / l} : Vec3f{0, 0, 1};
  }
};

struct PointLight {
  Vec3f origin;
  float r = 1, g = 1, b = 1, intensity = 200;
  bool is_spot = false;
  Vec3f spot_dir{0, 0, -1};
  float cos_inner = 0.85f;
  float cos_outer = 0.65f;
};

struct EnvLight {
  bool valid = false;
  Vec3f to_sun{0.35f, 0.35f, 0.86f};
  float sun_r = 1.0f, sun_g = 0.96f, sun_b = 0.88f, sun_intensity = 350.0f;
  float amb_r = 0.55f, amb_g = 0.65f, amb_b = 0.80f, amb_intensity = 160.0f;
  float sun_spread_rad = 0.04f;
};

struct Tri {
  Vec3f v0, e1, e2;
  Vec3f bmin, bmax, cent;
  int face_idx = 0;
};

struct BvhNode {
  Vec3f bmin, bmax;
  int left = -1;
  int right = -1;
  int first = 0;
  int count = 0;
};

struct SceneBvh {
  std::vector<Tri> tris;
  std::vector<BvhNode> nodes;

  void build() {
    nodes.clear();
    if (tris.empty()) return;
    nodes.reserve(tris.size() * 2);
    build_rec(0, static_cast<int>(tris.size()));
  }

  int build_rec(int start, int end) {
    int idx = static_cast<int>(nodes.size());
    nodes.push_back(BvhNode{});
    Vec3f mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
    Vec3f cmn{1e30f, 1e30f, 1e30f}, cmx{-1e30f, -1e30f, -1e30f};
    for (int i = start; i < end; ++i) {
      const auto &t = tris[static_cast<size_t>(i)];
      mn = {std::min(mn.x, t.bmin.x), std::min(mn.y, t.bmin.y), std::min(mn.z, t.bmin.z)};
      mx = {std::max(mx.x, t.bmax.x), std::max(mx.y, t.bmax.y), std::max(mx.z, t.bmax.z)};
      cmn = {std::min(cmn.x, t.cent.x), std::min(cmn.y, t.cent.y), std::min(cmn.z, t.cent.z)};
      cmx = {std::max(cmx.x, t.cent.x), std::max(cmx.y, t.cent.y), std::max(cmx.z, t.cent.z)};
    }
    nodes[static_cast<size_t>(idx)].bmin = mn;
    nodes[static_cast<size_t>(idx)].bmax = mx;

    int count = end - start;
    if (count <= 4) {
      nodes[static_cast<size_t>(idx)].first = start;
      nodes[static_cast<size_t>(idx)].count = count;
      return idx;
    }

    float dx = cmx.x - cmn.x, dy = cmx.y - cmn.y, dz = cmx.z - cmn.z;
    int ax = (dx >= dy && dx >= dz) ? 0 : ((dy >= dz) ? 1 : 2);
    float mid = (ax == 0) ? 0.5f * (cmn.x + cmx.x) : ((ax == 1) ? 0.5f * (cmn.y + cmx.y) : 0.5f * (cmn.z + cmx.z));
    auto it = std::partition(tris.begin() + start, tris.begin() + end, [&](const Tri &t) {
      float c = (ax == 0) ? t.cent.x : ((ax == 1) ? t.cent.y : t.cent.z);
      return c < mid;
    });
    int split = static_cast<int>(it - tris.begin());
    if (split == start || split == end) split = (start + end) / 2;

    int l = build_rec(start, split);
    int r = build_rec(split, end);
    nodes[static_cast<size_t>(idx)].left = l;
    nodes[static_cast<size_t>(idx)].right = r;
    return idx;
  }

  static inline bool hit_aabb(const Vec3f &o, const Vec3f &inv_d, const Vec3f &mn, const Vec3f &mx,
                              float t_min, float t_max) {
    float tx0 = (mn.x - o.x) * inv_d.x, tx1 = (mx.x - o.x) * inv_d.x;
    if (tx0 > tx1) std::swap(tx0, tx1);
    t_min = std::max(t_min, tx0);
    t_max = std::min(t_max, tx1);
    if (t_max < t_min) return false;

    float ty0 = (mn.y - o.y) * inv_d.y, ty1 = (mx.y - o.y) * inv_d.y;
    if (ty0 > ty1) std::swap(ty0, ty1);
    t_min = std::max(t_min, ty0);
    t_max = std::min(t_max, ty1);
    if (t_max < t_min) return false;

    float tz0 = (mn.z - o.z) * inv_d.z, tz1 = (mx.z - o.z) * inv_d.z;
    if (tz0 > tz1) std::swap(tz0, tz1);
    t_min = std::max(t_min, tz0);
    t_max = std::min(t_max, tz1);
    return t_max >= t_min;
  }

  static inline bool hit_tri(const Vec3f &o, const Vec3f &d, const Tri &t, float t_min,
                             float t_max, float &out_t) {
    Vec3f pvec = d.cross(t.e2);
    float det = t.e1.dot(pvec);
    if (std::abs(det) < 1e-7f) return false;
    float inv_det = 1.0f / det;
    Vec3f tvec = o - t.v0;
    float u = tvec.dot(pvec) * inv_det;
    if (u < -1e-4f || u > 1.0001f) return false;
    Vec3f qvec = tvec.cross(t.e1);
    float v = d.dot(qvec) * inv_det;
    if (v < -1e-4f || u + v > 1.0001f) return false;
    float tt = t.e2.dot(qvec) * inv_det;
    if (tt >= t_min && tt <= t_max) {
      out_t = tt;
      return true;
    }
    return false;
  }

  bool occluded(const Vec3f &o, const Vec3f &d, float t_min, float t_max, int ignore_face = -1) const {
    if (nodes.empty()) return false;
    Vec3f inv_d{
        std::abs(d.x) > 1e-8f ? 1.0f / d.x : 1e8f,
        std::abs(d.y) > 1e-8f ? 1.0f / d.y : 1e8f,
        std::abs(d.z) > 1e-8f ? 1.0f / d.z : 1e8f,
    };
    int stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
      const auto &nd = nodes[static_cast<size_t>(stack[--sp])];
      if (!hit_aabb(o, inv_d, nd.bmin, nd.bmax, t_min, t_max)) continue;
      if (nd.count > 0) {
        for (int i = 0; i < nd.count; ++i) {
          const auto &tr = tris[static_cast<size_t>(nd.first + i)];
          if (tr.face_idx == ignore_face) continue;
          float ht = 0;
          if (hit_tri(o, d, tr, t_min, t_max, ht)) return true;
        }
      } else {
        if (nd.left >= 0 && sp < 63) stack[sp++] = nd.left;
        if (nd.right >= 0 && sp < 63) stack[sp++] = nd.right;
      }
    }
    return false;
  }

  bool intersect(const Vec3f &o, const Vec3f &d, float t_min, float t_max,
                 int &out_face, float &out_t, int ignore_face = -1) const {
    if (nodes.empty()) return false;
    Vec3f inv_d{
        std::abs(d.x) > 1e-8f ? 1.0f / d.x : 1e8f,
        std::abs(d.y) > 1e-8f ? 1.0f / d.y : 1e8f,
        std::abs(d.z) > 1e-8f ? 1.0f / d.z : 1e8f,
    };
    float best_t = t_max;
    int best_f = -1;
    int stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
      const auto &nd = nodes[static_cast<size_t>(stack[--sp])];
      if (!hit_aabb(o, inv_d, nd.bmin, nd.bmax, t_min, best_t)) continue;
      if (nd.count > 0) {
        for (int i = 0; i < nd.count; ++i) {
          const auto &tr = tris[static_cast<size_t>(nd.first + i)];
          if (tr.face_idx == ignore_face) continue;
          float ht = 0;
          if (hit_tri(o, d, tr, t_min, best_t, ht)) {
            best_t = ht;
            best_f = tr.face_idx;
          }
        }
      } else {
        if (nd.left >= 0 && sp < 63) stack[sp++] = nd.left;
        if (nd.right >= 0 && sp < 63) stack[sp++] = nd.right;
      }
    }
    if (best_f >= 0) {
      out_face = best_f;
      out_t = best_t;
      return true;
    }
    return false;
  }
};

ColorRGBExp32 encode_rgb_exp32(double r, double g, double b) {
  double maxc = std::max({r, g, b, 1e-6});
  int exp_val = 0;
  double mant = std::frexp(maxc, &exp_val);
  double scale = mant * 255.0 / maxc;
  ColorRGBExp32 out{};
  out.r = static_cast<uint8_t>(std::clamp(r * scale, 0.0, 255.0));
  out.g = static_cast<uint8_t>(std::clamp(g * scale, 0.0, 255.0));
  out.b = static_cast<uint8_t>(std::clamp(b * scale, 0.0, 255.0));
  out.exponent = static_cast<int8_t>(std::clamp(exp_val, -128, 127));
  return out;
}

void parse_lights_from_entities(const std::string &ent_text, std::vector<PointLight> &lights,
                                EnvLight &env_light) {
  std::istringstream iss(ent_text);
  std::string line;
  bool in_ent = false;
  std::string cls;
  Vec3f orig{};
  float r = 255, g = 255, b = 255, intensity = 200;
  float ar = 140, ag = 165, ab = 200, aintensity = 150;
  double pitch = -50.0, yaw = 225.0, spread = 2.5;
  double inner_c = 30.0, outer_c = 45.0;
  bool has_pitch = false;

  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line == "{") {
      in_ent = true;
      cls.clear();
      orig = {};
      r = g = b = 255;
      intensity = 200;
      ar = 140; ag = 165; ab = 200; aintensity = 150;
      pitch = -50.0; yaw = 225.0; spread = 2.5;
      inner_c = 30.0; outer_c = 45.0;
      has_pitch = false;
    } else if (line == "}") {
      if (in_ent) {
        if (cls == "light_environment") {
          env_light.valid = true;
          env_light.sun_r = r / 255.0f;
          env_light.sun_g = g / 255.0f;
          env_light.sun_b = b / 255.0f;
          env_light.sun_intensity = intensity;
          env_light.amb_r = ar / 255.0f;
          env_light.amb_g = ag / 255.0f;
          env_light.amb_b = ab / 255.0f;
          env_light.amb_intensity = aintensity;
          env_light.sun_spread_rad = static_cast<float>(std::clamp(spread, 0.5, 15.0) * kPi / 180.0);
          double pr = pitch * kPi / 180.0;
          double yr = yaw * kPi / 180.0;
          Vec3f dir{static_cast<float>(-std::cos(pr) * std::cos(yr)),
                    static_cast<float>(-std::cos(pr) * std::sin(yr)),
                    static_cast<float>(-std::sin(pr))};
          if (dir.z < 0.08f) dir.z = std::abs(dir.z) + 0.25f;
          env_light.to_sun = dir.norm();
        } else if (cls == "light" || cls == "light_spot") {
          PointLight pl{};
          pl.origin = orig;
          pl.r = r / 255.0f;
          pl.g = g / 255.0f;
          pl.b = b / 255.0f;
          pl.intensity = intensity;
          pl.is_spot = (cls == "light_spot");
          double pr = pitch * kPi / 180.0;
          double yr = yaw * kPi / 180.0;
          pl.spot_dir = Vec3f{static_cast<float>(std::cos(pr) * std::cos(yr)),
                              static_cast<float>(std::cos(pr) * std::sin(yr)),
                              static_cast<float>(std::sin(pr))}.norm();
          pl.cos_inner = static_cast<float>(std::cos(inner_c * kPi / 180.0));
          pl.cos_outer = static_cast<float>(std::cos(outer_c * kPi / 180.0));
          lights.push_back(pl);
        }
      }
      in_ent = false;
    } else if (in_ent) {
      auto q1 = line.find('"');
      if (q1 == std::string::npos) continue;
      auto q2 = line.find('"', q1 + 1);
      auto q3 = line.find('"', q2 + 1);
      auto q4 = line.find('"', q3 + 1);
      if (q4 == std::string::npos) continue;
      std::string k = line.substr(q1 + 1, q2 - q1 - 1);
      std::string v = line.substr(q3 + 1, q4 - q3 - 1);
      if (k == "classname") cls = v;
      else if (k == "origin") { std::istringstream vs(v); vs >> orig.x >> orig.y >> orig.z; }
      else if (k == "_light") { std::istringstream vs(v); vs >> r >> g >> b >> intensity; }
      else if (k == "_ambient") { std::istringstream vs(v); vs >> ar >> ag >> ab >> aintensity; }
      else if (k == "SunSpreadAngle") { std::istringstream vs(v); vs >> spread; }
      else if (k == "_inner_cone") { std::istringstream vs(v); vs >> inner_c; }
      else if (k == "_cone") { std::istringstream vs(v); vs >> outer_c; }
      else if (k == "pitch") { std::istringstream vs(v); if (vs >> pitch) has_pitch = true; }
      else if (k == "angles") {
        double ap = 0, ay = 0, aroll = 0;
        std::istringstream vs(v);
        if (vs >> ap >> ay >> aroll) { yaw = ay; if (!has_pitch) pitch = ap; }
      }
    }
  }
}

void make_basis(const Vec3f &n, Vec3f &t, Vec3f &b) {
  Vec3f up = (std::abs(n.z) < 0.9f) ? Vec3f{0, 0, 1} : Vec3f{1, 0, 0};
  t = up.cross(n).norm();
  b = n.cross(t).norm();
}

// Invert 3x3 matrix for exact (u, v, plane_d) -> world XYZ mapping
bool invert_3x3(const double m[3][3], double inv[3][3]) {
  double det =
      m[0][0] * (m[1][1] * m[2][2] - m[2][1] * m[1][2]) -
      m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
      m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  if (std::abs(det) < 1e-12) return false;
  double id = 1.0 / det;
  inv[0][0] = (m[1][1] * m[2][2] - m[2][1] * m[1][2]) * id;
  inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
  inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
  inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * id;
  inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
  inv[1][2] = (m[1][0] * m[0][2] - m[0][0] * m[1][2]) * id;
  inv[2][0] = (m[1][0] * m[2][1] - m[2][0] * m[1][1]) * id;
  inv[2][1] = (m[2][0] * m[0][1] - m[0][0] * m[2][1]) * id;
  inv[2][2] = (m[0][0] * m[1][1] - m[1][0] * m[0][1]) * id;
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  auto t0 = std::chrono::steady_clock::now();
  std::string bsp_path;
  bool fast_rad = false;
  bool final_rad = false;
  bool write_ldr = true;
  bool write_hdr = false;
  int bounce_count = -1;  // -1 = auto (0 for -fast, 2 for normal, 4 for -final)
  int num_threads = std::max(1u, std::thread::hardware_concurrency());

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-fast") {
      fast_rad = true;
    } else if (arg == "-final") {
      final_rad = true;
    } else if (arg == "-ldr") {
      write_ldr = true;
      write_hdr = false;
    } else if (arg == "-hdr") {
      write_ldr = false;
      write_hdr = true;
    } else if (arg == "-both") {
      write_ldr = true;
      write_hdr = true;
    } else if (arg == "-bounce" && i + 1 < argc) {
      bounce_count = std::clamp(std::atoi(argv[++i]), 0, 16);
    } else if (arg == "-threads" && i + 1 < argc) {
      num_threads = std::max(1, std::atoi(argv[++i]));
    } else if (!arg.empty() && arg[0] != '-') {
      bsp_path = arg;
    }
  }
  if (bounce_count < 0) {
    bounce_count = fast_rad ? 0 : (final_rad ? 4 : 2);
  }
  if (bsp_path.empty()) {
    std::cerr << "Usage: vrad [-ldr|-hdr|-both] [-fast|-final] [-threads N] <map.bsp>\n";
    return 1;
  }

  std::filesystem::path p(bsp_path);
  if (p.extension() != ".bsp") p.replace_extension(".bsp");

  std::cout << "Valve Software - vrad (BlenderSmashing++ Native C++20 BVH Raytracer)\n";
  std::cout << num_threads << " threads"
            << (fast_rad ? " (-fast)" : (final_rad ? " (-final)" : " (normal)")) << "\n";
  std::cout << "Reading " << p.string() << "...\n";

  std::string err;
  BspFile bsp;
  if (!bsp.load(p.string(), &err)) {
    std::cerr << "Error loading BSP: " << err << "\n";
    return 1;
  }

  std::string ent_str(bsp.lumps[LUMP_ENTITIES].begin(), bsp.lumps[LUMP_ENTITIES].end());
  std::vector<PointLight> lights;
  EnvLight env_light;
  parse_lights_from_entities(ent_str, lights, env_light);

  auto faces = bsp.get_lump_vec<BspFace>(LUMP_FACES);
  auto texinfos = bsp.get_lump_vec<BspTexInfo>(LUMP_TEXINFO);
  auto planes = bsp.get_lump_vec<BspPlane>(LUMP_PLANES);
  auto verts = bsp.get_lump_vec<BspVertex>(LUMP_VERTEXES);
  auto edges = bsp.get_lump_vec<BspEdge>(LUMP_EDGES);
  auto surfedges = bsp.get_lump_vec<int32_t>(LUMP_SURFEDGES);
  auto leafs = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);

  // Build opaque triangle BVH (skip SKY, WARP/water, TRANS/glass so sun shines through windows & sky!)
  SceneBvh bvh;
  std::vector<Vec3f> face_centers(faces.size());
  std::vector<Vec3f> face_normals(faces.size(), {0, 0, 1});
  std::vector<Vec3f> face_bmin(faces.size(), {1e30f, 1e30f, 1e30f});
  std::vector<Vec3f> face_bmax(faces.size(), {-1e30f, -1e30f, -1e30f});

  for (size_t fi = 0; fi < faces.size(); ++fi) {
    const auto &f = faces[fi];
    if (f.planenum < planes.size()) {
      face_normals[fi] = Vec3f{planes[f.planenum].normal[0], planes[f.planenum].normal[1],
                               planes[f.planenum].normal[2]}.norm();
    }
    int32_t tflags = (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size())
                         ? texinfos[static_cast<size_t>(f.texinfo)].flags
                         : 0;
    bool opaque_caster = ((tflags & (0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0400)) == 0);

    std::vector<Vec3f> poly;
    poly.reserve(static_cast<size_t>(std::max<int16_t>(0, f.numedges)));
    Vec3f cen{};
    for (int k = 0; k < f.numedges; ++k) {
      int32_t se = surfedges[static_cast<size_t>(f.firstedge + k)];
      uint16_t vi = (se >= 0) ? edges[static_cast<size_t>(se)].v[0] : edges[static_cast<size_t>(-se)].v[1];
      if (vi < verts.size()) {
        Vec3f vp{verts[vi].point[0], verts[vi].point[1], verts[vi].point[2]};
        poly.push_back(vp);
        cen = cen + vp;
        face_bmin[fi] = {std::min(face_bmin[fi].x, vp.x), std::min(face_bmin[fi].y, vp.y), std::min(face_bmin[fi].z, vp.z)};
        face_bmax[fi] = {std::max(face_bmax[fi].x, vp.x), std::max(face_bmax[fi].y, vp.y), std::max(face_bmax[fi].z, vp.z)};
      }
    }
    if (!poly.empty()) face_centers[fi] = cen * (1.0f / static_cast<float>(poly.size()));
    if (opaque_caster && poly.size() >= 3) {
      for (size_t k = 1; k + 1 < poly.size(); ++k) {
        Tri tr{};
        tr.v0 = poly[0];
        tr.e1 = poly[k] - poly[0];
        tr.e2 = poly[k + 1] - poly[0];
        tr.bmin = {std::min({poly[0].x, poly[k].x, poly[k + 1].x}),
                   std::min({poly[0].y, poly[k].y, poly[k + 1].y}),
                   std::min({poly[0].z, poly[k].z, poly[k + 1].z})};
        tr.bmax = {std::max({poly[0].x, poly[k].x, poly[k + 1].x}),
                   std::max({poly[0].y, poly[k].y, poly[k + 1].y}),
                   std::max({poly[0].z, poly[k].z, poly[k + 1].z})};
        tr.cent = (poly[0] + poly[k] + poly[k + 1]) * (1.0f / 3.0f);
        tr.face_idx = static_cast<int>(fi);
        bvh.tris.push_back(tr);
      }
    }
  }
  bvh.build();
  std::cout << "Built BVH over " << bvh.tris.size() << " opaque triangles (" << bvh.nodes.size() << " nodes)\n";

  // Precompute Fibonacci hemisphere directions in tangent space for smooth noise-free AO & GI!
  const int n_hemi = fast_rad ? 6 : (final_rad ? 20 : 12);
  std::vector<Vec3f> hemi_dirs;
  hemi_dirs.reserve(static_cast<size_t>(n_hemi));
  constexpr double kGolden = 2.399963229728653;
  for (int i = 0; i < n_hemi; ++i) {
    double z = (i + 0.5) / static_cast<double>(n_hemi);
    double r = std::sqrt(std::max(0.0, 1.0 - z * z));
    double phi = i * kGolden;
    hemi_dirs.push_back({static_cast<float>(r * std::cos(phi)),
                         static_cast<float>(r * std::sin(phi)),
                         static_cast<float>(z)});
  }

  // Sun disk offsets for soft penumbra shadows
  const int n_sun = fast_rad ? 1 : (final_rad ? 9 : 4);
  Vec3f sun_t{}, sun_b{};
  make_basis(env_light.to_sun, sun_t, sun_b);
  std::vector<Vec3f> sun_dirs;
  sun_dirs.push_back(env_light.to_sun);
  for (int i = 1; i < n_sun; ++i) {
    double ang = 2.0 * kPi * (i - 1) / static_cast<double>(std::max(1, n_sun - 1));
    float rad = env_light.sun_spread_rad * (0.65f + 0.35f * ((i & 1) ? 1.0f : 0.5f));
    Vec3f d = (env_light.to_sun + sun_t * static_cast<float>(rad * std::cos(ang)) +
               sun_b * static_cast<float>(rad * std::sin(ang))).norm();
    sun_dirs.push_back(d);
  }

  // Per-face output storage (parallel-safe, assembled linearly after threads join)
  struct FaceLuxels {
    bool skip = false;
    int w = 0, h = 0;
    std::vector<Vec3f> rgb;
    Vec3f avg{0, 0, 0};
  };
  std::vector<FaceLuxels> face_luxels(faces.size());

  // Pass 1: Direct Sunlight (shadowed) + Sky Hemisphere AO + Point/Spot Lights (shadowed)
  auto eval_direct_point = [&](const Vec3f &pos, const Vec3f &n, int fi, float &out_ao) -> Vec3f {
    Vec3f origin = pos + n * 2.5f;
    Vec3f col{0.04f, 0.04f, 0.05f};

    // 1. Directional sunlight with BVH soft shadows
    if (env_light.valid) {
      float ndotsun = std::max(0.0f, n.dot(env_light.to_sun));
      if (ndotsun > 0.01f) {
        int lit_rays = 0;
        for (const auto &sd : sun_dirs) {
          if (!bvh.occluded(origin, sd, 1.0f, 32768.0f, fi)) {
            ++lit_rays;
          }
        }
        float sun_vis = static_cast<float>(lit_rays) / static_cast<float>(sun_dirs.size());
        float sun_s = std::clamp(env_light.sun_intensity / 255.0f, 0.2f, 2.2f) * 0.90f * ndotsun * sun_vis;
        col.x += env_light.sun_r * sun_s;
        col.y += env_light.sun_g * sun_s;
        col.z += env_light.sun_b * sun_s;
      }

      // 2. Hemisphere Sky Ambient Occlusion
      Vec3f t{}, b{};
      make_basis(n, t, b);
      int sky_hits = 0;
      for (const auto &hd : hemi_dirs) {
        Vec3f wd = (t * hd.x + b * hd.y + n * hd.z).norm();
        if (!bvh.occluded(origin, wd, 1.0f, 1024.0f, fi)) {
          ++sky_hits;
        }
      }
      out_ao = static_cast<float>(sky_hits) / static_cast<float>(hemi_dirs.size());
      float amb_s = std::clamp(env_light.amb_intensity / 255.0f, 0.15f, 1.5f) * (0.18f + 0.55f * out_ao);
      col.x += env_light.amb_r * amb_s;
      col.y += env_light.amb_g * amb_s;
      col.z += env_light.amb_b * amb_s;
    } else {
      out_ao = 0.7f;
      col = {0.16f, 0.16f, 0.18f};
    }

    // 3. Local point & spot lights with BVH shadow rays
    for (const auto &l : lights) {
      Vec3f d = l.origin - origin;
      float dist2 = d.dot(d);
      if (dist2 > 850.0f * 850.0f) continue;
      float dist = std::max(2.0f, std::sqrt(dist2));
      Vec3f ldir = d * (1.0f / dist);
      float ndotl = n.dot(ldir);
      if (ndotl <= 0.01f) continue;
      float spot_f = 1.0f;
      if (l.is_spot) {
        float cos_a = (-ldir.x * l.spot_dir.x - ldir.y * l.spot_dir.y - ldir.z * l.spot_dir.z);
        if (cos_a < l.cos_outer) continue;
        if (cos_a < l.cos_inner) {
          spot_f = (cos_a - l.cos_outer) / std::max(1e-4f, l.cos_inner - l.cos_outer);
        }
      }
      if (bvh.occluded(origin, ldir, 1.0f, dist - 4.0f, fi)) continue;
      float atten = (l.intensity / 255.0f) * (14000.0f / (dist2 + 1200.0f)) * ndotl * spot_f;
      col.x += l.r * atten;
      col.y += l.g * atten;
      col.z += l.b * atten;
    }
    return col;
  };

  std::atomic<size_t> next_face{0};
  auto pass1_worker = [&]() {
    while (true) {
      size_t fi = next_face.fetch_add(1);
      if (fi >= faces.size()) break;
      const auto &f = faces[fi];
      auto &fl = face_luxels[fi];
      if (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size() &&
          (texinfos[static_cast<size_t>(f.texinfo)].flags & 0x0406) != 0) {
        fl.skip = true;
        continue;
      }
      fl.w = std::clamp(f.lightmapTextureSizeInLuxels[0] + 1, 1, 33);
      fl.h = std::clamp(f.lightmapTextureSizeInLuxels[1] + 1, 1, 33);
      fl.rgb.resize(static_cast<size_t>(fl.w * fl.h));

      const Vec3f n = face_normals[fi];
      const auto &ti = texinfos[static_cast<size_t>(f.texinfo)];
      double plane_d = (f.planenum < planes.size()) ? static_cast<double>(planes[f.planenum].dist)
                                                    : static_cast<double>(n.dot(face_centers[fi]));

      double M[3][3] = {
          {ti.lightmapVecs[0][0], ti.lightmapVecs[0][1], ti.lightmapVecs[0][2]},
          {ti.lightmapVecs[1][0], ti.lightmapVecs[1][1], ti.lightmapVecs[1][2]},
          {n.x, n.y, n.z},
      };
      double invM[3][3];
      bool has_inv = invert_3x3(M, invM);
      Vec3f bmn = face_bmin[fi], bmx = face_bmax[fi];
      Vec3f fcen = face_centers[fi];

      Vec3f sum_rgb{0, 0, 0};
      for (int lv = 0; lv < fl.h; ++lv) {
        for (int lu = 0; lu < fl.w; ++lu) {
          Vec3f pos = fcen;
          if (has_inv) {
            double rhs0 = static_cast<double>(f.lightmapTextureMinsInLuxels[0] + lu) + 0.5 - ti.lightmapVecs[0][3];
            double rhs1 = static_cast<double>(f.lightmapTextureMinsInLuxels[1] + lv) + 0.5 - ti.lightmapVecs[1][3];
            double rhs2 = plane_d;
            pos.x = static_cast<float>(invM[0][0] * rhs0 + invM[0][1] * rhs1 + invM[0][2] * rhs2);
            pos.y = static_cast<float>(invM[1][0] * rhs0 + invM[1][1] * rhs1 + invM[1][2] * rhs2);
            pos.z = static_cast<float>(invM[2][0] * rhs0 + invM[2][1] * rhs1 + invM[2][2] * rhs2);
            // Clamp luxel sample position to face AABB so non-rectangular faces never sample inside walls
            pos.x = std::clamp(pos.x, bmn.x, bmx.x);
            pos.y = std::clamp(pos.y, bmn.y, bmx.y);
            pos.z = std::clamp(pos.z, bmn.z, bmx.z);
          }
          float ao = 1.0f;
          Vec3f c = eval_direct_point(pos, n, static_cast<int>(fi), ao);
          fl.rgb[static_cast<size_t>(lv * fl.w + lu)] = c;
          sum_rgb = sum_rgb + c;
        }
      }
      fl.avg = sum_rgb * (1.0f / static_cast<float>(fl.w * fl.h));
    }
  };

  {
    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) threads.emplace_back(pass1_worker);
    for (auto &th : threads) th.join();
  }

  // Multi-Bounce Radiosity Global Illumination (default: 2 bounces normal, 4 bounces -final)
  for (int b_iter = 0; b_iter < bounce_count; ++b_iter) {
    std::vector<Vec3f> prev_avg(faces.size());
    for (size_t fi = 0; fi < faces.size(); ++fi) prev_avg[fi] = face_luxels[fi].avg;
    const float bounce_gain = (b_iter == 0) ? 0.30f : 0.16f;
    next_face.store(0);
    auto bounce_worker = [&]() {
      while (true) {
        size_t fi = next_face.fetch_add(1);
        if (fi >= faces.size()) break;
        auto &fl = face_luxels[fi];
        if (fl.skip) continue;
        Vec3f n = face_normals[fi];
        Vec3f origin = face_centers[fi] + n * 3.0f;
        Vec3f t{}, b{};
        make_basis(n, t, b);
        Vec3f bounce{0, 0, 0};
        for (const auto &hd : hemi_dirs) {
          Vec3f wd = (t * hd.x + b * hd.y + n * hd.z).norm();
          int hf = -1;
          float ht = 0;
          if (bvh.intersect(origin, wd, 2.0f, 768.0f, hf, ht, static_cast<int>(fi)) && hf >= 0) {
            if (!face_luxels[static_cast<size_t>(hf)].skip) {
              float w = 1.0f - (ht / 768.0f) * 0.5f;
              bounce = bounce + prev_avg[static_cast<size_t>(hf)] * (bounce_gain * w);
            }
          }
        }
        bounce = bounce * (1.0f / static_cast<float>(hemi_dirs.size()));
        Vec3f sum{0, 0, 0};
        for (auto &c : fl.rgb) {
          c = c + bounce;
          sum = sum + c;
        }
        fl.avg = sum * (1.0f / static_cast<float>(fl.w * fl.h));
      }
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) threads.emplace_back(bounce_worker);
    for (auto &th : threads) th.join();
  }

  // Pack LUMP_LIGHTING (with Source's mandatory 1-sample average ColorRGBExp32 before lightofs!)
  std::vector<ColorRGBExp32> lightmap_data;
  for (size_t fi = 0; fi < faces.size(); ++fi) {
    auto &face = faces[fi];
    const auto &fl = face_luxels[fi];
    if (fl.skip) {
      face.lightofs = -1;
      continue;
    }
    ColorRGBExp32 avg_enc = encode_rgb_exp32(
        std::clamp<double>(fl.avg.x, 0.02, 2.5),
        std::clamp<double>(fl.avg.y, 0.02, 2.5),
        std::clamp<double>(fl.avg.z, 0.02, 2.5));
    lightmap_data.push_back(avg_enc);
    face.lightofs = static_cast<int32_t>(lightmap_data.size() * sizeof(ColorRGBExp32));
    for (const auto &c : fl.rgb) {
      lightmap_data.push_back(encode_rgb_exp32(
          std::clamp<double>(c.x, 0.02, 2.5),
          std::clamp<double>(c.y, 0.02, 2.5),
          std::clamp<double>(c.z, 0.02, 2.5)));
    }
  }

  // Compute real 6-directional Leaf Ambient Cubes for dynamic props, players & weapons!
  const Vec3f cube_dirs[6] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
  };
  std::vector<BspLeafAmbientIndex> amb_idx(leafs.size());
  std::vector<BspLeafAmbientLighting> amb_lit;
  for (size_t i = 0; i < leafs.size(); ++i) {
    if (i == 0 || leafs[i].cluster < 0) {
      amb_idx[i] = {0, 0};
      continue;
    }
    amb_idx[i].ambientSampleCount = 1;
    amb_idx[i].firstAmbientSample = static_cast<uint16_t>(amb_lit.size());
    Vec3f lcen{0.5f * (leafs[i].mins[0] + leafs[i].maxs[0]),
               0.5f * (leafs[i].mins[1] + leafs[i].maxs[1]),
               std::min<float>(leafs[i].mins[2] + 64.0f, 0.5f * (leafs[i].mins[2] + leafs[i].maxs[2]))};
    BspLeafAmbientLighting sample{};
    for (int d = 0; d < 6; ++d) {
      float ao = 0.7f;
      Vec3f c = eval_direct_point(lcen, cube_dirs[d], -1, ao);
      sample.cube[d] = encode_rgb_exp32(
          std::clamp<double>(c.x, 0.05, 1.8),
          std::clamp<double>(c.y, 0.05, 1.8),
          std::clamp<double>(c.z, 0.05, 1.8));
    }
    amb_lit.push_back(sample);
  }

  if (write_ldr) {
    bsp.set_lump_vec(LUMP_FACES, faces);
    bsp.set_lump_vec(LUMP_LIGHTING, lightmap_data);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX, amb_idx);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING, amb_lit);
  }
  if (write_hdr) {
    bsp.set_lump_vec(LUMP_FACES_HDR, faces);
    bsp.set_lump_vec(LUMP_LIGHTING_HDR, lightmap_data);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX_HDR, amb_idx);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING_HDR, amb_lit);
  } else {
    bsp.lumps[LUMP_FACES_HDR].clear();
    bsp.lumps[LUMP_LIGHTING_HDR].clear();
    bsp.lumps[LUMP_LEAF_AMBIENT_INDEX_HDR].clear();
    bsp.lumps[LUMP_LEAF_AMBIENT_LIGHTING_HDR].clear();
  }

  if (!bsp.save(p.string(), &err)) {
    std::cerr << "Error writing BSP: " << err << "\n";
    return 1;
  }

  auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "Lit " << faces.size() << " face(s) using " << lights.size() << " local light(s)"
            << (env_light.valid ? " + light_environment" : "")
            << " (" << lightmap_data.size() << " luxels, " << amb_lit.size() << " leaf ambient cubes)\n";
  std::cout << "Writing " << p.string() << "\n";
  std::cout << elapsed << " seconds elapsed\n";
  return 0;
}
