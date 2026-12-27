#include "source_core/assets.hpp"
#include "source_core/bsp.hpp"
#include "source_core/math.hpp"
#include "source_core/pakzip.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace source_core;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Vec3f {
  float x = 0, y = 0, z = 0;
  Vec3f operator+(const Vec3f &o) const { return {x + o.x, y + o.y, z + o.z}; }
  Vec3f operator-(const Vec3f &o) const { return {x - o.x, y - o.y, z - o.z}; }
  Vec3f operator*(float s) const { return {x * s, y * s, z * s}; }
  Vec3f mul(const Vec3f &o) const { return {x * o.x, y * o.y, z * o.z}; }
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

// Exact Source Engine AngleMatrix (QAngle pitch, yaw, roll in degrees -> 3x3 rotation)
struct Mat3f {
  float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  static Mat3f from_angles(float pitch_deg, float yaw_deg, float roll_deg) {
    float sp = std::sin(pitch_deg * static_cast<float>(kPi / 180.0));
    float cp = std::cos(pitch_deg * static_cast<float>(kPi / 180.0));
    float sy = std::sin(yaw_deg * static_cast<float>(kPi / 180.0));
    float cy = std::cos(yaw_deg * static_cast<float>(kPi / 180.0));
    float sr = std::sin(roll_deg * static_cast<float>(kPi / 180.0));
    float cr = std::cos(roll_deg * static_cast<float>(kPi / 180.0));
    Mat3f r;
    r.m[0][0] = cp * cy;
    r.m[0][1] = sr * sp * cy - cr * sy;
    r.m[0][2] = cr * sp * cy + sr * sy;
    r.m[1][0] = cp * sy;
    r.m[1][1] = sr * sp * sy + cr * cy;
    r.m[1][2] = cr * sp * sy - sr * cy;
    r.m[2][0] = -sp;
    r.m[2][1] = sr * cp;
    r.m[2][2] = cr * cp;
    return r;
  }
  Vec3f mul_vec(const Vec3f &v) const {
    return {
        m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
        m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
        m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z,
    };
  }
};

struct PointLight {
  Vec3f origin;
  float r = 1, g = 1, b = 1, intensity = 200;
  float hdr_r = 1, hdr_g = 1, hdr_b = 1, hdr_intensity = 200;
  bool is_spot = false;
  bool is_surface = false;
  Vec3f spot_dir{0, 0, -1};
  float cos_inner = 0.85f;
  float cos_outer = 0.65f;
  float exponent = 1.0f;
  // Exact Source Engine attenuation parameters
  float const_attn = 0.0f;
  float linear_attn = 0.0f;
  float quad_attn = 1.0f;
  float fifty_dist = 0.0f;
  float zero_dist = 0.0f;
  float max_radius = 1200.0f;
  uint8_t style = 0;  // 0 = static, 1..12 = animated presets, 32..63 = switchable
  int32_t texinfo = 0;
};

struct EnvLight {
  bool valid = false;
  Vec3f to_sun{0.35f, 0.35f, 0.86f};
  float sun_r = 1.0f, sun_g = 0.96f, sun_b = 0.88f, sun_intensity = 350.0f;
  float amb_r = 0.55f, amb_g = 0.65f, amb_b = 0.80f, amb_intensity = 160.0f;
  float hdr_sun_r = 1.0f, hdr_sun_g = 0.96f, hdr_sun_b = 0.88f, hdr_sun_intensity = 350.0f;
  float hdr_amb_r = 0.55f, hdr_amb_g = 0.65f, hdr_amb_b = 0.80f, hdr_amb_intensity = 160.0f;
  float sun_spread_rad = 0.04f;
};

struct RadEntry {
  float r = 1, g = 1, b = 1, intensity = 200;
};

void load_lights_rad(const std::string &path, std::unordered_map<std::string, RadEntry> &rad_map) {
  std::ifstream ifs(path);
  if (!ifs) return;
  std::string line;
  while (std::getline(ifs, line)) {
    auto cpos = line.find("//");
    if (cpos != std::string::npos) line.resize(cpos);
    std::istringstream iss(line);
    std::string mat;
    float r = 0, g = 0, b = 0, inten = 0;
    if (iss >> mat >> r >> g >> b >> inten) {
      std::transform(mat.begin(), mat.end(), mat.begin(), ::tolower);
      std::replace(mat.begin(), mat.end(), '\\', '/');
      rad_map[mat] = {r / 255.0f, g / 255.0f, b / 255.0f, inten};
    }
  }
}

struct AlphaTex {
  uint32_t width = 0;
  uint32_t height = 0;
  bool alphatest = false;
  std::vector<uint8_t> alpha;

  float sample_opacity(float u, float v) const {
    if (width == 0 || height == 0 || alpha.empty()) return 1.0f;
    u -= std::floor(u);
    v -= std::floor(v);
    uint32_t x = std::min(width - 1, static_cast<uint32_t>(u * static_cast<float>(width)));
    uint32_t y = std::min(height - 1, static_cast<uint32_t>(v * static_cast<float>(height)));
    uint8_t a = alpha[static_cast<size_t>(y) * width + x];
    if (alphatest) return (a >= 128) ? 1.0f : 0.0f;
    return static_cast<float>(a) / 255.0f;
  }
};

struct Tri {
  Vec3f v0, e1, e2;
  Vec3f bmin, bmax, cent;
  float u0 = 0, v0_uv = 0, du1 = 0, dv1 = 0, du2 = 0, dv2 = 0;
  int face_idx = 0;        // >= 0 for world face; < -1 for static prop (-2 - prop_idx)
  int alpha_tex_idx = -1;  // index into SceneBvh::alpha_texes for pixel-accurate -textureshadows
  float opacity = 1.0f;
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
  std::vector<AlphaTex> alpha_texes;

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
                             float t_max, float &out_t, float &out_u, float &out_v) {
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
      out_u = u;
      out_v = v;
      return true;
    }
    return false;
  }

  // Returns light transmittance [0..1] with pixel-accurate VTF alpha sampling for -textureshadows!
  float transmission(const Vec3f &o, const Vec3f &d, float t_min, float t_max, int ignore_face = -1) const {
    if (nodes.empty()) return 1.0f;
    Vec3f inv_d{
        std::abs(d.x) > 1e-8f ? 1.0f / d.x : 1e8f,
        std::abs(d.y) > 1e-8f ? 1.0f / d.y : 1e8f,
        std::abs(d.z) > 1e-8f ? 1.0f / d.z : 1e8f,
    };
    float vis = 1.0f;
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
          float ht = 0, bu = 0, bv = 0;
          if (hit_tri(o, d, tr, t_min, t_max, ht, bu, bv)) {
            float op = tr.opacity;
            if (tr.alpha_tex_idx >= 0) {
              float su = tr.u0 + bu * tr.du1 + bv * tr.du2;
              float sv = tr.v0_uv + bu * tr.dv1 + bv * tr.dv2;
              op = alpha_texes[static_cast<size_t>(tr.alpha_tex_idx)].sample_opacity(su, sv);
            }
            if (op >= 0.99f) return 0.0f;
            if (op > 0.01f) {
              vis *= (1.0f - op);
              if (vis <= 0.01f) return 0.0f;
            }
          }
        }
      } else {
        if (nd.left >= 0 && sp < 63) stack[sp++] = nd.left;
        if (nd.right >= 0 && sp < 63) stack[sp++] = nd.right;
      }
    }
    return vis;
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
          float ht = 0, bu = 0, bv = 0;
          if (hit_tri(o, d, tr, t_min, best_t, ht, bu, bv)) {
            if (tr.alpha_tex_idx >= 0) {
              float su = tr.u0 + bu * tr.du1 + bv * tr.du2;
              float sv = tr.v0_uv + bu * tr.dv1 + bv * tr.dv2;
              if (alpha_texes[static_cast<size_t>(tr.alpha_tex_idx)].sample_opacity(su, sv) < 0.25f) {
                continue;
              }
            }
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

// Compute exact Valve Source attenuation factor (normalized to 100-unit Valve reference scale)
float eval_light_attenuation(const PointLight &l, float dist) {
  if (l.zero_dist > 1.0f && dist >= l.zero_dist) return 0.0f;
  float denom = l.const_attn + l.linear_attn * dist + l.quad_attn * dist * dist;
  float ratio = 1.0f;
  if (l.fifty_dist > 1.0f) {
    // Source Engine _fifty_percent_distance: 50% brightness at fifty_dist!
    float d50 = l.fifty_dist;
    ratio = (d50 * d50) / std::max(100.0f, dist * dist + d50 * d50 * 0.15f);
  } else if (denom > 1e-6f) {
    // Normalize Valve C + L*d + Q*d^2 so default (0, 0, 1) matches Source's 100-unit scale!
    float ref = std::max(1.0f, l.const_attn + l.linear_attn * 100.0f + l.quad_attn * 10000.0f);
    ratio = ref / std::max(denom, ref * 0.08f);
  }
  // Smooth falloff to 0 at _zero_percent_distance (Valve linear tail from 0.8*d0 to d0)
  if (l.zero_dist > 1.0f && dist > l.zero_dist * 0.75f) {
    float fade = 1.0f - (dist - l.zero_dist * 0.75f) / std::max(1.0f, l.zero_dist * 0.25f);
    ratio *= std::clamp(fade, 0.0f, 1.0f);
  }
  return ratio;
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
  float hr = -1, hg = -1, hb = -1, hintensity = 1;
  float har = -1, hag = -1, hab = -1, haintensity = 1;
  float hdr_scale = 1.0f, amb_hdr_scale = 1.0f;
  double pitch = -50.0, yaw = 225.0, spread = 2.5;
  double inner_c = 30.0, outer_c = 45.0;
  float c_attn = 0.0f, l_attn = 0.0f, q_attn = 1.0f;
  float d50 = 0.0f, d0 = 0.0f, hard_falloff = 0.0f, spot_exp = 1.0f;
  int style = 0;
  bool has_pitch = false;

  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line == "{") {
      in_ent = true;
      cls.clear();
      orig = {};
      r = g = b = 255; intensity = 200;
      ar = 140; ag = 165; ab = 200; aintensity = 150;
      hr = hg = hb = -1; hintensity = 1;
      har = hag = hab = -1; haintensity = 1;
      hdr_scale = 1.0f; amb_hdr_scale = 1.0f;
      pitch = -50.0; yaw = 225.0; spread = 2.5;
      inner_c = 30.0; outer_c = 45.0;
      c_attn = 0.0f; l_attn = 0.0f; q_attn = 1.0f;
      d50 = 0.0f; d0 = 0.0f; hard_falloff = 0.0f; spot_exp = 1.0f;
      style = 0;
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
          bool valid_hdr_sun = (hr >= 0.0f && hg >= 0.0f && hb >= 0.0f && hintensity >= 10.0f);
          bool valid_hdr_amb = (har >= 0.0f && hag >= 0.0f && hab >= 0.0f && haintensity >= 10.0f);
          env_light.hdr_sun_r = valid_hdr_sun ? (hr / 255.0f) : env_light.sun_r;
          env_light.hdr_sun_g = valid_hdr_sun ? (hg / 255.0f) : env_light.sun_g;
          env_light.hdr_sun_b = valid_hdr_sun ? (hb / 255.0f) : env_light.sun_b;
          env_light.hdr_sun_intensity = (valid_hdr_sun ? hintensity : env_light.sun_intensity) * hdr_scale;
          env_light.hdr_amb_r = valid_hdr_amb ? (har / 255.0f) : env_light.amb_r;
          env_light.hdr_amb_g = valid_hdr_amb ? (hag / 255.0f) : env_light.amb_g;
          env_light.hdr_amb_b = valid_hdr_amb ? (hab / 255.0f) : env_light.amb_b;
          env_light.hdr_amb_intensity = (valid_hdr_amb ? haintensity : env_light.amb_intensity) * amb_hdr_scale;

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
          bool valid_hdr = (hr >= 0.0f && hg >= 0.0f && hb >= 0.0f && hintensity >= 10.0f);
          pl.hdr_r = valid_hdr ? (hr / 255.0f) : pl.r;
          pl.hdr_g = valid_hdr ? (hg / 255.0f) : pl.g;
          pl.hdr_b = valid_hdr ? (hb / 255.0f) : pl.b;
          pl.hdr_intensity = (valid_hdr ? hintensity : pl.intensity) * hdr_scale;
          pl.is_spot = (cls == "light_spot");
          pl.style = static_cast<uint8_t>(std::clamp(style, 0, 63));
          pl.const_attn = std::max(0.0f, c_attn);
          pl.linear_attn = std::max(0.0f, l_attn);
          pl.quad_attn = (c_attn == 0.0f && l_attn == 0.0f && q_attn <= 0.0f) ? 1.0f : std::max(0.0f, q_attn);
          pl.fifty_dist = std::max(0.0f, d50);
          pl.zero_dist = std::max(0.0f, d0 > 0.0f ? d0 : hard_falloff);
          pl.exponent = std::clamp(spot_exp, 0.1f, 32.0f);
          pl.max_radius = (pl.zero_dist > 1.0f) ? pl.zero_dist
                          : std::clamp(std::sqrt(std::max(100.0f, pl.intensity)) * 75.0f, 650.0f, 2400.0f);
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
      else if (k == "_lightHDR") { std::istringstream vs(v); vs >> hr >> hg >> hb >> hintensity; }
      else if (k == "_ambientHDR") { std::istringstream vs(v); vs >> har >> hag >> hab >> haintensity; }
      else if (k == "_lightscaleHDR") { std::istringstream vs(v); vs >> hdr_scale; }
      else if (k == "_AmbientScaleHDR") { std::istringstream vs(v); vs >> amb_hdr_scale; }
      else if (k == "_constant_attn") { std::istringstream vs(v); vs >> c_attn; }
      else if (k == "_linear_attn") { std::istringstream vs(v); vs >> l_attn; }
      else if (k == "_quadratic_attn") { std::istringstream vs(v); vs >> q_attn; }
      else if (k == "_fifty_percent_distance") { std::istringstream vs(v); vs >> d50; }
      else if (k == "_zero_percent_distance") { std::istringstream vs(v); vs >> d0; }
      else if (k == "_hardfalloff") { std::istringstream vs(v); vs >> hard_falloff; }
      else if (k == "_exponent") { std::istringstream vs(v); vs >> spot_exp; }
      else if (k == "style") { std::istringstream vs(v); vs >> style; }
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

// Serialize Valve HardwareVerts (.vhv v2) binary file matching Source Engine / Garry's Mod loader
#pragma pack(push, 1)
struct VhvFileHeader {
  int32_t version = 2;
  int32_t checksum = 0;
  int32_t vertexFlags = 4;  // VERTEX_COLOR
  int32_t vertexSize = 4;   // 4 bytes (BGRA Color32)
  int32_t numVertexes = 0;
  int32_t numMeshes = 0;
  int32_t unused[4] = {0, 0, 0, 0};
};
struct VhvMeshHeader {
  int32_t lod = 0;
  int32_t numVertexes = 0;
  int32_t offset = 0;
  int32_t unused[4] = {0, 0, 0, 0};
};
#pragma pack(pop)
static_assert(sizeof(VhvFileHeader) == 40, "VhvFileHeader must be 40 bytes");
static_assert(sizeof(VhvMeshHeader) == 28, "VhvMeshHeader must be 28 bytes");

uint8_t linear_to_srgb_u8(float c) {
  float g = std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f);
  return static_cast<uint8_t>(std::clamp(std::lround(g * 255.0f), 0L, 255L));
}

struct ParsedStaticProp {
  std::string model;
  Vec3f origin;
  float angles[3] = {0, 0, 0};
  uint16_t leaf = 1;
  uint8_t flags = 0;
};

}  // namespace

