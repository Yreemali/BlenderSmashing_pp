#include "render/gl_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>

using namespace source_core;

namespace hammer {

namespace {

std::string lower_str(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::replace(s.begin(), s.end(), '\\', '/');
  return s;
}

const char *kMeshVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aCol;
uniform mat4 uMVP;
out vec3 vPos;
out vec3 vNorm;
out vec2 vUV;
out vec4 vCol;
void main() {
  vPos = aPos;
  vNorm = aNorm;
  vUV = aUV;
  vCol = aCol;
  gl_Position = uMVP * vec4(aPos, 1.0);
}
)GLSL";

const char *kMeshFS = R"GLSL(
#version 330 core
in vec3 vPos;
in vec3 vNorm;
in vec2 vUV;
in vec4 vCol;
uniform sampler2D uTex;
uniform int uMode; // 0=TexturedShaded, 1=TexturedLit, 2=Flat, 3=Wire
uniform vec3 uSunDir;
uniform vec3 uSunCol;
uniform vec3 uAmbCol;
uniform int uNumLights;
uniform vec4 uLightPosRad[24];
uniform vec4 uLightColInt[24];
out vec4 FragColor;
void main() {
  vec3 N = normalize(vNorm);
  vec4 tex = (uMode == 2) ? vec4(0.75, 0.78, 0.82, 1.0) : texture(uTex, vUV);
  float ndl = max(dot(N, normalize(uSunDir)), 0.0);
  vec3 lit = uAmbCol + uSunCol * (0.35 + 0.65 * ndl);
  if (uMode == 1) {
    lit = uAmbCol * 0.55 + uSunCol * (0.75 * ndl);
    for (int i = 0; i < uNumLights; ++i) {
      vec3 d = uLightPosRad[i].xyz - vPos;
      float dist2 = dot(d, d);
      float rad = uLightPosRad[i].w;
      if (dist2 < rad * rad) {
        float dist = max(4.0, sqrt(dist2));
        float lndl = max(dot(N, d / dist), 0.0);
        float att = (1.0 - dist / rad);
        lit += uLightColInt[i].rgb * (uLightColInt[i].w * att * att * lndl * 1.4);
      }
    }
  }
  vec3 rgb = tex.rgb * vCol.rgb * lit;
  // Selection tint encoded via alpha < 0.0 or > 1.5 -> vCol.a == 2.0 marks selected
  if (vCol.a > 1.5) {
    rgb = mix(rgb, vec3(1.0, 0.25, 0.18), 0.35);
    FragColor = vec4(rgb, 1.0);
  } else {
    FragColor = vec4(rgb, tex.a * vCol.a);
  }
}
)GLSL";

const char *kLineVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 aCol;
uniform mat4 uMVP;
out vec4 vCol;
void main() {
  vCol = aCol;
  gl_Position = uMVP * vec4(aPos, 1.0);
}
)GLSL";

const char *kLineFS = R"GLSL(
#version 330 core
in vec4 vCol;
out vec4 FragColor;
void main() {
  FragColor = vCol;
}
)GLSL";

GLuint compile_program(QOpenGLFunctions_3_3_Core *gl, const char *vs_src, const char *fs_src) {
  auto compile = [&](GLenum type, const char *src) -> GLuint {
    GLuint s = gl->glCreateShader(type);
    gl->glShaderSource(s, 1, &src, nullptr);
    gl->glCompileShader(s);
    GLint ok = 0;
    gl->glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      char log[512];
      gl->glGetShaderInfoLog(s, sizeof(log), nullptr, log);
      std::cerr << "GLSL compile error: " << log << "\n";
    }
    return s;
  };
  GLuint vs = compile(GL_VERTEX_SHADER, vs_src);
  GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src);
  GLuint p = gl->glCreateProgram();
  gl->glAttachShader(p, vs);
  gl->glAttachShader(p, fs);
  gl->glLinkProgram(p);
  gl->glDeleteShader(vs);
  gl->glDeleteShader(fs);
  return p;
}

