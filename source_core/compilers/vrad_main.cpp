#include "source_core/bsp.hpp"
#include "source_core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <vector>

using namespace source_core;

namespace {

struct PointLight {
  Vec3 origin;
  double r = 255, g = 255, b = 255, intensity = 200;
};

struct EnvLight {
  bool valid = false;
  Vec3 to_sun{0.3, 0.3, 0.9};
  double sun_r = 255, sun_g = 245, sun_b = 230, sun_intensity = 300;
  double amb_r = 140, amb_g = 165, amb_b = 200, amb_intensity = 150;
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
  Vec3 orig{};
  double r = 255, g = 255, b = 255, intensity = 200;
  double ar = 140, ag = 165, ab = 200, aintensity = 150;
  double pitch = -60.0, yaw = 220.0;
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
      pitch = -60.0; yaw = 220.0;
      has_pitch = false;
    } else if (line == "}") {
      if (in_ent) {
        if (cls == "light_environment") {
          env_light.valid = true;
          env_light.sun_r = r;
          env_light.sun_g = g;
          env_light.sun_b = b;
          env_light.sun_intensity = intensity;
          env_light.amb_r = ar;
          env_light.amb_g = ag;
          env_light.amb_b = ab;
          env_light.amb_intensity = aintensity;
          constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
          double pr = pitch * kDegToRad;
          double yr = yaw * kDegToRad;
          // Source light_environment angles point FROM sun TO ground, so negate for to_sun!
          Vec3 dir{-std::cos(pr) * std::cos(yr), -std::cos(pr) * std::sin(yr), -std::sin(pr)};
          if (dir.z < 0.05) dir.z = std::abs(dir.z) + 0.25;
          double len = std::max(1e-6, dir.length());
          env_light.to_sun = dir / len;
        } else if (cls == "light" || cls == "light_spot") {
          lights.push_back({orig, r, g, b, intensity});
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
      else if (k == "origin") {
        std::istringstream vs(v);
        vs >> orig.x >> orig.y >> orig.z;
      } else if (k == "_light") {
        std::istringstream vs(v);
        vs >> r >> g >> b >> intensity;
      } else if (k == "_ambient") {
        std::istringstream vs(v);
        vs >> ar >> ag >> ab >> aintensity;
      } else if (k == "pitch") {
        std::istringstream vs(v);
        if (vs >> pitch) has_pitch = true;
      } else if (k == "angles") {
        double ap = 0, ay = 0, aroll = 0;
        std::istringstream vs(v);
        if (vs >> ap >> ay >> aroll) {
          yaw = ay;
          if (!has_pitch) pitch = ap;
        }
      }
    }
  }
}

}  // namespace

int main(int argc, char **argv) {
  std::string bsp_path;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (!arg.empty() && arg[0] != '-') {
      bsp_path = arg;
    }
  }
  if (bsp_path.empty()) {
    std::cerr << "Usage: vrad [options] <map.bsp>\n";
    return 1;
  }

  std::filesystem::path p(bsp_path);
  if (p.extension() != ".bsp") p.replace_extension(".bsp");

  std::cout << "Valve Software - vrad (Hammer++ Linux Native)\n";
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

  std::vector<ColorRGBExp32> lightmap_data;

  for (auto &face : faces) {
    if (face.texinfo >= 0 && static_cast<size_t>(face.texinfo) < texinfos.size() &&
        (texinfos[face.texinfo].flags & 0x0406) != 0) {
      face.lightofs = -1;
      continue;
    }
    int w = face.lightmapTextureSizeInLuxels[0] + 1;
    int h = face.lightmapTextureSizeInLuxels[1] + 1;

    // Face center & normal
    Vec3 center{};
    int vcount = 0;
    for (int i = 0; i < face.numedges; ++i) {
      int32_t se = surfedges[face.firstedge + i];
      uint16_t vi = (se >= 0) ? edges[se].v[0] : edges[-se].v[1];
      if (vi < verts.size()) {
        center += {verts[vi].point[0], verts[vi].point[1], verts[vi].point[2]};
        ++vcount;
      }
    }
    if (vcount > 0) center = center / static_cast<double>(vcount);
    Vec3 n{0, 0, 1};
    if (face.planenum < planes.size()) {
      n = {planes[face.planenum].normal[0], planes[face.planenum].normal[1],
           planes[face.planenum].normal[2]};
    }

    // Directional sunlight + hemisphere sky ambient from light_environment
    double lr = 0.28, lg = 0.29, lb = 0.32;
    if (env_light.valid) {
      double hemi = 0.55 + 0.45 * std::clamp(n.z, -0.5, 1.0);
      double amb_scale = std::clamp(env_light.amb_intensity / 255.0, 0.15, 1.5) * 0.65 * hemi;
      double ndotsun = std::max(0.0, n.dot(env_light.to_sun));
      double sun_scale = std::clamp(env_light.sun_intensity / 255.0, 0.2, 2.0) * 0.85 * ndotsun;
      lr = (env_light.amb_r / 255.0) * amb_scale + (env_light.sun_r / 255.0) * sun_scale;
      lg = (env_light.amb_g / 255.0) * amb_scale + (env_light.sun_g / 255.0) * sun_scale;
      lb = (env_light.amb_b / 255.0) * amb_scale + (env_light.sun_b / 255.0) * sun_scale;
    }

    // Local point & spot lights
    for (const auto &l : lights) {
      Vec3 d = l.origin - center;
      double dist2 = d.x * d.x + d.y * d.y + d.z * d.z;
      if (dist2 > 900.0 * 900.0) continue;
      double dist = std::max(1.0, std::sqrt(dist2));
      double ndotl = std::max(0.15, n.dot(d / dist));
      double atten = (l.intensity / 255.0) * (12000.0 / (dist2 + 1600.0)) * ndotl;
      lr += (l.r / 255.0) * atten;
      lg += (l.g / 255.0) * atten;
      lb += (l.b / 255.0) * atten;
    }

    lr = std::clamp(lr, 0.08, 1.8);
    lg = std::clamp(lg, 0.08, 1.8);
    lb = std::clamp(lb, 0.08, 1.8);

    ColorRGBExp32 sample = encode_rgb_exp32(lr, lg, lb);
    // Source Engine lightmap format stores 1 average ColorRGBExp32 immediately BEFORE lightofs!
    lightmap_data.push_back(sample);
    face.lightofs = static_cast<int32_t>(lightmap_data.size() * sizeof(ColorRGBExp32));
    for (int t = 0; t < w * h; ++t) {
      lightmap_data.push_back(sample);
    }
  }

  bsp.set_lump_vec(LUMP_FACES, faces);
  bsp.set_lump_vec(LUMP_FACES_HDR, faces);
  bsp.set_lump_vec(LUMP_LIGHTING, lightmap_data);
  bsp.set_lump_vec(LUMP_LIGHTING_HDR, lightmap_data);

  if (!bsp.save(p.string(), &err)) {
    std::cerr << "Error writing BSP: " << err << "\n";
    return 1;
  }

  std::cout << "Lit " << faces.size() << " face(s) using " << lights.size() << " light(s) ("
            << lightmap_data.size() << " luxels) -> " << p.string() << "\n";
  return 0;
}