int main(int argc, char **argv) {
  auto t0 = std::chrono::steady_clock::now();
  std::string bsp_path;
  std::string lights_rad_path;
  std::string game_dir;
  bool fast_rad = false;
  bool final_rad = false;
  bool extra_samples = false;
  bool write_ldr = true;
  bool write_hdr = false;
  bool static_prop_lighting = false;
  bool static_prop_polys = false;
  bool texture_shadows = false;
  bool no_ss_props = false;
  bool enable_bumplight = true;
  float smooth_angle_deg = 45.0f;
  int bounce_count = -1;  // -1 = auto (0 for -fast, 2 for normal, 4 for -final)
  int num_threads = std::max(1u, std::thread::hardware_concurrency());

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-fast") {
      fast_rad = true;
      enable_bumplight = false;
    } else if (arg == "-final") {
      final_rad = true;
      extra_samples = true;
      static_prop_lighting = true;
      static_prop_polys = true;
      texture_shadows = true;
    } else if (arg == "-extra") {
      extra_samples = true;
    } else if (arg == "-nobump") {
      enable_bumplight = false;
    } else if (arg == "-ldr") {
      write_ldr = true;
      write_hdr = false;
    } else if (arg == "-hdr") {
      write_ldr = false;
      write_hdr = true;
    } else if (arg == "-both") {
      write_ldr = true;
      write_hdr = true;
    } else if (arg == "-staticproplighting") {
      static_prop_lighting = true;
    } else if (arg == "-staticproppolys") {
      static_prop_polys = true;
    } else if (arg == "-textureshadows") {
      texture_shadows = true;
    } else if (arg == "-nossprops") {
      no_ss_props = true;
    } else if (arg == "-smooth" && i + 1 < argc) {
      smooth_angle_deg = std::clamp(std::strtof(argv[++i], nullptr), 0.0f, 180.0f);
    } else if (arg == "-lights" && i + 1 < argc) {
      lights_rad_path = argv[++i];
    } else if (arg == "-game" && i + 1 < argc) {
      game_dir = argv[++i];
    } else if (arg == "-bounce" && i + 1 < argc) {
      bounce_count = std::clamp(std::atoi(argv[++i]), 0, 16);
    } else if (arg == "-threads" && i + 1 < argc) {
      num_threads = std::max(1, std::atoi(argv[++i]));
    } else if ((arg == "-StaticPropSampleScale" || arg == "-maxdispsamplesize" ||
                arg == "-chop" || arg == "-maxchop" || arg == "-dlightmap") &&
               i + 1 < argc) {
      ++i;
    } else if (arg == "-low" || arg == "-v" || arg == "-verbose" || arg == "-noextra" ||
               arg == "-nolog" || arg == "-StaticPropLightingOld") {
      if (arg == "-noextra") extra_samples = false;
    } else if (!arg.empty() && arg[0] != '-') {
      bsp_path = arg;
    }
  }
  if (bounce_count < 0) {
    bounce_count = fast_rad ? 0 : (final_rad ? 4 : 2);
  }
  if (bsp_path.empty()) {
    std::cerr << "Usage: vrad [-ldr|-hdr|-both] [-fast|-final] [-extra] [-smooth N] "
                 "[-staticproplighting] [-staticproppolys] [-textureshadows] "
                 "[-bounce N] [-threads N] [-game <dir>] <map.bsp>\n";
    return 1;
  }

  std::filesystem::path p(bsp_path);
  if (p.extension() != ".bsp") p.replace_extension(".bsp");

  std::cout << "Valve Software - vrad (Hammer++ Native C++20 Full Radiosity & Raytracer)\n";
  std::cout << num_threads << " threads"
            << (fast_rad ? " (-fast)" : (final_rad ? " (-final)" : " (normal)"))
            << (extra_samples ? " -extra" : "")
            << (static_prop_lighting ? " -staticproplighting" : "")
            << (static_prop_polys ? " -staticproppolys" : "")
            << (texture_shadows ? " -textureshadows" : "") << "\n";
  std::cout << "Reading " << p.string() << "...\n";

  std::string err;
  BspFile bsp;
  if (!bsp.load(p.string(), &err)) {
    std::cerr << "Error loading BSP: " << err << "\n";
    return 1;
  }

  // Mount BSP LUMP_PAKFILE + Source game VPKs/loose assets for .mdl (-staticproppolys / .vhv) & VTF (-textureshadows)
  AssetManager assets;
  if (static_prop_polys || static_prop_lighting || texture_shadows) {
    if (!bsp.lumps[LUMP_PAKFILE].empty()) {
      assets.add_pak_buffer(bsp.lumps[LUMP_PAKFILE]);
    }
    assets.mount_default_source_games(game_dir);
  }

  std::string ent_str(bsp.lumps[LUMP_ENTITIES].begin(), bsp.lumps[LUMP_ENTITIES].end());
  std::vector<PointLight> lights;
  EnvLight env_light;
  parse_lights_from_entities(ent_str, lights, env_light);

  auto faces = bsp.get_lump_vec<BspFace>(LUMP_FACES);
  auto texinfos = bsp.get_lump_vec<BspTexInfo>(LUMP_TEXINFO);
  auto texdatas = bsp.get_lump_vec<BspTexData>(LUMP_TEXDATA);
  auto texstr_tbl = bsp.get_lump_vec<int32_t>(LUMP_TEXDATA_STRING_TABLE);
  const auto &texstr_data = bsp.lumps[LUMP_TEXDATA_STRING_DATA];
  auto planes = bsp.get_lump_vec<BspPlane>(LUMP_PLANES);
  auto nodes = bsp.get_lump_vec<BspNode>(LUMP_NODES);
  auto verts = bsp.get_lump_vec<BspVertex>(LUMP_VERTEXES);
  auto edges = bsp.get_lump_vec<BspEdge>(LUMP_EDGES);
  auto surfedges = bsp.get_lump_vec<int32_t>(LUMP_SURFEDGES);
  auto leafs = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);
  auto disp_infos = bsp.get_lump_vec<BspDispInfo>(LUMP_DISPINFO);
  auto disp_verts = bsp.get_lump_vec<BspDispVert>(LUMP_DISP_VERTS);

  auto find_cluster_for_point = [&](const Vec3f &pt) -> int32_t {
    if (nodes.empty() || leafs.empty()) return 0;
    int32_t cur = 0;
    while (cur >= 0 && static_cast<size_t>(cur) < nodes.size()) {
      const auto &nd = nodes[static_cast<size_t>(cur)];
      if (nd.planenum < 0 || static_cast<size_t>(nd.planenum) >= planes.size()) break;
      const auto &pl = planes[static_cast<size_t>(nd.planenum)];
      float d = pt.x * pl.normal[0] + pt.y * pl.normal[1] + pt.z * pl.normal[2] - pl.dist;
      cur = (d >= 0.0f) ? nd.children[0] : nd.children[1];
    }
    int32_t lf = -(cur + 1);
    if (lf >= 0 && static_cast<size_t>(lf) < leafs.size() && leafs[static_cast<size_t>(lf)].cluster >= 0) {
      return leafs[static_cast<size_t>(lf)].cluster;
    }
    return 0;
  };

  auto get_face_material_lower = [&](int16_t ti_idx) -> std::string {
    if (ti_idx < 0 || static_cast<size_t>(ti_idx) >= texinfos.size()) return "";
    int32_t td = texinfos[static_cast<size_t>(ti_idx)].texdata;
    if (td < 0 || static_cast<size_t>(td) >= texdatas.size()) return "";
    int32_t st = texdatas[static_cast<size_t>(td)].nameStringTableID;
    if (st < 0 || static_cast<size_t>(st) >= texstr_tbl.size()) return "";
    int32_t ofs = texstr_tbl[static_cast<size_t>(st)];
    if (ofs < 0 || static_cast<size_t>(ofs) >= texstr_data.size()) return "";
    std::string s(reinterpret_cast<const char *>(texstr_data.data() + ofs));
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    return s;
  };

  auto get_face_reflectivity = [&](int16_t ti_idx) -> Vec3f {
    if (ti_idx < 0 || static_cast<size_t>(ti_idx) >= texinfos.size()) return {0.5f, 0.5f, 0.5f};
    int32_t td = texinfos[static_cast<size_t>(ti_idx)].texdata;
    if (td < 0 || static_cast<size_t>(td) >= texdatas.size()) return {0.5f, 0.5f, 0.5f};
    const auto &t = texdatas[static_cast<size_t>(td)];
    return {std::clamp(t.reflectivity[0], 0.04f, 0.95f),
            std::clamp(t.reflectivity[1], 0.04f, 0.95f),
            std::clamp(t.reflectivity[2], 0.04f, 0.95f)};
  };

  // Cache VTF alpha textures for pixel-accurate -textureshadows
  SceneBvh bvh;
  std::unordered_map<std::string, int> alpha_tex_cache;
  auto get_alpha_tex_for_mat = [&](const std::string &mat_name) -> int {
    if (!texture_shadows || mat_name.empty()) return -1;
    auto it = alpha_tex_cache.find(mat_name);
    if (it != alpha_tex_cache.end()) return it->second;
    int res = -1;
    VmtMaterial vmt;
    if (assets.load_vmt(mat_name, vmt) && (vmt.alphatest || vmt.translucent)) {
      std::string bt = vmt.basetexture.empty() ? mat_name : vmt.basetexture;
      VtfImage vtf;
      if (assets.load_vtf(bt, vtf) && vtf.width > 0 && vtf.height > 0 &&
          vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
        AlphaTex at{};
        at.width = vtf.width;
        at.height = vtf.height;
        at.alphatest = vmt.alphatest;
        size_t np = static_cast<size_t>(vtf.width) * vtf.height;
        at.alpha.resize(np);
        for (size_t i = 0; i < np; ++i) at.alpha[i] = vtf.rgba[i * 4 + 3];
        res = static_cast<int>(bvh.alpha_texes.size());
        bvh.alpha_texes.push_back(std::move(at));
      }
    }
    alpha_tex_cache[mat_name] = res;
    return res;
  };

  // Displaced terrain grid per displacement face
  struct DispMesh {
    int side = 0;
    std::vector<Vec3f> pts;
    std::vector<Vec3f> norms;
  };
  std::vector<int> face_to_disp_mesh(faces.size(), -1);
  std::vector<DispMesh> disp_meshes;
  size_t disp_bvh_tris = 0;
  size_t alpha_bvh_tris = 0;
  size_t prop_bvh_tris = 0;

  std::vector<Vec3f> face_centers(faces.size());
  std::vector<Vec3f> face_normals(faces.size(), {0, 0, 1});
  std::vector<Vec3f> face_bmin(faces.size(), {1e30f, 1e30f, 1e30f});
  std::vector<Vec3f> face_bmax(faces.size(), {-1e30f, -1e30f, -1e30f});
  std::vector<Vec3f> face_reflectivity(faces.size(), {0.5f, 0.5f, 0.5f});
  std::vector<std::vector<uint16_t>> face_vert_ids(faces.size());

  auto push_tri = [&](const Vec3f &a, const Vec3f &b, const Vec3f &c, int fi, float opacity,
                      int alpha_idx = -1, float ua = 0, float va = 0, float ub = 0, float vb = 0,
                      float uc = 0, float vc = 0) {
    Tri tr{};
    tr.v0 = a;
    tr.e1 = b - a;
    tr.e2 = c - a;
    tr.bmin = {std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})};
    tr.bmax = {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})};
    tr.cent = (a + b + c) * (1.0f / 3.0f);
    tr.u0 = ua; tr.v0_uv = va;
    tr.du1 = ub - ua; tr.dv1 = vb - va;
    tr.du2 = uc - ua; tr.dv2 = vc - va;
    tr.face_idx = fi;
    tr.alpha_tex_idx = alpha_idx;
    tr.opacity = opacity;
    bvh.tris.push_back(tr);
  };

  for (size_t fi = 0; fi < faces.size(); ++fi) {
    const auto &f = faces[fi];
    if (f.planenum < planes.size()) {
      face_normals[fi] = Vec3f{planes[f.planenum].normal[0], planes[f.planenum].normal[1],
                               planes[f.planenum].normal[2]}.norm();
    }
    face_reflectivity[fi] = get_face_reflectivity(f.texinfo);

    int32_t tflags = (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size())
                         ? texinfos[static_cast<size_t>(f.texinfo)].flags
                         : 0;
    bool is_sky_or_water = ((tflags & (0x0002 | 0x0004 | 0x0008 | 0x0400)) != 0);
    bool is_trans = ((tflags & 0x0010) != 0);
    float tri_opacity = 0.0f;
    int alpha_idx = -1;
    std::string mat = get_face_material_lower(f.texinfo);
    if (!is_sky_or_water) {
      if (texture_shadows) {
        alpha_idx = get_alpha_tex_for_mat(mat);
      }
      if (alpha_idx >= 0) {
        tri_opacity = 0.5f;  // pixel-sampled at ray hit!
      } else if (!is_trans) {
        tri_opacity = 1.0f;
        if (texture_shadows && (mat.find("fence") != std::string::npos || mat.find("grate") != std::string::npos ||
                                mat.find("chainlink") != std::string::npos || mat.find("foliage") != std::string::npos ||
                                mat.find("leaves") != std::string::npos)) {
          tri_opacity = 0.55f;
        }
      } else if (texture_shadows) {
        tri_opacity = (mat.find("glass") != std::string::npos || mat.find("window") != std::string::npos) ? 0.18f : 0.55f;
      }
    }

    std::vector<Vec3f> poly;
    std::vector<std::pair<float, float>> poly_uv;
    poly.reserve(static_cast<size_t>(std::max<int16_t>(0, f.numedges)));
    face_vert_ids[fi].reserve(static_cast<size_t>(std::max<int16_t>(0, f.numedges)));

    float inv_tw = 1.0f / 512.0f, inv_th = 1.0f / 512.0f;
    const BspTexInfo *ti_ptr = nullptr;
    if (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size()) {
      ti_ptr = &texinfos[static_cast<size_t>(f.texinfo)];
      if (ti_ptr->texdata >= 0 && static_cast<size_t>(ti_ptr->texdata) < texdatas.size()) {
        inv_tw = 1.0f / std::max(1.0f, static_cast<float>(texdatas[static_cast<size_t>(ti_ptr->texdata)].width));
        inv_th = 1.0f / std::max(1.0f, static_cast<float>(texdatas[static_cast<size_t>(ti_ptr->texdata)].height));
      }
    }

    Vec3f cen{};
    for (int k = 0; k < f.numedges; ++k) {
      int32_t se = surfedges[static_cast<size_t>(f.firstedge + k)];
      uint16_t vi = (se >= 0) ? edges[static_cast<size_t>(se)].v[0] : edges[static_cast<size_t>(-se)].v[1];
      if (vi < verts.size()) {
        Vec3f vp{verts[vi].point[0], verts[vi].point[1], verts[vi].point[2]};
        poly.push_back(vp);
        face_vert_ids[fi].push_back(vi);
        float u = 0, v = 0;
        if (ti_ptr) {
          u = (vp.x * ti_ptr->textureVecs[0][0] + vp.y * ti_ptr->textureVecs[0][1] +
               vp.z * ti_ptr->textureVecs[0][2] + ti_ptr->textureVecs[0][3]) * inv_tw;
          v = (vp.x * ti_ptr->textureVecs[1][0] + vp.y * ti_ptr->textureVecs[1][1] +
               vp.z * ti_ptr->textureVecs[1][2] + ti_ptr->textureVecs[1][3]) * inv_th;
        }
        poly_uv.emplace_back(u, v);
        cen = cen + vp;
        face_bmin[fi] = {std::min(face_bmin[fi].x, vp.x), std::min(face_bmin[fi].y, vp.y), std::min(face_bmin[fi].z, vp.z)};
        face_bmax[fi] = {std::max(face_bmax[fi].x, vp.x), std::max(face_bmax[fi].y, vp.y), std::max(face_bmax[fi].z, vp.z)};
      }
    }
    if (!poly.empty()) face_centers[fi] = cen * (1.0f / static_cast<float>(poly.size()));

    if (f.dispinfo >= 0 && static_cast<size_t>(f.dispinfo) < disp_infos.size() && poly.size() == 4) {
      const auto &di = disp_infos[static_cast<size_t>(f.dispinfo)];
      int side = (1 << std::clamp(di.power, 2, 4)) + 1;
      size_t vcount = static_cast<size_t>(side * side);
      if (di.DispVertStart >= 0 && static_cast<size_t>(di.DispVertStart) + vcount <= disp_verts.size()) {
        Vec3f sp{di.startPosition[0], di.startPosition[1], di.startPosition[2]};
        int start_c = 0;
        float best_d2 = 1e30f;
        for (int c = 0; c < 4; ++c) {
          Vec3f diff = poly[static_cast<size_t>(c)] - sp;
          float d2 = diff.dot(diff);
          if (d2 < best_d2) { best_d2 = d2; start_c = c; }
        }
        Vec3f c0 = poly[static_cast<size_t>(start_c)];
        Vec3f c1 = poly[static_cast<size_t>((start_c + 1) & 3)];
        Vec3f c2 = poly[static_cast<size_t>((start_c + 2) & 3)];
        Vec3f c3 = poly[static_cast<size_t>((start_c + 3) & 3)];

        DispMesh dm{};
        dm.side = side;
        dm.pts.resize(vcount);
        dm.norms.resize(vcount, face_normals[fi]);
        float inv_s = 1.0f / static_cast<float>(side - 1);
        for (int r = 0; r < side; ++r) {
          float v = static_cast<float>(r) * inv_s;
          Vec3f e_left = c0 * (1.0f - v) + c3 * v;
          Vec3f e_right = c1 * (1.0f - v) + c2 * v;
          for (int col = 0; col < side; ++col) {
            float u = static_cast<float>(col) * inv_s;
            Vec3f base = e_left * (1.0f - u) + e_right * u;
            const auto &dv = disp_verts[static_cast<size_t>(di.DispVertStart + r * side + col)];
            Vec3f p3 = base + Vec3f{dv.vec[0], dv.vec[1], dv.vec[2]} * dv.dist;
            dm.pts[static_cast<size_t>(r * side + col)] = p3;
            face_bmin[fi] = {std::min(face_bmin[fi].x, p3.x), std::min(face_bmin[fi].y, p3.y), std::min(face_bmin[fi].z, p3.z)};
            face_bmax[fi] = {std::max(face_bmax[fi].x, p3.x), std::max(face_bmax[fi].y, p3.y), std::max(face_bmax[fi].z, p3.z)};
          }
        }
        for (int r = 0; r < side; ++r) {
          for (int col = 0; col < side; ++col) {
            int cl = std::max(0, col - 1), cr = std::min(side - 1, col + 1);
            int rd = std::max(0, r - 1), ru = std::min(side - 1, r + 1);
            Vec3f du = dm.pts[static_cast<size_t>(r * side + cr)] - dm.pts[static_cast<size_t>(r * side + cl)];
            Vec3f dv = dm.pts[static_cast<size_t>(ru * side + col)] - dm.pts[static_cast<size_t>(rd * side + col)];
            Vec3f nn = du.cross(dv);
            if (nn.dot(face_normals[fi]) < 0.0f) nn = nn * -1.0f;
            if (nn.len() > 1e-5f) dm.norms[static_cast<size_t>(r * side + col)] = nn.norm();
          }
        }
        if (tri_opacity > 0.0f) {
          for (int r = 0; r + 1 < side; ++r) {
            for (int col = 0; col + 1 < side; ++col) {
              const Vec3f &p00 = dm.pts[static_cast<size_t>(r * side + col)];
              const Vec3f &p10 = dm.pts[static_cast<size_t>(r * side + col + 1)];
              const Vec3f &p11 = dm.pts[static_cast<size_t>((r + 1) * side + col + 1)];
              const Vec3f &p01 = dm.pts[static_cast<size_t>((r + 1) * side + col)];
              push_tri(p00, p10, p11, static_cast<int>(fi), tri_opacity);
              push_tri(p00, p11, p01, static_cast<int>(fi), tri_opacity);
              disp_bvh_tris += 2;
            }
          }
        }
        face_to_disp_mesh[fi] = static_cast<int>(disp_meshes.size());
        disp_meshes.push_back(std::move(dm));
        continue;
      }
    }

    if (tri_opacity > 0.0f && poly.size() >= 3) {
      for (size_t k = 1; k + 1 < poly.size(); ++k) {
        push_tri(poly[0], poly[k], poly[k + 1], static_cast<int>(fi), tri_opacity, alpha_idx,
                 poly_uv[0].first, poly_uv[0].second,
                 poly_uv[k].first, poly_uv[k].second,
                 poly_uv[k + 1].first, poly_uv[k + 1].second);
        if (alpha_idx >= 0 || tri_opacity < 0.99f) ++alpha_bvh_tris;
      }
    }
  }

  // Parse LUMP_GAME_LUMP ('sprp') static props for BOTH -staticproppolys (BVH shadows) AND -staticproplighting (.vhv + ambient cubes)!
  std::vector<ParsedStaticProp> parsed_props;
  std::vector<std::vector<Vec3f>> leaf_prop_pts(leafs.size());
  if (bsp.lumps[LUMP_GAME_LUMP].size() >= sizeof(int32_t)) {
    const auto &gl = bsp.lumps[LUMP_GAME_LUMP];
    int32_t gl_cnt = 0;
    std::memcpy(&gl_cnt, gl.data(), sizeof(int32_t));
    for (int32_t k = 0; k < gl_cnt; ++k) {
      size_t eofs = sizeof(int32_t) + static_cast<size_t>(k) * sizeof(BspGameLumpEntry);
      if (eofs + sizeof(BspGameLumpEntry) > gl.size()) break;
      BspGameLumpEntry ge{};
      std::memcpy(&ge, gl.data() + eofs, sizeof(ge));
      if (ge.id == 0x73707270 && ge.fileofs >= 0 && static_cast<size_t>(ge.fileofs) + 12 <= gl.size()) {
        size_t pos_gl = static_cast<size_t>(ge.fileofs);
        int32_t dict_n = 0;
        std::memcpy(&dict_n, gl.data() + pos_gl, 4);
        pos_gl += 4;
        std::vector<std::string> dict;
        dict.reserve(static_cast<size_t>(std::max(0, dict_n)));
        for (int32_t d = 0; d < dict_n && pos_gl + 128 <= gl.size(); ++d) {
          char buf[129] = {};
          std::memcpy(buf, gl.data() + pos_gl, 128);
          dict.emplace_back(buf);
          pos_gl += 128;
        }
        if (pos_gl + 4 > gl.size()) break;
        int32_t leaf_n = 0;
        std::memcpy(&leaf_n, gl.data() + pos_gl, 4);
        size_t leaf_arr_ofs = pos_gl + 4;
        pos_gl += 4 + static_cast<size_t>(std::max(0, leaf_n)) * 2;
        if (pos_gl + 4 > gl.size()) break;
        int32_t prop_n = 0;
        std::memcpy(&prop_n, gl.data() + pos_gl, 4);
        pos_gl += 4;
        size_t lump_end = std::min(gl.size(), static_cast<size_t>(ge.fileofs) + static_cast<size_t>(std::max(0, ge.filelen)));
        size_t prop_stride = (prop_n > 0 && lump_end > pos_gl) ? ((lump_end - pos_gl) / static_cast<size_t>(prop_n))
                                                               : sizeof(BspStaticPropV10);
        if (prop_stride < 56) prop_stride = sizeof(BspStaticPropV10);

        for (int32_t pi = 0; pi < prop_n && pos_gl + 32 <= gl.size(); ++pi) {
          float org[3], ang[3];
          uint16_t ptype = 0, fleaf = 0, lcnt = 0;
          uint8_t solid_f = 0, pflags = 0;
          std::memcpy(org, gl.data() + pos_gl + 0, 12);
          std::memcpy(ang, gl.data() + pos_gl + 12, 12);
          std::memcpy(&ptype, gl.data() + pos_gl + 24, 2);
          std::memcpy(&fleaf, gl.data() + pos_gl + 26, 2);
          std::memcpy(&lcnt, gl.data() + pos_gl + 28, 2);
          std::memcpy(&solid_f, gl.data() + pos_gl + 30, 1);
          std::memcpy(&pflags, gl.data() + pos_gl + 31, 1);
          pos_gl += prop_stride;

          uint16_t li = 1;
          if (lcnt > 0 && leaf_arr_ofs + static_cast<size_t>(fleaf + 1) * 2 <= gl.size()) {
            std::memcpy(&li, gl.data() + leaf_arr_ofs + static_cast<size_t>(fleaf) * 2, 2);
          }
          if (!no_ss_props && li > 0 && li < leafs.size() && leaf_prop_pts[li].size() < 16) {
            leaf_prop_pts[li].push_back({org[0], org[1], org[2] + 24.0f});
          }
          ParsedStaticProp psp{};
          if (ptype < dict.size()) psp.model = dict[ptype];
          psp.origin = {org[0], org[1], org[2]};
          psp.angles[0] = ang[0]; psp.angles[1] = ang[1]; psp.angles[2] = ang[2];
          psp.leaf = li;
          psp.flags = pflags;
          parsed_props.push_back(std::move(psp));
        }
        break;
      }
    }
  }

  // Load unique static prop .mdl geometries once for -staticproppolys (real prop shadows) & .vhv per-vertex lighting!
  std::unordered_map<std::string, MdlModel> mdl_cache;
  if ((static_prop_polys || static_prop_lighting) && !parsed_props.empty()) {
    for (const auto &psp : parsed_props) {
      if (psp.model.empty() || mdl_cache.count(psp.model)) continue;
      MdlModel mdl;
      if (assets.load_mdl(psp.model, mdl) && !mdl.vertices.empty()) {
        mdl_cache.emplace(psp.model, std::move(mdl));
      } else {
        mdl_cache.emplace(psp.model, MdlModel{});
      }
    }
    if (static_prop_polys) {
      for (size_t pi = 0; pi < parsed_props.size(); ++pi) {
        const auto &psp = parsed_props[pi];
        if ((psp.flags & 0x10) != 0) continue;  // STATIC_PROP_NO_SHADOW
        auto it = mdl_cache.find(psp.model);
        if (it == mdl_cache.end() || it->second.indices.size() < 3) continue;
        const MdlModel &mdl = it->second;
        Mat3f rot = Mat3f::from_angles(psp.angles[0], psp.angles[1], psp.angles[2]);
        std::vector<Vec3f> wpos(mdl.vertices.size());
        for (size_t vi = 0; vi < mdl.vertices.size(); ++vi) {
          Vec3f lp{static_cast<float>(mdl.vertices[vi].pos.x),
                   static_cast<float>(mdl.vertices[vi].pos.y),
                   static_cast<float>(mdl.vertices[vi].pos.z)};
          wpos[vi] = rot.mul_vec(lp) + psp.origin;
        }
        // Pre-resolve VTF alpha index per model material
        std::vector<int> mat_alpha(mdl.materials.size(), -1);
        if (texture_shadows) {
          for (size_t mi = 0; mi < mdl.materials.size(); ++mi) {
            mat_alpha[mi] = get_alpha_tex_for_mat(mdl.materials[mi]);
          }
        }
        int prop_face_id = -2 - static_cast<int>(pi);
        size_t ntris = mdl.indices.size() / 3;
        for (size_t t = 0; t < ntris; ++t) {
          uint32_t i0 = mdl.indices[t * 3 + 0];
          uint32_t i1 = mdl.indices[t * 3 + 1];
          uint32_t i2 = mdl.indices[t * 3 + 2];
          if (i0 >= wpos.size() || i1 >= wpos.size() || i2 >= wpos.size()) continue;
          int aidx = -1;
          if (t < mdl.face_materials.size()) {
            int32_t fm = mdl.face_materials[t];
            if (fm >= 0 && static_cast<size_t>(fm) < mat_alpha.size()) aidx = mat_alpha[static_cast<size_t>(fm)];
          }
          push_tri(wpos[i0], wpos[i1], wpos[i2], prop_face_id, (aidx >= 0) ? 0.5f : 1.0f, aidx,
                   static_cast<float>(mdl.vertices[i0].uv.x), static_cast<float>(mdl.vertices[i0].uv.y),
                   static_cast<float>(mdl.vertices[i1].uv.x), static_cast<float>(mdl.vertices[i1].uv.y),
                   static_cast<float>(mdl.vertices[i2].uv.x), static_cast<float>(mdl.vertices[i2].uv.y));
          ++prop_bvh_tris;
          if (aidx >= 0) ++alpha_bvh_tris;
        }
      }
    }
  }

  bvh.build();
  std::cout << "Built BVH over " << bvh.tris.size() << " triangles (" << bvh.nodes.size()
            << " nodes, " << disp_bvh_tris << " disp, " << prop_bvh_tris << " staticprop, "
            << alpha_bvh_tris << " alpha-tested/translucent [" << bvh.alpha_texes.size() << " VTFs])\n";

  // Precompute Phong smoothed per-face-vertex normals (-smooth <deg> + smoothingGroups)
  std::vector<std::vector<Vec3f>> face_smooth_normals(faces.size());
  const float cos_smooth = std::cos(smooth_angle_deg * static_cast<float>(kPi / 180.0));
  if (smooth_angle_deg > 1.0f) {
    std::vector<std::vector<size_t>> vert_to_faces(verts.size());
    for (size_t fi = 0; fi < faces.size(); ++fi) {
      for (uint16_t vi : face_vert_ids[fi]) {
        if (vi < verts.size()) vert_to_faces[vi].push_back(fi);
      }
    }
    for (size_t fi = 0; fi < faces.size(); ++fi) {
      const auto &fv = face_vert_ids[fi];
      face_smooth_normals[fi].resize(fv.size(), face_normals[fi]);
      if (faces[fi].smoothingGroups == 0) continue;
      for (size_t k = 0; k < fv.size(); ++k) {
        uint16_t vi = fv[k];
        if (vi >= verts.size()) continue;
        Vec3f acc = face_normals[fi];
        for (size_t ofi : vert_to_faces[vi]) {
          if (ofi == fi) continue;
          if ((faces[ofi].smoothingGroups & faces[fi].smoothingGroups) != 0 &&
              face_normals[ofi].dot(face_normals[fi]) >= cos_smooth) {
            acc = acc + face_normals[ofi];
          }
        }
        face_smooth_normals[fi][k] = acc.norm();
      }
    }
  }

  // Load lights.rad emissive surface textures + standard HL2 emissive lights
  std::unordered_map<std::string, RadEntry> rad_map;
  if (!lights_rad_path.empty()) load_lights_rad(lights_rad_path, rad_map);
  auto adj_rad = p.parent_path() / "lights.rad";
  if (std::filesystem::exists(adj_rad)) load_lights_rad(adj_rad.string(), rad_map);
  size_t rad_face_lights = 0;
  for (size_t fi = 0; fi < faces.size(); ++fi) {
    std::string mat = get_face_material_lower(faces[fi].texinfo);
    if (mat.empty()) continue;
    RadEntry re{};
    bool is_emissive = false;
    auto it = rad_map.find(mat);
    if (it != rad_map.end()) {
      re = it->second;
      is_emissive = true;
    } else if (mat.rfind("lights/", 0) == 0 && mat.find("off") == std::string::npos) {
      if (mat.find("warm") != std::string::npos || mat.find("yellow") != std::string::npos) {
        re = {1.0f, 0.88f, 0.65f, 180.0f};
      } else if (mat.find("red") != std::string::npos) {
        re = {1.0f, 0.25f, 0.20f, 150.0f};
      } else if (mat.find("blue") != std::string::npos || mat.find("cool") != std::string::npos) {
        re = {0.72f, 0.86f, 1.0f, 180.0f};
      } else {
        re = {0.96f, 0.96f, 1.0f, 180.0f};
      }
      is_emissive = true;
    }
    if (is_emissive && rad_face_lights < 512) {
      PointLight pl{};
      pl.origin = face_centers[fi] + face_normals[fi] * 6.0f;
      pl.r = pl.hdr_r = re.r;
      pl.g = pl.hdr_g = re.g;
      pl.b = pl.hdr_b = re.b;
      pl.intensity = pl.hdr_intensity = re.intensity * std::clamp(std::sqrt(std::max(16.0f, faces[fi].area)) / 32.0f, 0.5f, 2.0f);
      pl.is_spot = true;
      pl.is_surface = true;
      pl.spot_dir = face_normals[fi];
      pl.cos_inner = 0.25f;
      pl.cos_outer = -0.1f;
      pl.texinfo = faces[fi].texinfo;
      lights.push_back(pl);
      ++rad_face_lights;
    }
  }
  if (rad_face_lights > 0) {
    std::cout << "Added " << rad_face_lights << " lights.rad emissive surface light(s)\n";
  }

  // Decide 4-basis HL2 Radiosity Normal Mapping (SURF_BUMPLIGHT = 0x0800) budget (keep <= 24 MB)
  size_t est_base_luxels = 0;
  for (size_t fi = 0; fi < faces.size(); ++fi) {
    const auto &f = faces[fi];
    if (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size() &&
        (texinfos[static_cast<size_t>(f.texinfo)].flags & 0x0406) == 0) {
      int w = std::clamp(f.lightmapTextureSizeInLuxels[0] + 1, 1, 33);
      int h = std::clamp(f.lightmapTextureSizeInLuxels[1] + 1, 1, 33);
      est_base_luxels += static_cast<size_t>(w * h);
    }
  }
  const bool use_bumplight = enable_bumplight && (est_base_luxels * 16 <= 24u * 1024u * 1024u);
  if (use_bumplight) {
    for (auto &ti : texinfos) {
      if ((ti.flags & 0x0406) == 0) {
        ti.flags |= 0x0800;  // SURF_BUMPLIGHT
      }
    }
    bsp.set_lump_vec(LUMP_TEXINFO, texinfos);
  }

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

  // Build Valve LUMP_WORLDLIGHTS (15) / LUMP_WORLDLIGHTS_HDR (54) so dynamic props, viewmodels & NPCs get true direct light!
  auto build_worldlights = [&](bool hdr_mode) -> std::vector<BspWorldLight> {
    std::vector<BspWorldLight> wls;
    if (env_light.valid) {
      const float sr = hdr_mode ? env_light.hdr_sun_r : env_light.sun_r;
      const float sg = hdr_mode ? env_light.hdr_sun_g : env_light.sun_g;
      const float sb = hdr_mode ? env_light.hdr_sun_b : env_light.sun_b;
      const float si = hdr_mode ? env_light.hdr_sun_intensity : env_light.sun_intensity;
      const float ar = hdr_mode ? env_light.hdr_amb_r : env_light.amb_r;
      const float ag = hdr_mode ? env_light.hdr_amb_g : env_light.amb_g;
      const float ab = hdr_mode ? env_light.hdr_amb_b : env_light.amb_b;
      const float ai = hdr_mode ? env_light.hdr_amb_intensity : env_light.amb_intensity;

      BspWorldLight sun{};
      sun.type = EMIT_SKYLIGHT;
      sun.cluster = 0;
      sun.normal[0] = -env_light.to_sun.x;
      sun.normal[1] = -env_light.to_sun.y;
      sun.normal[2] = -env_light.to_sun.z;
      float s_scale = si / 255.0f;
      sun.intensity[0] = sr * s_scale;
      sun.intensity[1] = sg * s_scale;
      sun.intensity[2] = sb * s_scale;
      wls.push_back(sun);

      BspWorldLight sky{};
      sky.type = EMIT_SKYAMBIENT;
      sky.cluster = 0;
      float a_scale = ai / 255.0f;
      sky.intensity[0] = ar * a_scale;
      sky.intensity[1] = ag * a_scale;
      sky.intensity[2] = ab * a_scale;
      wls.push_back(sky);
    }
    for (const auto &l : lights) {
      if (wls.size() >= 8192) break;
      BspWorldLight wl{};
      wl.origin[0] = l.origin.x;
      wl.origin[1] = l.origin.y;
      wl.origin[2] = l.origin.z;
      const float lr = hdr_mode ? l.hdr_r : l.r;
      const float lg = hdr_mode ? l.hdr_g : l.g;
      const float lb = hdr_mode ? l.hdr_b : l.b;
      const float li = hdr_mode ? l.hdr_intensity : l.intensity;
      // Match Valve's 100-unit linear radiosity energy scale (verified on gm_construct.bsp!)
      float ref_attn = std::max(1.0f, l.const_attn + l.linear_attn * 100.0f + l.quad_attn * 10000.0f);
      float scale = (li / 255.0f) * ref_attn;
      wl.intensity[0] = lr * scale;
      wl.intensity[1] = lg * scale;
      wl.intensity[2] = lb * scale;
      wl.normal[0] = l.spot_dir.x;
      wl.normal[1] = l.spot_dir.y;
      wl.normal[2] = l.spot_dir.z;
      wl.cluster = find_cluster_for_point(l.origin);
      wl.type = l.is_surface ? EMIT_SURFACE : (l.is_spot ? EMIT_SPOTLIGHT : EMIT_POINT);
      wl.style = l.style;
      wl.stopdot = l.is_spot ? l.cos_inner : 0.0f;
      wl.stopdot2 = l.is_spot ? l.cos_outer : 0.0f;
      wl.exponent = l.is_spot ? l.exponent : 0.0f;
      wl.radius = l.zero_dist;
      wl.constant_attn = l.const_attn;
      wl.linear_attn = l.linear_attn;
      wl.quadratic_attn = l.quad_attn;
      wl.texinfo = l.texinfo;
      wls.push_back(wl);
    }
    return wls;
  };

  // Load existing LUMP_PAKFILE so we can append sp_*.vhv / sp_hdr_*.vhv cleanly
  PakZipArchive pak_zip;
  if (!bsp.lumps[LUMP_PAKFILE].empty()) {
    pak_zip.load_from_memory(bsp.lumps[LUMP_PAKFILE]);
  }
  uint32_t map_flags = 0;
  if (bsp.lumps[LUMP_MAP_FLAGS].size() >= sizeof(uint32_t)) {
    std::memcpy(&map_flags, bsp.lumps[LUMP_MAP_FLAGS].data(), sizeof(uint32_t));
  }
  size_t total_vhv_written = 0;

  // Complete lighting pass (LDR or HDR) with exact attenuation, color-bleeding GI, -extra, Phong & .vhv
  auto solve_lighting_pass = [&](bool hdr_mode,
                                 std::vector<BspFace> &out_faces,
                                 std::vector<ColorRGBExp32> &out_lm,
                                 std::vector<BspLeafAmbientIndex> &out_amb_idx,
                                 std::vector<BspLeafAmbientLighting> &out_amb_lit,
                                 std::vector<BspWorldLight> &out_worldlights) {
    out_faces = faces;
    out_lm.clear();
    out_worldlights = build_worldlights(hdr_mode);

    const float sun_r = hdr_mode ? env_light.hdr_sun_r : env_light.sun_r;
    const float sun_g = hdr_mode ? env_light.hdr_sun_g : env_light.sun_g;
    const float sun_b = hdr_mode ? env_light.hdr_sun_b : env_light.sun_b;
    const float sun_int = hdr_mode ? env_light.hdr_sun_intensity : env_light.sun_intensity;
    const float amb_r = hdr_mode ? env_light.hdr_amb_r : env_light.amb_r;
    const float amb_g = hdr_mode ? env_light.hdr_amb_g : env_light.amb_g;
    const float amb_b = hdr_mode ? env_light.hdr_amb_b : env_light.amb_b;
    const float amb_int = hdr_mode ? env_light.hdr_amb_intensity : env_light.amb_intensity;

    constexpr float kBump0X = 0.81649658f, kBump0Z = 0.57735027f;
    constexpr float kBump1X = -0.40824829f, kBump1Y = 0.70710678f, kBump1Z = 0.57735027f;
    constexpr float kBump2X = -0.40824829f, kBump2Y = -0.70710678f, kBump2Z = 0.57735027f;

    auto eval_basis_point = [&](const Vec3f &pos, const Vec3f &n, const Vec3f &tan_u,
                                const Vec3f &tan_v, int fi, bool compute_bump,
                                uint8_t filter_style, std::array<Vec3f, 4> &out4) {
      Vec3f origin = pos + n * 2.5f;
      Vec3f bvec[4] = {
          n,
          (tan_u * kBump0X + n * kBump0Z).norm(),
          (tan_u * kBump1X + tan_v * kBump1Y + n * kBump1Z).norm(),
          (tan_u * kBump2X + tan_v * kBump2Y + n * kBump2Z).norm(),
      };
      const int n_basis = compute_bump ? 4 : 1;
      for (int k = 0; k < 4; ++k) out4[k] = {0, 0, 0};

      if (filter_style == 0) {
        Vec3f base_c = env_light.valid ? Vec3f{0.04f, 0.04f, 0.05f} : Vec3f{0.16f, 0.16f, 0.18f};
        for (int k = 0; k < n_basis; ++k) out4[k] = base_c;

        if (env_light.valid) {
          float ndotsun = std::max(0.0f, n.dot(env_light.to_sun));
          if (ndotsun > 0.01f) {
            float lit_rays = 0.0f;
            for (const auto &sd : sun_dirs) {
              lit_rays += bvh.transmission(origin, sd, 1.0f, 32768.0f, fi);
            }
            float sun_vis = lit_rays / static_cast<float>(sun_dirs.size());
            float sun_base = std::clamp(sun_int / 255.0f, 0.2f, 2.2f) * 0.90f * sun_vis;
            for (int k = 0; k < n_basis; ++k) {
              float d = std::max(0.0f, bvec[k].dot(env_light.to_sun));
              out4[k].x += sun_r * sun_base * d;
              out4[k].y += sun_g * sun_base * d;
              out4[k].z += sun_b * sun_base * d;
            }
          }

          Vec3f t{}, b{};
          make_basis(n, t, b);
          float sky_hits = 0.0f;
          for (const auto &hd : hemi_dirs) {
            Vec3f wd = (t * hd.x + b * hd.y + n * hd.z).norm();
            sky_hits += bvh.transmission(origin, wd, 1.0f, 1024.0f, fi);
          }
          float ao = sky_hits / static_cast<float>(hemi_dirs.size());
          float amb_s = std::clamp(amb_int / 255.0f, 0.15f, 1.5f) * (0.18f + 0.55f * ao);
          for (int k = 0; k < n_basis; ++k) {
            out4[k].x += amb_r * amb_s;
            out4[k].y += amb_g * amb_s;
            out4[k].z += amb_b * amb_s;
          }
        }
      }

      // Local point, spot & emissive lights with exact Source Engine attenuation & spotlight exponent
      for (const auto &l : lights) {
        if (l.style != filter_style) continue;
        Vec3f d = l.origin - origin;
        float dist2 = d.dot(d);
        if (dist2 > l.max_radius * l.max_radius) continue;
        float dist = std::max(2.0f, std::sqrt(dist2));
        Vec3f ldir = d * (1.0f / dist);
        if (n.dot(ldir) <= 0.01f) continue;
        float spot_f = 1.0f;
        if (l.is_spot) {
          float cos_a = (-ldir.x * l.spot_dir.x - ldir.y * l.spot_dir.y - ldir.z * l.spot_dir.z);
          if (cos_a < l.cos_outer) continue;
          if (cos_a < l.cos_inner) {
            float t = (cos_a - l.cos_outer) / std::max(1e-4f, l.cos_inner - l.cos_outer);
            spot_f = std::pow(std::clamp(t, 0.0f, 1.0f), l.exponent);
          }
        }
        float atten_ratio = eval_light_attenuation(l, dist);
        if (atten_ratio <= 1e-4f) continue;
        float vis = bvh.transmission(origin, ldir, 1.0f, dist - 4.0f, fi);
        if (vis <= 0.01f) continue;
        float lr = hdr_mode ? l.hdr_r : l.r;
        float lg = hdr_mode ? l.hdr_g : l.g;
        float lb = hdr_mode ? l.hdr_b : l.b;
        float li = hdr_mode ? l.hdr_intensity : l.intensity;
        float atten_base = (li / 255.0f) * 1.35f * atten_ratio * spot_f * vis;
        for (int k = 0; k < n_basis; ++k) {
          float ndl = std::max(0.0f, bvec[k].dot(ldir));
          out4[k].x += lr * atten_base * ndl;
          out4[k].y += lg * atten_base * ndl;
          out4[k].z += lb * atten_base * ndl;
        }
      }
    };

    struct StylePage {
      uint8_t style = 0;
      std::array<std::vector<Vec3f>, 4> basis_rgb;
      Vec3f avg{0, 0, 0};
    };
    struct FaceLuxels {
      bool skip = false;
      bool bumped = false;
      int w = 0, h = 0;
      std::vector<StylePage> pages;
    };
    std::vector<FaceLuxels> face_luxels(out_faces.size());

    std::vector<size_t> dyn_light_indices;
    for (size_t li = 0; li < lights.size(); ++li) {
      if (lights[li].style > 0) dyn_light_indices.push_back(li);
    }

    // -extra 2x2 sub-luxel offsets (anti-aliased shadows)
    const int n_sub = extra_samples ? 4 : 1;
    const float sub_du[4] = {0.25f, 0.75f, 0.25f, 0.75f};
    const float sub_dv[4] = {0.25f, 0.25f, 0.75f, 0.75f};

    std::atomic<size_t> next_face{0};
    auto pass1_worker = [&]() {
      while (true) {
        size_t fi = next_face.fetch_add(1);
        if (fi >= out_faces.size()) break;
        const auto &f = out_faces[fi];
        auto &fl = face_luxels[fi];
        if (f.texinfo >= 0 && static_cast<size_t>(f.texinfo) < texinfos.size() &&
            (texinfos[static_cast<size_t>(f.texinfo)].flags & 0x0406) != 0) {
          fl.skip = true;
          continue;
        }
        fl.w = std::clamp(f.lightmapTextureSizeInLuxels[0] + 1, 1, 33);
        fl.h = std::clamp(f.lightmapTextureSizeInLuxels[1] + 1, 1, 33);
        const auto &ti = texinfos[static_cast<size_t>(f.texinfo)];
        fl.bumped = use_bumplight && ((ti.flags & 0x0800) != 0);
        const int nb = fl.bumped ? 4 : 1;

        std::vector<uint8_t> face_styles = {0};
        if (!dyn_light_indices.empty()) {
          Vec3f bmn = face_bmin[fi], bmx = face_bmax[fi];
          for (size_t li : dyn_light_indices) {
            const auto &l = lights[li];
            float r = l.max_radius;
            if (l.origin.x < bmn.x - r || l.origin.x > bmx.x + r ||
                l.origin.y < bmn.y - r || l.origin.y > bmx.y + r ||
                l.origin.z < bmn.z - r || l.origin.z > bmx.z + r) {
              continue;
            }
            if (std::find(face_styles.begin(), face_styles.end(), l.style) == face_styles.end()) {
              face_styles.push_back(l.style);
              if (face_styles.size() >= 4) break;
            }
          }
        }

        const size_t nlux = static_cast<size_t>(fl.w * fl.h);
        fl.pages.resize(face_styles.size());
        for (size_t si = 0; si < face_styles.size(); ++si) {
          fl.pages[si].style = face_styles[si];
          for (int k = 0; k < nb; ++k) fl.pages[si].basis_rgb[k].resize(nlux);
        }

        const Vec3f n = face_normals[fi];
        Vec3f s_ax{ti.textureVecs[0][0], ti.textureVecs[0][1], ti.textureVecs[0][2]};
        Vec3f t_ax{ti.textureVecs[1][0], ti.textureVecs[1][1], ti.textureVecs[1][2]};
        Vec3f tan_u = (s_ax - n * s_ax.dot(n));
        if (tan_u.len() < 1e-4f) {
          Vec3f dummy_b{};
          make_basis(n, tan_u, dummy_b);
        } else {
          tan_u = tan_u.norm();
        }
        Vec3f tan_v = n.cross(tan_u).norm();
        if (tan_v.dot(t_ax) < 0.0f) tan_v = tan_v * -1.0f;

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
        int disp_mi = face_to_disp_mesh[fi];
        bool has_phong = (f.smoothingGroups != 0 && disp_mi < 0 &&
                          !face_smooth_normals[fi].empty() &&
                          face_smooth_normals[fi].size() == face_vert_ids[fi].size());

        std::vector<Vec3f> sum_rgb(face_styles.size(), {0, 0, 0});
        for (int lv = 0; lv < fl.h; ++lv) {
          for (int lu = 0; lu < fl.w; ++lu) {
            size_t lidx = static_cast<size_t>(lv * fl.w + lu);
            for (size_t si = 0; si < face_styles.size(); ++si) {
              std::array<Vec3f, 4> accum{};
              for (int sub = 0; sub < n_sub; ++sub) {
                float off_u = (n_sub == 1) ? 0.5f : sub_du[sub];
                float off_v = (n_sub == 1) ? 0.5f : sub_dv[sub];
                Vec3f pos = fcen;
                Vec3f sample_n = n;
                if (disp_mi >= 0) {
                  const auto &dm = disp_meshes[static_cast<size_t>(disp_mi)];
                  float fu = std::clamp((static_cast<float>(lu) + off_u - 0.5f) / std::max(1.0f, static_cast<float>(fl.w - 1)), 0.0f, 1.0f);
                  float fv = std::clamp((static_cast<float>(lv) + off_v - 0.5f) / std::max(1.0f, static_cast<float>(fl.h - 1)), 0.0f, 1.0f);
                  float gx = fu * static_cast<float>(dm.side - 1);
                  float gy = fv * static_cast<float>(dm.side - 1);
                  int ix = std::clamp(static_cast<int>(gx), 0, dm.side - 2);
                  int iy = std::clamp(static_cast<int>(gy), 0, dm.side - 2);
                  float tx = gx - static_cast<float>(ix);
                  float ty = gy - static_cast<float>(iy);
                  size_t i00 = static_cast<size_t>(iy * dm.side + ix);
                  size_t i10 = i00 + 1;
                  size_t i01 = i00 + static_cast<size_t>(dm.side);
                  size_t i11 = i01 + 1;
                  pos = (dm.pts[i00] * (1.0f - tx) + dm.pts[i10] * tx) * (1.0f - ty) +
                        (dm.pts[i01] * (1.0f - tx) + dm.pts[i11] * tx) * ty;
                  sample_n = ((dm.norms[i00] * (1.0f - tx) + dm.norms[i10] * tx) * (1.0f - ty) +
                              (dm.norms[i01] * (1.0f - tx) + dm.norms[i11] * tx) * ty).norm();
                } else if (has_inv) {
                  double rhs0 = static_cast<double>(f.lightmapTextureMinsInLuxels[0] + lu) + off_u - ti.lightmapVecs[0][3];
                  double rhs1 = static_cast<double>(f.lightmapTextureMinsInLuxels[1] + lv) + off_v - ti.lightmapVecs[1][3];
                  double rhs2 = plane_d;
                  pos.x = std::clamp(static_cast<float>(invM[0][0] * rhs0 + invM[0][1] * rhs1 + invM[0][2] * rhs2), bmn.x, bmx.x);
                  pos.y = std::clamp(static_cast<float>(invM[1][0] * rhs0 + invM[1][1] * rhs1 + invM[1][2] * rhs2), bmn.y, bmx.y);
                  pos.z = std::clamp(static_cast<float>(invM[2][0] * rhs0 + invM[2][1] * rhs1 + invM[2][2] * rhs2), bmn.z, bmx.z);
                  if (has_phong) {
                    Vec3f pn{0, 0, 0};
                    for (size_t vk = 0; vk < face_vert_ids[fi].size(); ++vk) {
                      const auto &vp = verts[face_vert_ids[fi][vk]];
                      Vec3f dv{pos.x - vp.point[0], pos.y - vp.point[1], pos.z - vp.point[2]};
                      float w = 1.0f / (dv.dot(dv) + 4.0f);
                      pn = pn + face_smooth_normals[fi][vk] * w;
                    }
                    if (pn.len() > 1e-4f) sample_n = pn.norm();
                  }
                }
                std::array<Vec3f, 4> c4;
                eval_basis_point(pos, sample_n, tan_u, tan_v, static_cast<int>(fi), fl.bumped,
                                 face_styles[si], c4);
                for (int k = 0; k < nb; ++k) accum[k] = accum[k] + c4[k];
              }
              float inv_sub = 1.0f / static_cast<float>(n_sub);
              for (int k = 0; k < nb; ++k) {
                fl.pages[si].basis_rgb[k][lidx] = accum[k] * inv_sub;
              }
              sum_rgb[si] = sum_rgb[si] + accum[0] * inv_sub;
            }
          }
        }
        for (size_t si = 0; si < face_styles.size(); ++si) {
          fl.pages[si].avg = sum_rgb[si] * (1.0f / static_cast<float>(nlux));
        }
      }
    };
    {
      std::vector<std::thread> threads;
      for (int t = 0; t < num_threads; ++t) threads.emplace_back(pass1_worker);
      for (auto &th : threads) th.join();
    }

    // Multi-Bounce Color-Bleeding Radiosity GI (multiplies bounce energy by hit surface's real BspTexData::reflectivity!)
    for (int b_iter = 0; b_iter < bounce_count; ++b_iter) {
      std::vector<Vec3f> prev_rad(out_faces.size());
      for (size_t fi = 0; fi < out_faces.size(); ++fi) {
        if (!face_luxels[fi].skip && !face_luxels[fi].pages.empty()) {
          // True Valve color-bleeding: outgoing radiosity = incoming irradiance * surface reflectivity!
          prev_rad[fi] = face_luxels[fi].pages[0].avg.mul(face_reflectivity[fi]);
        }
      }
      const float bounce_gain = (b_iter == 0) ? 0.62f : 0.34f;
      next_face.store(0);
      auto bounce_worker = [&]() {
        while (true) {
          size_t fi = next_face.fetch_add(1);
          if (fi >= out_faces.size()) break;
          auto &fl = face_luxels[fi];
          if (fl.skip || fl.pages.empty()) continue;
          Vec3f n = face_normals[fi];
          Vec3f origin = face_centers[fi] + n * 3.0f;
          Vec3f t{}, b{};
          make_basis(n, t, b);
          Vec3f bounce{0, 0, 0};
          for (const auto &hd : hemi_dirs) {
            Vec3f wd = (t * hd.x + b * hd.y + n * hd.z).norm();
            int hf = -1;
            float ht = 0;
            if (bvh.intersect(origin, wd, 2.0f, 768.0f, hf, ht, static_cast<int>(fi)) &&
                hf >= 0 && static_cast<size_t>(hf) < out_faces.size()) {
              if (!face_luxels[static_cast<size_t>(hf)].skip) {
                float w = 1.0f - (ht / 768.0f) * 0.45f;
                bounce = bounce + prev_rad[static_cast<size_t>(hf)] * (bounce_gain * w);
              }
            }
          }
          bounce = bounce * (1.0f / static_cast<float>(hemi_dirs.size()));
          const int nb = fl.bumped ? 4 : 1;
          for (int k = 0; k < nb; ++k) {
            for (auto &c : fl.pages[0].basis_rgb[k]) c = c + bounce;
          }
          fl.pages[0].avg = fl.pages[0].avg + bounce;
        }
      };
      std::vector<std::thread> threads;
      for (int t = 0; t < num_threads; ++t) threads.emplace_back(bounce_worker);
      for (auto &th : threads) th.join();
    }

    // Pack LUMP_LIGHTING (Valve format: reverse-order style averages BEFORE lightofs, then 1 or 4 bump pages)
    const double max_clamp = hdr_mode ? 8.0 : 2.5;
    for (size_t fi = 0; fi < out_faces.size(); ++fi) {
      auto &face = out_faces[fi];
      const auto &fl = face_luxels[fi];
      if (fl.skip || fl.pages.empty()) {
        face.lightofs = -1;
        face.styles[0] = 255; face.styles[1] = 255; face.styles[2] = 255; face.styles[3] = 255;
        continue;
      }
      std::vector<size_t> active_pages = {0};
      for (size_t si = 1; si < fl.pages.size(); ++si) {
        if (fl.pages[si].avg.x + fl.pages[si].avg.y + fl.pages[si].avg.z > 0.005f) {
          active_pages.push_back(si);
        }
      }
      for (int k = 0; k < 4; ++k) {
        face.styles[k] = (static_cast<size_t>(k) < active_pages.size())
                             ? fl.pages[active_pages[static_cast<size_t>(k)]].style
                             : 255;
      }
      for (int k = static_cast<int>(active_pages.size()) - 1; k >= 0; --k) {
        const auto &pg = fl.pages[active_pages[static_cast<size_t>(k)]];
        double floor_c = (k == 0) ? 0.02 : 0.0;
        out_lm.push_back(encode_rgb_exp32(
            std::clamp<double>(pg.avg.x, floor_c, max_clamp),
            std::clamp<double>(pg.avg.y, floor_c, max_clamp),
            std::clamp<double>(pg.avg.z, floor_c, max_clamp)));
      }
      face.lightofs = static_cast<int32_t>(out_lm.size() * sizeof(ColorRGBExp32));
      const int nb = fl.bumped ? 4 : 1;
      for (size_t idx_p = 0; idx_p < active_pages.size(); ++idx_p) {
        const auto &pg = fl.pages[active_pages[idx_p]];
        double floor_c = (idx_p == 0) ? 0.02 : 0.0;
        for (int bk = 0; bk < nb; ++bk) {
          for (const auto &c : pg.basis_rgb[bk]) {
            out_lm.push_back(encode_rgb_exp32(
                std::clamp<double>(c.x, floor_c, max_clamp),
                std::clamp<double>(c.y, floor_c, max_clamp),
                std::clamp<double>(c.z, floor_c, max_clamp)));
          }
        }
      }
    }

    // Compute 6-directional Leaf Ambient Cubes (+ per-static-prop cubes) in parallel
    const Vec3f cube_dirs[6] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
    };
    struct AmbTask {
      Vec3f pos;
      uint8_t qx = 128, qy = 128, qz = 128;
    };
    out_amb_idx.assign(leafs.size(), {0, 0});
    std::vector<AmbTask> amb_tasks;
    for (size_t i = 0; i < leafs.size(); ++i) {
      if (i == 0 || leafs[i].cluster < 0 || amb_tasks.size() >= 65500) continue;
      out_amb_idx[i].firstAmbientSample = static_cast<uint16_t>(amb_tasks.size());
      Vec3f lcen{0.5f * (leafs[i].mins[0] + leafs[i].maxs[0]),
                 0.5f * (leafs[i].mins[1] + leafs[i].maxs[1]),
                 std::min<float>(leafs[i].mins[2] + 64.0f, 0.5f * (leafs[i].mins[2] + leafs[i].maxs[2]))};
      amb_tasks.push_back({lcen, 128, 128, 128});

      float dx = std::max(1.0f, static_cast<float>(leafs[i].maxs[0] - leafs[i].mins[0]));
      float dy = std::max(1.0f, static_cast<float>(leafs[i].maxs[1] - leafs[i].mins[1]));
      float dz = std::max(1.0f, static_cast<float>(leafs[i].maxs[2] - leafs[i].mins[2]));
      for (const auto &pp : leaf_prop_pts[i]) {
        if (amb_tasks.size() >= 65500) break;
        uint8_t qx = static_cast<uint8_t>(std::clamp((pp.x - leafs[i].mins[0]) / dx * 255.0f, 0.0f, 255.0f));
        uint8_t qy = static_cast<uint8_t>(std::clamp((pp.y - leafs[i].mins[1]) / dy * 255.0f, 0.0f, 255.0f));
        uint8_t qz = static_cast<uint8_t>(std::clamp((pp.z - leafs[i].mins[2]) / dz * 255.0f, 0.0f, 255.0f));
        amb_tasks.push_back({pp, qx, qy, qz});
      }
      out_amb_idx[i].ambientSampleCount =
          static_cast<uint16_t>(amb_tasks.size() - out_amb_idx[i].firstAmbientSample);
    }

    out_amb_lit.resize(amb_tasks.size());
    std::atomic<size_t> next_amb{0};
    auto amb_worker = [&]() {
      while (true) {
        size_t idx = next_amb.fetch_add(1);
        if (idx >= amb_tasks.size()) break;
        const auto &tk = amb_tasks[idx];
        BspLeafAmbientLighting sample{};
        sample.x = tk.qx;
        sample.y = tk.qy;
        sample.z = tk.qz;
        for (int d = 0; d < 6; ++d) {
          std::array<Vec3f, 4> c4;
          Vec3f tu{}, tv{};
          make_basis(cube_dirs[d], tu, tv);
          eval_basis_point(tk.pos, cube_dirs[d], tu, tv, -1, false, 0, c4);
          sample.cube[d] = encode_rgb_exp32(
              std::clamp<double>(c4[0].x, 0.05, hdr_mode ? 4.0 : 1.8),
              std::clamp<double>(c4[0].y, 0.05, hdr_mode ? 4.0 : 1.8),
              std::clamp<double>(c4[0].z, 0.05, hdr_mode ? 4.0 : 1.8));
        }
        out_amb_lit[idx] = sample;
      }
    };
    {
      std::vector<std::thread> threads;
      for (int t = 0; t < num_threads; ++t) threads.emplace_back(amb_worker);
      for (auto &th : threads) th.join();
    }

    // ==================== Phase C3: Real Per-Vertex Static Prop .vhv Lighting ====================
    if (static_prop_lighting && !parsed_props.empty()) {
      std::vector<std::vector<uint8_t>> vhv_blobs(parsed_props.size());
      std::atomic<size_t> next_prop{0};
      auto vhv_worker = [&]() {
        while (true) {
          size_t pi = next_prop.fetch_add(1);
          if (pi >= parsed_props.size()) break;
          const auto &psp = parsed_props[pi];
          if ((psp.flags & 0x04) != 0) continue;  // STATIC_PROP_NO_PER_VERTEX_LIGHTING
          auto it = mdl_cache.find(psp.model);
          if (it == mdl_cache.end() || it->second.vhv_meshes.empty() || it->second.vertices.empty()) continue;
          const MdlModel &mdl = it->second;

          Mat3f rot = Mat3f::from_angles(psp.angles[0], psp.angles[1], psp.angles[2]);
          int ignore_self = -2 - static_cast<int>(pi);

          // Evaluate lighting once per unique .vvd vertex of this prop
          std::vector<Vec3f> vert_rgb(mdl.vertices.size());
          for (size_t vi = 0; vi < mdl.vertices.size(); ++vi) {
            Vec3f lp{static_cast<float>(mdl.vertices[vi].pos.x),
                     static_cast<float>(mdl.vertices[vi].pos.y),
                     static_cast<float>(mdl.vertices[vi].pos.z)};
            Vec3f ln{static_cast<float>(mdl.vertices[vi].normal.x),
                     static_cast<float>(mdl.vertices[vi].normal.y),
                     static_cast<float>(mdl.vertices[vi].normal.z)};
            Vec3f wp = rot.mul_vec(lp) + psp.origin;
            Vec3f wn = rot.mul_vec(ln).norm();
            Vec3f tu{}, tv{};
            make_basis(wn, tu, tv);
            std::array<Vec3f, 4> c4;
            eval_basis_point(wp, wn, tu, tv, ignore_self, false, 0, c4);
            // Add subtle bounce illumination from nearest world face along normal
            int hf = -1;
            float ht = 0;
            if (bvh.intersect(wp + wn * 2.0f, wn, 2.0f, 384.0f, hf, ht, ignore_self) &&
                hf >= 0 && static_cast<size_t>(hf) < out_faces.size() &&
                !face_luxels[static_cast<size_t>(hf)].skip && !face_luxels[static_cast<size_t>(hf)].pages.empty()) {
              Vec3f rad = face_luxels[static_cast<size_t>(hf)].pages[0].avg.mul(face_reflectivity[static_cast<size_t>(hf)]);
              c4[0] = c4[0] + rad * (0.28f * (1.0f - ht / 384.0f * 0.5f));
            }
            vert_rgb[vi] = c4[0];
          }

          int32_t total_verts = 0;
          for (const auto &vm : mdl.vhv_meshes) total_verts += static_cast<int32_t>(vm.vert_indices.size());
          if (total_verts <= 0) continue;

          size_t header_end = sizeof(VhvFileHeader) + mdl.vhv_meshes.size() * sizeof(VhvMeshHeader);
          size_t data_start = (header_end + 511u) & ~511u;
          size_t total_sz = (data_start + static_cast<size_t>(total_verts) * 4u + 511u) & ~511u;
          std::vector<uint8_t> blob(total_sz, 0);

          VhvFileHeader fh{};
          fh.version = 2;
          fh.checksum = mdl.checksum;
          fh.vertexFlags = 4;  // VERTEX_COLOR
          fh.vertexSize = 4;
          fh.numVertexes = total_verts;
          fh.numMeshes = static_cast<int32_t>(mdl.vhv_meshes.size());
          std::memcpy(blob.data(), &fh, sizeof(fh));

          size_t cur_off = data_start;
          for (size_t mi = 0; mi < mdl.vhv_meshes.size(); ++mi) {
            const auto &vm = mdl.vhv_meshes[mi];
            VhvMeshHeader mh{};
            mh.lod = vm.lod;
            mh.numVertexes = static_cast<int32_t>(vm.vert_indices.size());
            mh.offset = static_cast<int32_t>(cur_off);
            std::memcpy(blob.data() + sizeof(VhvFileHeader) + mi * sizeof(VhvMeshHeader), &mh, sizeof(mh));

            for (uint32_t vi : vm.vert_indices) {
              Vec3f rgb = (vi < vert_rgb.size()) ? vert_rgb[vi] : Vec3f{0.3f, 0.3f, 0.3f};
              // Valve D3D9 Color32 vertex color layout: BGRA (sRGB gamma encoded)
              blob[cur_off + 0] = linear_to_srgb_u8(rgb.z);
              blob[cur_off + 1] = linear_to_srgb_u8(rgb.y);
              blob[cur_off + 2] = linear_to_srgb_u8(rgb.x);
              blob[cur_off + 3] = 255;
              cur_off += 4;
            }
          }
          vhv_blobs[pi] = std::move(blob);
        }
      };
      std::vector<std::thread> threads;
      for (int t = 0; t < num_threads; ++t) threads.emplace_back(vhv_worker);
      for (auto &th : threads) th.join();

      size_t pass_vhv = 0;
      for (size_t pi = 0; pi < vhv_blobs.size(); ++pi) {
        if (!vhv_blobs[pi].empty()) {
          std::string fname = (hdr_mode ? "sp_hdr_" : "sp_") + std::to_string(pi) + ".vhv";
          pak_zip.put_stored_file(fname, std::move(vhv_blobs[pi]));
          ++pass_vhv;
        }
      }
      if (pass_vhv > 0) {
        map_flags |= hdr_mode ? LVLFLAGS_BAKED_STATIC_PROP_LIGHTING_HDR
                              : LVLFLAGS_BAKED_STATIC_PROP_LIGHTING_NONHDR;
        total_vhv_written += pass_vhv;
      }
    }
  };

  size_t reported_luxels = 0;
  size_t reported_amb = 0;
  size_t reported_wls = 0;
  if (write_ldr) {
    std::vector<BspFace> ldr_faces;
    std::vector<ColorRGBExp32> ldr_lm;
    std::vector<BspLeafAmbientIndex> ldr_ai;
    std::vector<BspLeafAmbientLighting> ldr_al;
    std::vector<BspWorldLight> ldr_wl;
    solve_lighting_pass(false, ldr_faces, ldr_lm, ldr_ai, ldr_al, ldr_wl);
    reported_luxels = ldr_lm.size();
    reported_amb = ldr_al.size();
    reported_wls = ldr_wl.size();
    bsp.set_lump_vec(LUMP_FACES, ldr_faces);
    bsp.set_lump_vec(LUMP_LIGHTING, ldr_lm);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX, ldr_ai);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING, ldr_al);
    bsp.set_lump_vec(LUMP_WORLDLIGHTS, ldr_wl);
  }
  if (write_hdr) {
    std::vector<BspFace> hdr_faces;
    std::vector<ColorRGBExp32> hdr_lm;
    std::vector<BspLeafAmbientIndex> hdr_ai;
    std::vector<BspLeafAmbientLighting> hdr_al;
    std::vector<BspWorldLight> hdr_wl;
    solve_lighting_pass(true, hdr_faces, hdr_lm, hdr_ai, hdr_al, hdr_wl);
    if (reported_luxels == 0) {
      reported_luxels = hdr_lm.size();
      reported_amb = hdr_al.size();
      reported_wls = hdr_wl.size();
    }
    bsp.set_lump_vec(LUMP_FACES_HDR, hdr_faces);
    bsp.set_lump_vec(LUMP_LIGHTING_HDR, hdr_lm);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX_HDR, hdr_ai);
    bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING_HDR, hdr_al);
    bsp.set_lump_vec(LUMP_WORLDLIGHTS_HDR, hdr_wl);
  } else {
    bsp.lumps[LUMP_FACES_HDR].clear();
    bsp.lumps[LUMP_LIGHTING_HDR].clear();
    bsp.lumps[LUMP_LEAF_AMBIENT_INDEX_HDR].clear();
    bsp.lumps[LUMP_LEAF_AMBIENT_LIGHTING_HDR].clear();
    bsp.lumps[LUMP_WORLDLIGHTS_HDR].clear();
  }

  if (total_vhv_written > 0) {
    bsp.lumps[LUMP_PAKFILE] = pak_zip.serialize();
    bsp.lumps[LUMP_MAP_FLAGS].resize(sizeof(uint32_t));
    std::memcpy(bsp.lumps[LUMP_MAP_FLAGS].data(), &map_flags, sizeof(uint32_t));
    std::cout << "Packed " << total_vhv_written << " per-vertex static prop .vhv file(s) into LUMP_PAKFILE "
              << "(MAP_FLAGS=0x" << std::hex << map_flags << std::dec << ")\n";
  }

  if (!bsp.save(p.string(), &err)) {
    std::cerr << "Error writing BSP: " << err << "\n";
    return 1;
  }

  auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "Lit " << faces.size() << " face(s) using " << lights.size() << " local light(s)"
            << (env_light.valid ? " + light_environment" : "")
            << (use_bumplight ? " [4-basis RNM]" : " [1-basis]")
            << " (" << reported_luxels << " samples, " << reported_amb << " leaf ambient cubes, "
            << reported_wls << " worldlights)\n";
  std::cout << "Writing " << p.string() << "\n";
  std::cout << elapsed << " seconds elapsed\n";
  return 0;
}