void push_box_mesh(std::vector<GlVertex> &verts, const BBox &bb, float r, float g, float b, float a) {
  const float x0 = static_cast<float>(bb.mins.x), y0 = static_cast<float>(bb.mins.y), z0 = static_cast<float>(bb.mins.z);
  const float x1 = static_cast<float>(bb.maxs.x), y1 = static_cast<float>(bb.maxs.y), z1 = static_cast<float>(bb.maxs.z);
  auto quad = [&](float ax, float ay, float az, float bx, float by, float bz,
                  float cx, float cy, float cz, float dx, float dy, float dz,
                  float nx, float ny, float nz) {
    verts.push_back({ax, ay, az, nx, ny, nz, 0, 0, r, g, b, a});
    verts.push_back({bx, by, bz, nx, ny, nz, 1, 0, r, g, b, a});
    verts.push_back({cx, cy, cz, nx, ny, nz, 1, 1, r, g, b, a});
    verts.push_back({ax, ay, az, nx, ny, nz, 0, 0, r, g, b, a});
    verts.push_back({cx, cy, cz, nx, ny, nz, 1, 1, r, g, b, a});
    verts.push_back({dx, dy, dz, nx, ny, nz, 0, 1, r, g, b, a});
  };
  quad(x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1, 0, 0, 1);
  quad(x0, y1, z0, x1, y1, z0, x1, y0, z0, x0, y0, z0, 0, 0, -1);
  quad(x0, y0, z0, x1, y0, z0, x1, y0, z1, x0, y0, z1, 0, -1, 0);
  quad(x1, y1, z0, x0, y1, z0, x0, y1, z1, x1, y1, z1, 0, 1, 0);
  quad(x0, y1, z0, x0, y0, z0, x0, y0, z1, x0, y1, z1, -1, 0, 0);
  quad(x1, y0, z0, x1, y1, z0, x1, y1, z1, x1, y0, z1, 1, 0, 0);
}

void push_box_wire(std::vector<GlVertex> &lines, const BBox &bb, float r, float g, float b, float a) {
  const float x0 = static_cast<float>(bb.mins.x), y0 = static_cast<float>(bb.mins.y), z0 = static_cast<float>(bb.mins.z);
  const float x1 = static_cast<float>(bb.maxs.x), y1 = static_cast<float>(bb.maxs.y), z1 = static_cast<float>(bb.maxs.z);
  auto seg = [&](float ax, float ay, float az, float bx, float by, float bz) {
    lines.push_back({ax, ay, az, 0, 0, 1, 0, 0, r, g, b, a});
    lines.push_back({bx, by, bz, 0, 0, 1, 0, 0, r, g, b, a});
  };
  seg(x0, y0, z0, x1, y0, z0); seg(x1, y0, z0, x1, y1, z0); seg(x1, y1, z0, x0, y1, z0); seg(x0, y1, z0, x0, y0, z0);
  seg(x0, y0, z1, x1, y0, z1); seg(x1, y0, z1, x1, y1, z1); seg(x1, y1, z1, x0, y1, z1); seg(x0, y1, z1, x0, y0, z1);
  seg(x0, y0, z0, x0, y0, z1); seg(x1, y0, z0, x1, y0, z1); seg(x1, y1, z0, x1, y1, z1); seg(x0, y1, z0, x0, y1, z1);
}

void setup_vao(QOpenGLFunctions_3_3_Core *gl, GLuint vao, GLuint vbo) {
  gl->glBindVertexArray(vao);
  gl->glBindBuffer(GL_ARRAY_BUFFER, vbo);
  gl->glEnableVertexAttribArray(0);
  gl->glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlVertex), reinterpret_cast<void *>(0));
  gl->glEnableVertexAttribArray(1);
  gl->glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GlVertex), reinterpret_cast<void *>(12));
  gl->glEnableVertexAttribArray(2);
  gl->glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GlVertex), reinterpret_cast<void *>(24));
  gl->glEnableVertexAttribArray(3);
  gl->glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(GlVertex), reinterpret_cast<void *>(32));
  gl->glBindVertexArray(0);
}

}  // namespace

GlSceneRenderer::~GlSceneRenderer() {
  shutdown();
}

bool GlSceneRenderer::initialize(QOpenGLFunctions_3_3_Core *gl) {
  gl_ = gl;
  mesh_prog_ = compile_program(gl_, kMeshVS, kMeshFS);
  line_prog_ = compile_program(gl_, kLineVS, kLineFS);

  gl_->glGenVertexArrays(1, &mesh_vao_);
  gl_->glGenBuffers(1, &mesh_vbo_);
  setup_vao(gl_, mesh_vao_, mesh_vbo_);

  gl_->glGenVertexArrays(1, &wire_vao_);
  gl_->glGenBuffers(1, &wire_vbo_);
  setup_vao(gl_, wire_vao_, wire_vbo_);

  gl_->glGenVertexArrays(1, &io_vao_);
  gl_->glGenBuffers(1, &io_vbo_);
  setup_vao(gl_, io_vao_, io_vbo_);

  gl_->glGenVertexArrays(1, &grid_vao_);
  gl_->glGenBuffers(1, &grid_vbo_);
  setup_vao(gl_, grid_vao_, grid_vbo_);
  return true;
}

void GlSceneRenderer::shutdown() {
  if (!gl_) return;
  for (auto &[k, t] : tex_cache_) {
    if (t.id) gl_->glDeleteTextures(1, &t.id);
  }
  tex_cache_.clear();
  if (mesh_vbo_) gl_->glDeleteBuffers(1, &mesh_vbo_);
  if (mesh_vao_) gl_->glDeleteVertexArrays(1, &mesh_vao_);
  if (wire_vbo_) gl_->glDeleteBuffers(1, &wire_vbo_);
  if (wire_vao_) gl_->glDeleteVertexArrays(1, &wire_vao_);
  if (io_vbo_) gl_->glDeleteBuffers(1, &io_vbo_);
  if (io_vao_) gl_->glDeleteVertexArrays(1, &io_vao_);
  if (grid_vbo_) gl_->glDeleteBuffers(1, &grid_vbo_);
  if (grid_vao_) gl_->glDeleteVertexArrays(1, &grid_vao_);
  if (mesh_prog_) gl_->glDeleteProgram(mesh_prog_);
  if (line_prog_) gl_->glDeleteProgram(line_prog_);
  gl_ = nullptr;
}

GLuint GlSceneRenderer::upload_rgba_texture(const uint8_t *rgba, int w, int h) {
  GLuint tex = 0;
  gl_->glGenTextures(1, &tex);
  gl_->glBindTexture(GL_TEXTURE_2D, tex);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  gl_->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  gl_->glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

GlSceneRenderer::TexEntry &GlSceneRenderer::resolve_texture(const MapDocument &doc,
                                                            const std::string &material) {
  std::string key = lower_str(material);
  auto it = tex_cache_.find(key);
  if (it != tex_cache_.end()) return it->second;

  TexEntry te{};
  // Tool brush & special colors matching Hammer++ standards (playerclip red, skybox cyan, etc.)
  auto make_procedural = [&](uint8_t r1, uint8_t g1, uint8_t b1, uint8_t a1,
                             uint8_t r2, uint8_t g2, uint8_t b2, uint8_t a2, bool trans) {
    constexpr int W = 64, H = 64;
    std::vector<uint8_t> buf(W * H * 4);
    for (int y = 0; y < H; ++y) {
      for (int x = 0; x < W; ++x) {
        bool border = (x < 2 || y < 2 || x >= W - 2 || y >= H - 2);
        bool chk = (((x / 16) + (y / 16)) & 1) == 0;
        size_t i = static_cast<size_t>((y * W + x) * 4);
        if (border) {
          buf[i] = static_cast<uint8_t>(std::min(255, r1 + 35));
          buf[i + 1] = static_cast<uint8_t>(std::min(255, g1 + 35));
          buf[i + 2] = static_cast<uint8_t>(std::min(255, b1 + 35));
          buf[i + 3] = a1;
        } else if (chk) {
          buf[i] = r1; buf[i + 1] = g1; buf[i + 2] = b1; buf[i + 3] = a1;
        } else {
          buf[i] = r2; buf[i + 1] = g2; buf[i + 2] = b2; buf[i + 3] = a2;
        }
      }
    }
    te.width = W;
    te.height = H;
    te.translucent = trans;
    if (gl_) te.id = upload_rgba_texture(buf.data(), W, H);
    te.thumb = QImage(buf.data(), W, H, QImage::Format_RGBA8888).copy();
  };

  if (key == "__entity_white__") {
    make_procedural(255, 255, 255, 255, 245, 245, 245, 255, false);
  } else if (key.find("playerclip") != std::string::npos || key.find("player_climb") != std::string::npos) {
    make_procedural(210, 45, 55, 130, 175, 32, 42, 130, true);
  } else if (key.find("toolsclip") != std::string::npos || key.find("npcclip") != std::string::npos) {
    make_procedural(225, 65, 65, 120, 190, 45, 45, 120, true);
  } else if (key.find("toolsskybox") != std::string::npos) {
    make_procedural(95, 165, 235, 255, 80, 148, 220, 255, false);
  } else if (key.find("toolsnodraw") != std::string::npos) {
    make_procedural(220, 190, 55, 255, 195, 165, 42, 255, false);
  } else if (key.find("toolstrigger") != std::string::npos) {
    make_procedural(235, 130, 35, 120, 205, 108, 25, 120, true);
  } else if (key.find("toolshint") != std::string::npos) {
    make_procedural(60, 215, 95, 115, 45, 185, 78, 115, true);
  } else if (key.find("toolsskip") != std::string::npos) {
    make_procedural(180, 215, 70, 75, 155, 185, 58, 75, true);
  } else if (key.find("water") != std::string::npos) {
    make_procedural(45, 120, 185, 175, 35, 102, 165, 175, true);
  } else {
    // Try real Source VMT + VTF from mounted VPK/game directories!
    VmtMaterial vmt;
    VtfImage vtf;
    bool loaded = false;
    if (doc.assets.load_vmt(key, vmt)) {
      std::string bt = !vmt.basetexture.empty() ? vmt.basetexture : vmt.tooltexture;
      if (!bt.empty() && doc.assets.load_vtf(bt, vtf) && vtf.width > 0 && vtf.height > 0 &&
          vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
        te.width = static_cast<int>(vtf.width);
        te.height = static_cast<int>(vtf.height);
        te.translucent = vmt.translucent;
        if (gl_) te.id = upload_rgba_texture(vtf.rgba.data(), te.width, te.height);
        te.thumb = QImage(vtf.rgba.data(), te.width, te.height, QImage::Format_RGBA8888)
                       .scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                       .copy();
        loaded = true;
      }
    }
    if (!loaded && doc.assets.load_vtf(key, vtf) && vtf.width > 0 && vtf.height > 0 &&
        vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
      te.width = static_cast<int>(vtf.width);
      te.height = static_cast<int>(vtf.height);
      if (gl_) te.id = upload_rgba_texture(vtf.rgba.data(), te.width, te.height);
      te.thumb = QImage(vtf.rgba.data(), te.width, te.height, QImage::Format_RGBA8888)
                     .scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .copy();
      loaded = true;
    }
    if (!loaded) {
      // Deterministic muted palette based on material name hash (much cleaner than blinding pink!)
      uint32_t h = 2166136261u;
      for (char ch : key) h = (h ^ static_cast<uint8_t>(ch)) * 16777619u;
      uint8_t r = static_cast<uint8_t>(95 + (h & 0x5F));
      uint8_t g = static_cast<uint8_t>(95 + ((h >> 8) & 0x5F));
      uint8_t b = static_cast<uint8_t>(95 + ((h >> 16) & 0x5F));
      make_procedural(r, g, b, 255,
                      static_cast<uint8_t>(r * 0.88f),
                      static_cast<uint8_t>(g * 0.88f),
                      static_cast<uint8_t>(b * 0.88f), 255, false);
    }
  }
  auto [ins, _] = tex_cache_.emplace(std::move(key), std::move(te));
  return ins->second;
}

QImage GlSceneRenderer::get_material_thumbnail(const MapDocument &doc, const std::string &material) {
  return resolve_texture(doc, material).thumb;
}

void GlSceneRenderer::sync_document(const MapDocument &doc) {
  if (!gl_) return;
  if (synced_geom_rev_ == doc.geometry_revision && synced_sel_rev_ == doc.selection_revision) return;
  synced_geom_rev_ = doc.geometry_revision;
  synced_sel_rev_ = doc.selection_revision;

  std::unordered_map<std::string, std::vector<GlVertex>> by_mat;
  std::vector<GlVertex> wire_verts;
  std::vector<GlVertex> io_verts;

  // 1. Brush solids + Displacements
  for (const auto &s : doc.solids) {
    if (!doc.is_solid_visible(s)) continue;
    float sel_a = s.selected ? 2.0f : 1.0f;
    for (size_t fi = 0; fi < s.brush.sides.size(); ++fi) {
      const auto &sd = s.brush.sides[fi];
      if (sd.winding.size() < 3) continue;
      std::string mkey = lower_str(sd.material);
      auto &te = resolve_texture(doc, mkey);
      auto &dst = by_mat[mkey];

      auto dit = s.disps.find(fi);
      if (dit != s.disps.end() && sd.winding.size() == 4) {
        // Render real curved displacement surface!
        std::array<Vec3, 4> quad = {sd.winding.pts[0], sd.winding.pts[1],
                                    sd.winding.pts[2], sd.winding.pts[3]};
        auto grid = dit->second.build_vertices(quad, sd.plane.normal);
        int side = dit->second.side_verts();
        if (static_cast<int>(grid.size()) == side * side) {
          for (int r = 0; r + 1 < side; ++r) {
            for (int c = 0; c + 1 < side; ++c) {
              const Vec3 &p00 = grid[static_cast<size_t>(r * side + c)];
              const Vec3 &p10 = grid[static_cast<size_t>(r * side + c + 1)];
              const Vec3 &p11 = grid[static_cast<size_t>((r + 1) * side + c + 1)];
              const Vec3 &p01 = grid[static_cast<size_t>((r + 1) * side + c)];
              Vec3 n = (p10 - p00).cross(p11 - p00).normalized();
              if (n.dot(sd.plane.normal) < 0.0) n = n * -1.0;
              auto emit_v = [&](const Vec3 &pt) {
                Vec2 uv = sd.uv.compute_uv(pt, te.width, te.height);
                dst.push_back({static_cast<float>(pt.x), static_cast<float>(pt.y), static_cast<float>(pt.z),
                               static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z),
                               static_cast<float>(uv.x), static_cast<float>(uv.y), 1, 1, 1, sel_a});
              };
              emit_v(p00); emit_v(p10); emit_v(p11);
              emit_v(p00); emit_v(p11); emit_v(p01);
            }
          }
          continue;
        }
      }

      const Vec3 &n = sd.plane.normal;
      for (size_t k = 1; k + 1 < sd.winding.size(); ++k) {
        const Vec3 *tri[3] = {&sd.winding.pts[0], &sd.winding.pts[k], &sd.winding.pts[k + 1]};
        for (int vi = 0; vi < 3; ++vi) {
          Vec2 uv = sd.uv.compute_uv(*tri[vi], te.width, te.height);
          dst.push_back({static_cast<float>(tri[vi]->x), static_cast<float>(tri[vi]->y), static_cast<float>(tri[vi]->z),
                         static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z),
                         static_cast<float>(uv.x), static_cast<float>(uv.y), 1, 1, 1, sel_a});
        }
      }

      if (s.selected) {
        for (size_t k = 0; k < sd.winding.size(); ++k) {
          const Vec3 &a = sd.winding.pts[k];
          const Vec3 &b = sd.winding.pts[(k + 1) % sd.winding.size()];
          wire_verts.push_back({static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z),
                                0, 0, 1, 0, 0, 1.0f, 0.92f, 0.20f, 1.0f});
          wire_verts.push_back({static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z),
                                0, 0, 1, 0, 0, 1.0f, 0.92f, 0.20f, 1.0f});
        }
      }
    }
  }

  // 2. Point entities + lights + 3D I/O links
  lights_.clear();
  std::unordered_map<std::string, Vec3> targetname_pos;
  for (const auto &e : doc.entities) {
    std::string tn = e.get_prop("targetname");
    if (!tn.empty()) targetname_pos[lower_str(tn)] = e.origin;
  }

  auto &ent_verts = by_mat["__entity_white__"];
  resolve_texture(doc, "__entity_white__");

  for (const auto &e : doc.entities) {
    if (!doc.is_entity_visible(e)) continue;
    std::string lc = lower_str(e.classname);
    if (lc == "light_environment") {
      float r = 255, g = 245, b = 225, inten = 350;
      std::istringstream ls(e.get_prop("_light", "255 245 225 350"));
      ls >> r >> g >> b >> inten;
      sun_col_[0] = r / 255.0f; sun_col_[1] = g / 255.0f; sun_col_[2] = b / 255.0f;
      double pitch = std::atof(e.get_prop("pitch", "-45").c_str()) * 3.14159265 / 180.0;
      double yaw = e.angles.y * 3.14159265 / 180.0;
      sun_dir_[0] = static_cast<float>(-std::cos(pitch) * std::cos(yaw));
      sun_dir_[1] = static_cast<float>(-std::cos(pitch) * std::sin(yaw));
      sun_dir_[2] = static_cast<float>(std::max(0.25, -std::sin(pitch)));
    } else if ((lc == "light" || lc == "light_spot") && lights_.size() < 24) {
      float r = 255, g = 240, b = 210, inten = 250;
      std::istringstream ls(e.get_prop("_light", "255 240 210 250"));
      ls >> r >> g >> b >> inten;
      lights_.push_back({{static_cast<float>(e.origin.x), static_cast<float>(e.origin.y), static_cast<float>(e.origin.z)},
                         640.0f, {r / 255.0f, g / 255.0f, b / 255.0f}, std::clamp(inten / 220.0f, 0.25f, 3.0f)});
    }

    if (!e.is_brush_entity) {
      float cr = 0.85f, cg = 0.30f, cb = 0.85f;
      if (lc.rfind("info_player_", 0) == 0) { cr = 0.20f; cg = 0.85f; cb = 0.35f; }
      else if (lc.rfind("light", 0) == 0) { cr = 1.00f; cg = 0.90f; cb = 0.30f; }
      else if (lc.rfind("prop_", 0) == 0) { cr = 0.95f; cg = 0.58f; cb = 0.18f; }
      else if (lc.rfind("env_", 0) == 0) { cr = 0.25f; cg = 0.78f; cb = 0.95f; }
      BBox eb = e.point_bounds();
      push_box_mesh(ent_verts, eb, cr, cg, cb, e.selected ? 2.0f : 1.0f);
      if (e.selected) push_box_wire(wire_verts, eb, 1.0f, 0.95f, 0.20f, 1.0f);
    }

    // 3D I/O connection lines (Hammer++ visual I/O!)
    for (const auto &[out_name, val] : e.connections) {
      auto sep = val.find('\x1b');
      if (sep == std::string::npos) sep = val.find(',');
      if (sep != std::string::npos) {
        std::string target = lower_str(val.substr(0, sep));
        auto tit = targetname_pos.find(target);
        if (tit != targetname_pos.end()) {
          io_verts.push_back({static_cast<float>(e.origin.x), static_cast<float>(e.origin.y), static_cast<float>(e.origin.z),
                              0, 0, 1, 0, 0, 0.25f, 0.95f, 0.45f, 1.0f});
          io_verts.push_back({static_cast<float>(tit->second.x), static_cast<float>(tit->second.y), static_cast<float>(tit->second.z),
                              0, 0, 1, 0, 0, 1.0f, 0.75f, 0.20f, 1.0f});
        }
      }
    }
  }

  // Live block-creation preview box in 3D
  if (doc.has_block_preview && doc.block_preview_box.valid()) {
    push_box_wire(wire_verts, doc.block_preview_box, 0.35f, 1.0f, 0.45f, 1.0f);
  }

  // Assemble single flat VBO (opaque batches first, then translucent batches!)
  std::vector<GlVertex> flat;
  batches_.clear();
  auto append_pass = [&](bool want_trans) {
    for (auto &[mkey, vvec] : by_mat) {
      if (vvec.empty()) continue;
      auto &te = resolve_texture(doc, mkey);
      if (te.translucent != want_trans) continue;
      GlMaterialBatch b{};
      b.material = mkey;
      b.tex_id = te.id;
      b.translucent = te.translucent;
      b.first_vert = static_cast<uint32_t>(flat.size());
      b.vert_count = static_cast<uint32_t>(vvec.size());
      flat.insert(flat.end(), vvec.begin(), vvec.end());
      batches_.push_back(std::move(b));
    }
  };
  append_pass(false);
  append_pass(true);

  gl_->glBindBuffer(GL_ARRAY_BUFFER, mesh_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(flat.size() * sizeof(GlVertex)),
                    flat.empty() ? nullptr : flat.data(), GL_STATIC_DRAW);

  wire_vert_count_ = static_cast<uint32_t>(wire_verts.size());
  gl_->glBindBuffer(GL_ARRAY_BUFFER, wire_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(wire_verts.size() * sizeof(GlVertex)),
                    wire_verts.empty() ? nullptr : wire_verts.data(), GL_DYNAMIC_DRAW);

  io_vert_count_ = static_cast<uint32_t>(io_verts.size());
  gl_->glBindBuffer(GL_ARRAY_BUFFER, io_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(io_verts.size() * sizeof(GlVertex)),
                    io_verts.empty() ? nullptr : io_verts.data(), GL_STATIC_DRAW);
}

void GlSceneRenderer::build_grid_vbo(double grid_size) {
  double step = std::max(64.0, grid_size * 4.0);
  if (std::abs(step - built_grid_size_) < 0.1 && grid_vert_count_ > 0) return;
  built_grid_size_ = step;
  std::vector<GlVertex> g;
  constexpr double kExt = 4096.0;
  for (double c = -kExt; c <= kExt; c += step) {
    bool major = (std::abs(std::fmod(c, 512.0)) < 0.1);
    float col = major ? 0.36f : 0.22f;
    float fc = static_cast<float>(c);
    if (std::abs(c) < 0.1) {
      g.push_back({-4096.f, 0, 0, 0, 0, 1, 0, 0, 0.85f, 0.25f, 0.25f, 1.f});
      g.push_back({4096.f, 0, 0, 0, 0, 1, 0, 0, 0.85f, 0.25f, 0.25f, 1.f});
      g.push_back({0, -4096.f, 0, 0, 0, 1, 0, 0, 0.25f, 0.85f, 0.35f, 1.f});
      g.push_back({0, 4096.f, 0, 0, 0, 1, 0, 0, 0.25f, 0.85f, 0.35f, 1.f});
    } else {
      g.push_back({fc, -4096.f, 0, 0, 0, 1, 0, 0, col, col, col, 1.f});
      g.push_back({fc, 4096.f, 0, 0, 0, 1, 0, 0, col, col, col, 1.f});
      g.push_back({-4096.f, fc, 0, 0, 0, 1, 0, 0, col, col, col, 1.f});
      g.push_back({4096.f, fc, 0, 0, 0, 1, 0, 0, col, col, col, 1.f});
    }
  }
  grid_vert_count_ = static_cast<uint32_t>(g.size());
  gl_->glBindBuffer(GL_ARRAY_BUFFER, grid_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(g.size() * sizeof(GlVertex)),
                    g.data(), GL_STATIC_DRAW);
}

void GlSceneRenderer::render(const float mvp[16], const float *, RenderMode3D mode,
                             bool show_grid, double grid_size, bool show_io_links) {
  if (!gl_) return;
  gl_->glEnable(GL_DEPTH_TEST);
  gl_->glDepthFunc(GL_LESS);

  if (show_grid) {
    build_grid_vbo(grid_size);
    gl_->glUseProgram(line_prog_);
    gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
    gl_->glBindVertexArray(grid_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(grid_vert_count_));
  }

  // Draw batched world/entity/displacement meshes
  gl_->glUseProgram(mesh_prog_);
  gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(mesh_prog_, "uMVP"), 1, GL_FALSE, mvp);
  gl_->glUniform1i(gl_->glGetUniformLocation(mesh_prog_, "uMode"), static_cast<int>(mode));
  gl_->glUniform3fv(gl_->glGetUniformLocation(mesh_prog_, "uSunDir"), 1, sun_dir_);
  gl_->glUniform3fv(gl_->glGetUniformLocation(mesh_prog_, "uSunCol"), 1, sun_col_);
  gl_->glUniform3fv(gl_->glGetUniformLocation(mesh_prog_, "uAmbCol"), 1, amb_col_);

  int n_lights = static_cast<int>(std::min<size_t>(lights_.size(), 24));
  gl_->glUniform1i(gl_->glGetUniformLocation(mesh_prog_, "uNumLights"), n_lights);
  if (n_lights > 0) {
    float pos_rad[24 * 4]{};
    float col_int[24 * 4]{};
    for (int i = 0; i < n_lights; ++i) {
      pos_rad[i * 4 + 0] = lights_[i].pos[0];
      pos_rad[i * 4 + 1] = lights_[i].pos[1];
      pos_rad[i * 4 + 2] = lights_[i].pos[2];
      pos_rad[i * 4 + 3] = lights_[i].radius;
      col_int[i * 4 + 0] = lights_[i].color[0];
      col_int[i * 4 + 1] = lights_[i].color[1];
      col_int[i * 4 + 2] = lights_[i].color[2];
      col_int[i * 4 + 3] = lights_[i].intensity;
    }
    gl_->glUniform4fv(gl_->glGetUniformLocation(mesh_prog_, "uLightPosRad"), n_lights, pos_rad);
    gl_->glUniform4fv(gl_->glGetUniformLocation(mesh_prog_, "uLightColInt"), n_lights, col_int);
  }

  gl_->glPolygonMode(GL_FRONT_AND_BACK, mode == RenderMode3D::Wireframe ? GL_LINE : GL_FILL);
  gl_->glBindVertexArray(mesh_vao_);
  gl_->glActiveTexture(GL_TEXTURE0);
  gl_->glUniform1i(gl_->glGetUniformLocation(mesh_prog_, "uTex"), 0);

  for (const auto &b : batches_) {
    if (b.translucent) {
      gl_->glEnable(GL_BLEND);
      gl_->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      gl_->glDepthMask(GL_FALSE);
    } else {
      gl_->glDisable(GL_BLEND);
      gl_->glDepthMask(GL_TRUE);
    }
    gl_->glBindTexture(GL_TEXTURE_2D, b.tex_id);
    gl_->glDrawArrays(GL_TRIANGLES, static_cast<GLint>(b.first_vert), static_cast<GLsizei>(b.vert_count));
  }
  gl_->glDepthMask(GL_TRUE);
  gl_->glDisable(GL_BLEND);
  gl_->glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

  // Selection wireframe & I/O links
  if (wire_vert_count_ > 0 || (show_io_links && io_vert_count_ > 0)) {
    gl_->glUseProgram(line_prog_);
    gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
    if (wire_vert_count_ > 0) {
      gl_->glDepthFunc(GL_LEQUAL);
      gl_->glLineWidth(2.0f);
      gl_->glBindVertexArray(wire_vao_);
      gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(wire_vert_count_));
      gl_->glLineWidth(1.0f);
      gl_->glDepthFunc(GL_LESS);
    }
    if (show_io_links && io_vert_count_ > 0) {
      gl_->glLineWidth(2.0f);
      gl_->glBindVertexArray(io_vao_);
      gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(io_vert_count_));
      gl_->glLineWidth(1.0f);
    }
  }
  gl_->glBindVertexArray(0);
}

}  // namespace hammer
