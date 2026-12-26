#include "render/gl_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>

using namespace source_core;

namespace hammer {

namespace {

constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;

std::string lower_str(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::replace(s.begin(), s.end(), '\\', '/');
  return s;
}

// Source Engine AngleMatrix (QAngle pitch=x, yaw=y, roll=z) -> 3x3 rotation
void source_angle_basis(const Vec3 &ang_deg, Vec3 &fwd, Vec3 &left, Vec3 &up) {
  double sp = std::sin(ang_deg.x * kDeg2Rad), cp = std::cos(ang_deg.x * kDeg2Rad);
  double sy = std::sin(ang_deg.y * kDeg2Rad), cy = std::cos(ang_deg.y * kDeg2Rad);
  double sr = std::sin(ang_deg.z * kDeg2Rad), cr = std::cos(ang_deg.z * kDeg2Rad);
  fwd = {cp * cy, cp * sy, -sp};
  // Note: Source right = (-sr*sp*cy + cr*sy, -sr*sp*sy - cr*cy, -sr*cp), left = -right
  left = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp};
  up = {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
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
uniform int uMode; // 0=TexturedShaded, 1=TexturedLit, 2=Flat, 3=Wire, 4=LightmapGrid, 5=UnlitSky
uniform vec3 uSunDir;
uniform vec3 uSunCol;
uniform vec3 uAmbCol;
uniform int uNumLights;
uniform vec4 uLightPosRad[24];
uniform vec4 uLightColInt[24];
out vec4 FragColor;
void main() {
  if (uMode == 5) {
    vec4 sky = texture(uTex, vUV);
    FragColor = vec4(sky.rgb * vCol.rgb, 1.0);
    return;
  }
  vec3 N = normalize(vNorm);
  vec4 tex;
  if (uMode == 2) {
    tex = vec4(0.75, 0.78, 0.82, 1.0);
  } else if (uMode == 4) {
    // 3D Lightmap Grid mode (classic Hammer blue/white 16-HU luxel checker!)
    vec2 g = abs(fract(vPos.xy / 16.0 + vPos.zz / 16.0) - 0.5);
    float line = step(0.45, max(g.x, g.y));
    tex = mix(vec4(0.22, 0.42, 0.72, 1.0), vec4(0.85, 0.92, 1.0, 1.0), line);
  } else {
    tex = texture(uTex, vUV);
  }
  float ndl = max(dot(N, normalize(uSunDir)), 0.0);
  vec3 lit = uAmbCol + uSunCol * (0.38 + 0.62 * ndl);
  if (uMode == 1) {
    lit = uAmbCol * 0.52 + uSunCol * (0.78 * ndl);
    for (int i = 0; i < uNumLights; ++i) {
      vec3 d = uLightPosRad[i].xyz - vPos;
      float dist2 = dot(d, d);
      float rad = uLightPosRad[i].w;
      if (dist2 < rad * rad) {
        float dist = max(4.0, sqrt(dist2));
        float lndl = max(dot(N, d / dist), 0.0);
        float att = (1.0 - dist / rad);
        lit += uLightColInt[i].rgb * (uLightColInt[i].w * att * att * lndl * 1.45);
      }
    }
  }
  vec3 rgb = tex.rgb * vCol.rgb * lit;
  if (vCol.a > 1.5) {
    rgb = mix(rgb, vec3(1.0, 0.22, 0.16), 0.36);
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
      std::cerr << "GLSL error: " << log << "\n";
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

void push_line(std::vector<GlVertex> &lines, const Vec3 &a, const Vec3 &b,
               float r, float g, float bl, float al = 1.0f) {
  lines.push_back({static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z),
                   0, 0, 1, 0, 0, r, g, bl, al});
  lines.push_back({static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z),
                   0, 0, 1, 0, 0, r, g, bl, al});
}

void push_octahedron(std::vector<GlVertex> &verts, const Vec3 &c, float rad,
                     float r, float g, float b, float a) {
  const Vec3 pts[6] = {
      {c.x + rad, c.y, c.z}, {c.x - rad, c.y, c.z},
      {c.x, c.y + rad, c.z}, {c.x, c.y - rad, c.z},
      {c.x, c.y, c.z + rad}, {c.x, c.y, c.z - rad},
  };
  static constexpr int kFaces[8][3] = {
      {4, 0, 2}, {4, 2, 1}, {4, 1, 3}, {4, 3, 0},
      {5, 2, 0}, {5, 1, 2}, {5, 3, 1}, {5, 0, 3},
  };
  for (int i = 0; i < 8; ++i) {
    const Vec3 &p0 = pts[kFaces[i][0]];
    const Vec3 &p1 = pts[kFaces[i][1]];
    const Vec3 &p2 = pts[kFaces[i][2]];
    Vec3 n = (p1 - p0).cross(p2 - p0).normalized();
    verts.push_back({static_cast<float>(p0.x), static_cast<float>(p0.y), static_cast<float>(p0.z),
                     static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z), 0, 0, r, g, b, a});
    verts.push_back({static_cast<float>(p1.x), static_cast<float>(p1.y), static_cast<float>(p1.z),
                     static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z), 1, 0, r, g, b, a});
    verts.push_back({static_cast<float>(p2.x), static_cast<float>(p2.y), static_cast<float>(p2.z),
                     static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z), 0.5f, 1, r, g, b, a});
  }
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
  Vec3 c0{bb.mins.x, bb.mins.y, bb.mins.z}, c1{bb.maxs.x, bb.mins.y, bb.mins.z};
  Vec3 c2{bb.maxs.x, bb.maxs.y, bb.mins.z}, c3{bb.mins.x, bb.maxs.y, bb.mins.z};
  Vec3 c4{bb.mins.x, bb.mins.y, bb.maxs.z}, c5{bb.maxs.x, bb.mins.y, bb.maxs.z};
  Vec3 c6{bb.maxs.x, bb.maxs.y, bb.maxs.z}, c7{bb.mins.x, bb.maxs.y, bb.maxs.z};
  push_line(lines, c0, c1, r, g, b, a); push_line(lines, c1, c2, r, g, b, a);
  push_line(lines, c2, c3, r, g, b, a); push_line(lines, c3, c0, r, g, b, a);
  push_line(lines, c4, c5, r, g, b, a); push_line(lines, c5, c6, r, g, b, a);
  push_line(lines, c6, c7, r, g, b, a); push_line(lines, c7, c4, r, g, b, a);
  push_line(lines, c0, c4, r, g, b, a); push_line(lines, c1, c5, r, g, b, a);
  push_line(lines, c2, c6, r, g, b, a); push_line(lines, c3, c7, r, g, b, a);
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

  auto mk = [&](GLuint &vao, GLuint &vbo) {
    gl_->glGenVertexArrays(1, &vao);
    gl_->glGenBuffers(1, &vbo);
    setup_vao(gl_, vao, vbo);
  };
  mk(mesh_vao_, mesh_vbo_);
  mk(wire_vao_, wire_vbo_);
  mk(helper_vao_, helper_vbo_);
  mk(io_vao_, io_vbo_);
  mk(diag_vao_, diag_vbo_);
  mk(grid_vao_, grid_vbo_);
  mk(dyn_vao_, dyn_vbo_);
  return true;
}

void GlSceneRenderer::shutdown() {
  if (!gl_) return;
  for (auto &[k, t] : tex_cache_) {
    if (t.id) gl_->glDeleteTextures(1, &t.id);
  }
  tex_cache_.clear();
  mdl_cache_.clear();
  auto del = [&](GLuint &vao, GLuint &vbo) {
    if (vbo) gl_->glDeleteBuffers(1, &vbo);
    if (vao) gl_->glDeleteVertexArrays(1, &vao);
    vao = vbo = 0;
  };
  del(mesh_vao_, mesh_vbo_);
  del(wire_vao_, wire_vbo_);
  del(helper_vao_, helper_vbo_);
  del(io_vao_, io_vbo_);
  del(diag_vao_, diag_vbo_);
  del(grid_vao_, grid_vbo_);
  del(dyn_vao_, dyn_vbo_);
  if (mesh_prog_) gl_->glDeleteProgram(mesh_prog_);
  if (line_prog_) gl_->glDeleteProgram(line_prog_);
  gl_ = nullptr;
}

GLuint GlSceneRenderer::upload_rgba_texture(const uint8_t *rgba, int w, int h, bool clamp_edge) {
  GLuint tex = 0;
  gl_->glGenTextures(1, &tex);
  gl_->glBindTexture(GL_TEXTURE_2D, tex);
  GLint wrap = clamp_edge ? GL_CLAMP_TO_EDGE : GL_REPEAT;
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  gl_->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  gl_->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  gl_->glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

const GlSceneRenderer::CachedMdl &GlSceneRenderer::resolve_mdl(const MapDocument &doc,
                                                               const std::string &model_path) {
  std::string key = lower_str(model_path);
  auto &entry = mdl_cache_[key];
  if (!entry.tried) {
    entry.tried = true;
    entry.valid = doc.assets.load_mdl(key, entry.mdl) &&
                  !entry.mdl.vertices.empty() && !entry.mdl.indices.empty();
  }
  return entry;
}

GlSceneRenderer::TexEntry &GlSceneRenderer::resolve_texture(const MapDocument &doc,
                                                            const std::string &material) {
  std::string key = lower_str(material);
  auto it = tex_cache_.find(key);
  if (it != tex_cache_.end()) return it->second;

  TexEntry te{};
  bool is_sky_tex = (key.rfind("skybox/", 0) == 0);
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
    if (gl_) te.id = upload_rgba_texture(buf.data(), W, H, is_sky_tex);
    te.thumb = QImage(buf.data(), W, H, QImage::Format_RGBA8888).copy();
  };

  if (key == "__entity_white__") {
    make_procedural(255, 255, 255, 255, 245, 245, 245, 255, false);
  } else if (key.find("playerclip") != std::string::npos || key.find("player_climb") != std::string::npos) {
    make_procedural(215, 42, 52, 130, 180, 30, 40, 130, true);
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
        if (gl_) te.id = upload_rgba_texture(vtf.rgba.data(), te.width, te.height, is_sky_tex);
        te.thumb = QImage(vtf.rgba.data(), te.width, te.height, QImage::Format_RGBA8888)
                       .scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                       .copy();
        loaded = true;
      }
    }
    if (!loaded && doc.assets.load_vtf(key, vtf) && vtf.width > 0 && vtf.height > 0 &&
        vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
      te.width = static_cast<int>(vtf.width);
      te.height = static_cast<int>(vtf.height);
      if (gl_) te.id = upload_rgba_texture(vtf.rgba.data(), te.width, te.height, is_sky_tex);
      te.thumb = QImage(vtf.rgba.data(), te.width, te.height, QImage::Format_RGBA8888)
                     .scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .copy();
      loaded = true;
    }
    if (!loaded) {
      if (is_sky_tex) {
        make_procedural(125, 168, 215, 255, 120, 164, 212, 255, false);
      } else {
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
  }
  auto [ins, _] = tex_cache_.emplace(std::move(key), std::move(te));
  return ins->second;
}

QImage GlSceneRenderer::get_material_thumbnail(const MapDocument &doc, const std::string &material) {
  return resolve_texture(doc, material).thumb;
}

void GlSceneRenderer::sync_document(const MapDocument &doc) {
  if (!gl_) return;
  if (synced_geom_rev_ == doc.geometry_revision && synced_sel_rev_ == doc.selection_revision &&
      synced_show_models_ == doc.show_models) {
    return;
  }
  synced_geom_rev_ = doc.geometry_revision;
  synced_sel_rev_ = doc.selection_revision;
  synced_show_models_ = doc.show_models;

  std::unordered_map<std::string, std::vector<GlVertex>> by_mat;
  std::vector<GlVertex> wire_verts;
  std::vector<GlVertex> helper_verts;
  std::vector<GlVertex> io_verts;
  std::vector<GlVertex> diag_verts;

  // 1. Brush solids + Displacements
  const bool face_edit_mode = (doc.active_tool == ToolMode::TextureApply);
  for (size_t si = 0; si < doc.solids.size(); ++si) {
    const auto &s = doc.solids[si];
    if (!doc.is_solid_visible(s)) continue;
    for (size_t fi = 0; fi < s.brush.sides.size(); ++fi) {
      const auto &sd = s.brush.sides[fi];
      if (sd.winding.size() < 3) continue;
      bool face_sel = face_edit_mode ? doc.is_face_selected(static_cast<int>(si), static_cast<int>(fi))
                                     : s.selected;
      float sel_a = face_sel ? 2.0f : 1.0f;
      std::string mkey = lower_str(sd.material);
      auto &te = resolve_texture(doc, mkey);
      auto &dst = by_mat[mkey];

      auto dit = s.disps.find(fi);
      if (dit != s.disps.end() && sd.winding.size() == 4) {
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
              auto emit_v = [&](const Vec3 &pt, size_t gi) {
                Vec2 uv = sd.uv.compute_uv(pt, te.width, te.height);
                // Show subtle green tint on painted displacement alpha so Paint Alpha is clearly visible!
                float alpha_f = (gi < dit->second.alphas.size())
                                    ? static_cast<float>(dit->second.alphas[gi] / 255.0)
                                    : 0.0f;
                float vr = 1.0f - alpha_f * 0.28f;
                float vg = 1.0f;
                float vb = 1.0f - alpha_f * 0.35f;
                dst.push_back({static_cast<float>(pt.x), static_cast<float>(pt.y), static_cast<float>(pt.z),
                               static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z),
                               static_cast<float>(uv.x), static_cast<float>(uv.y), vr, vg, vb, sel_a});
              };
              size_t i00 = static_cast<size_t>(r * side + c);
              size_t i10 = i00 + 1;
              size_t i01 = i00 + static_cast<size_t>(side);
              size_t i11 = i01 + 1;
              emit_v(p00, i00); emit_v(p10, i10); emit_v(p11, i11);
              emit_v(p00, i00); emit_v(p11, i11); emit_v(p01, i01);
              if (face_sel) {
                push_line(wire_verts, p00, p10, 1.0f, 0.92f, 0.25f);
                push_line(wire_verts, p00, p01, 1.0f, 0.92f, 0.25f);
              }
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
      if (face_sel) {
        for (size_t k = 0; k < sd.winding.size(); ++k) {
          push_line(wire_verts, sd.winding.pts[k], sd.winding.pts[(k + 1) % sd.winding.size()],
                    1.0f, 0.92f, 0.20f, 1.0f);
        }
      }
    }
  }

  // 2. Point entities: REAL .mdl 3D StudioModels + Light Bulbs + Spotlight Cones + Player Arrows!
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
    float sel_a = e.selected ? 2.0f : 1.0f;

    if (lc == "light_environment") {
      float r = 255, g = 245, b = 225, inten = 350;
      std::istringstream ls(e.get_prop("_light", "255 245 225 350"));
      ls >> r >> g >> b >> inten;
      sun_col_[0] = r / 255.0f; sun_col_[1] = g / 255.0f; sun_col_[2] = b / 255.0f;
      double pitch = std::atof(e.get_prop("pitch", "-45").c_str()) * kDeg2Rad;
      double yaw = e.angles.y * kDeg2Rad;
      Vec3 to_sun{-std::cos(pitch) * std::cos(yaw), -std::cos(pitch) * std::sin(yaw),
                  std::max(0.25, -std::sin(pitch))};
      to_sun = to_sun.normalized();
      sun_dir_[0] = static_cast<float>(to_sun.x);
      sun_dir_[1] = static_cast<float>(to_sun.y);
      sun_dir_[2] = static_cast<float>(to_sun.z);
      // Golden sun orb + directional ray helper
      push_octahedron(ent_verts, e.origin, 14.0f, 1.0f, 0.90f, 0.35f, sel_a);
      push_line(helper_verts, e.origin, e.origin - to_sun * 72.0, 1.0f, 0.88f, 0.25f);
      if (e.selected) push_box_wire(wire_verts, e.point_bounds(), 1.0f, 0.95f, 0.20f, 1.0f);
      continue;
    }

    if (lc == "light" || lc == "light_spot") {
      float r = 255, g = 240, b = 210, inten = 250;
      std::istringstream ls(e.get_prop("_light", "255 240 210 250"));
      ls >> r >> g >> b >> inten;
      float cr = r / 255.0f, cg = g / 255.0f, cb = b / 255.0f;
      if (lights_.size() < 24) {
        lights_.push_back({{static_cast<float>(e.origin.x), static_cast<float>(e.origin.y), static_cast<float>(e.origin.z)},
                           640.0f, {cr, cg, cb}, std::clamp(inten / 220.0f, 0.25f, 3.0f)});
      }
      // Glowing light bulb octahedron + star rays (matches classic Hammer bulb!)
      push_octahedron(ent_verts, e.origin, 10.0f, cr, cg, cb, sel_a);
      push_line(helper_verts, e.origin - Vec3{14, 0, 0}, e.origin + Vec3{14, 0, 0}, cr, cg, cb);
      push_line(helper_verts, e.origin - Vec3{0, 14, 0}, e.origin + Vec3{0, 14, 0}, cr, cg, cb);
      push_line(helper_verts, e.origin - Vec3{0, 0, 14}, e.origin + Vec3{0, 0, 14}, cr, cg, cb);
      if (lc == "light_spot") {
        double pitch = std::atof(e.get_prop("pitch", std::to_string(e.angles.x)).c_str()) * kDeg2Rad;
        double yaw = e.angles.y * kDeg2Rad;
        Vec3 dir{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
        dir = dir.normalized();
        Vec3 side = dir.cross(std::abs(dir.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}).normalized();
        Vec3 up = side.cross(dir).normalized();
        Vec3 tip = e.origin + dir * 72.0;
        double rad = 32.0;
        for (int k = 0; k < 8; ++k) {
          double a0 = 2.0 * 3.14159265 * k / 8.0;
          double a1 = 2.0 * 3.14159265 * ((k + 1) % 8) / 8.0;
          Vec3 p0 = tip + side * (rad * std::cos(a0)) + up * (rad * std::sin(a0));
          Vec3 p1 = tip + side * (rad * std::cos(a1)) + up * (rad * std::sin(a1));
          push_line(helper_verts, p0, p1, cr, cg, cb);
          if ((k & 1) == 0) push_line(helper_verts, e.origin, p0, cr, cg, cb);
        }
      }
      if (e.selected) push_box_wire(wire_verts, e.point_bounds(), 1.0f, 0.95f, 0.20f, 1.0f);
      continue;
    }

    if (!e.is_brush_entity) {
      // Try rendering REAL 3D .mdl StudioModel if entity has "model" key!
      std::string mdl_path = e.get_prop("model");
      bool rendered_mdl = false;
      if (doc.show_models && !mdl_path.empty() && mdl_path[0] != '*') {
        const auto &cm = resolve_mdl(doc, mdl_path);
        if (cm.valid) {
          Vec3 fwd, left, up;
          source_angle_basis(e.angles, fwd, left, up);
          auto xform_pt = [&](const Vec3 &p) -> Vec3 {
            return e.origin + fwd * p.x + left * p.y + up * p.z;
          };
          auto xform_n = [&](const Vec3 &n) -> Vec3 {
            return (fwd * n.x + left * n.y + up * n.z).normalized();
          };
          const size_t ntris = cm.mdl.indices.size() / 3;
          for (size_t t = 0; t < ntris; ++t) {
            int32_t mid = (t < cm.mdl.face_materials.size()) ? cm.mdl.face_materials[t] : 0;
            std::string mkey = (mid >= 0 && static_cast<size_t>(mid) < cm.mdl.materials.size())
                                   ? lower_str(cm.mdl.materials[static_cast<size_t>(mid)])
                                   : "__entity_white__";
            resolve_texture(doc, mkey);
            auto &dst = by_mat[mkey];
            for (int vi = 0; vi < 3; ++vi) {
              uint32_t idx = cm.mdl.indices[t * 3 + static_cast<size_t>(vi)];
              if (idx >= cm.mdl.vertices.size()) continue;
              const auto &mv = cm.mdl.vertices[idx];
              Vec3 wp = xform_pt(mv.pos);
              Vec3 wn = xform_n(mv.normal);
              dst.push_back({static_cast<float>(wp.x), static_cast<float>(wp.y), static_cast<float>(wp.z),
                             static_cast<float>(wn.x), static_cast<float>(wn.y), static_cast<float>(wn.z),
                             static_cast<float>(mv.uv.x), static_cast<float>(mv.uv.y), 1, 1, 1, sel_a});
            }
          }
          if (e.selected) {
            BBox mbb{e.origin + cm.mdl.hull_min, e.origin + cm.mdl.hull_max};
            push_box_wire(wire_verts, mbb.valid() ? mbb : e.point_bounds(), 1.0f, 0.95f, 0.20f, 1.0f);
          }
          rendered_mdl = true;
        }
      }

      if (!rendered_mdl) {
        if (lc == "env_cubemap") {
          push_octahedron(ent_verts, e.origin, 14.0f, 0.78f, 0.84f, 0.92f, sel_a);
        } else {
          float cr = 0.85f, cg = 0.30f, cb = 0.85f;
          if (lc.rfind("info_player_", 0) == 0) {
            cr = 0.18f; cg = 0.82f; cb = 0.32f;
            Vec3 fwd, left, up;
            source_angle_basis(e.angles, fwd, left, up);
            Vec3 chest = e.origin + Vec3{0, 0, 48};
            push_line(helper_verts, chest, chest + fwd * 44.0, 1.0f, 0.95f, 0.25f);
          } else if (lc.rfind("prop_", 0) == 0) {
            cr = 0.95f; cg = 0.58f; cb = 0.18f;
          } else if (lc.rfind("env_", 0) == 0) {
            cr = 0.25f; cg = 0.78f; cb = 0.95f;
          }
          push_box_mesh(ent_verts, e.point_bounds(), cr, cg, cb, sel_a);
        }
        if (e.selected) push_box_wire(wire_verts, e.point_bounds(), 1.0f, 0.95f, 0.20f, 1.0f);
      }
    }

    // 3D I/O connection lines
    for (const auto &[out_name, val] : e.connections) {
      auto sep = val.find('\x1b');
      if (sep == std::string::npos) sep = val.find(',');
      if (sep != std::string::npos) {
        std::string target = lower_str(val.substr(0, sep));
        auto tit = targetname_pos.find(target);
        if (tit != targetname_pos.end()) {
          push_line(io_verts, e.origin, tit->second, 0.25f, 0.95f, 0.45f);
        }
      }
    }
  }

  // Live block-creation preview box
  if (doc.has_block_preview && doc.block_preview_box.valid()) {
    push_box_wire(wire_verts, doc.block_preview_box, 0.35f, 1.0f, 0.45f, 1.0f);
  }

  // Diagnostics: .prt portal windings & .lin leak pointfile
  if (doc.show_portals) {
    for (const auto &poly : doc.portal_windings) {
      for (size_t k = 0; k < poly.size(); ++k) {
        push_line(diag_verts, poly[k], poly[(k + 1) % poly.size()], 0.20f, 0.75f, 1.0f, 0.9f);
      }
    }
  }
  if (doc.show_pointfile && doc.pointfile_pts.size() >= 2) {
    for (size_t k = 0; k + 1 < doc.pointfile_pts.size(); ++k) {
      push_line(diag_verts, doc.pointfile_pts[k], doc.pointfile_pts[k + 1], 1.0f, 0.15f, 0.15f, 1.0f);
    }
  }
  if (doc.cordon_active && doc.cordon_box.valid()) {
    push_box_wire(diag_verts, doc.cordon_box, 1.0f, 0.25f, 0.25f, 1.0f);
  }

  // Assemble flat VBO (opaque first, then translucent)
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

  auto upload_lines = [&](GLuint vbo, uint32_t &cnt, const std::vector<GlVertex> &v) {
    cnt = static_cast<uint32_t>(v.size());
    gl_->glBindBuffer(GL_ARRAY_BUFFER, vbo);
    gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(GlVertex)),
                      v.empty() ? nullptr : v.data(), GL_DYNAMIC_DRAW);
  };
  upload_lines(wire_vbo_, wire_vert_count_, wire_verts);
  upload_lines(helper_vbo_, helper_vert_count_, helper_verts);
  upload_lines(io_vbo_, io_vert_count_, io_verts);
  upload_lines(diag_vbo_, diag_vert_count_, diag_verts);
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
    if (std::abs(c) < 0.1) {
      push_line(g, {-4096, 0, 0}, {4096, 0, 0}, 0.85f, 0.25f, 0.25f);
      push_line(g, {0, -4096, 0}, {0, 4096, 0}, 0.25f, 0.85f, 0.35f);
    } else {
      push_line(g, {c, -4096, 0}, {c, 4096, 0}, col, col, col);
      push_line(g, {-4096, c, 0}, {4096, c, 0}, col, col, col);
    }
  }
  grid_vert_count_ = static_cast<uint32_t>(g.size());
  gl_->glBindBuffer(GL_ARRAY_BUFFER, grid_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(g.size() * sizeof(GlVertex)),
                    g.data(), GL_STATIC_DRAW);
}

void GlSceneRenderer::render_skybox(const MapDocument &doc, const float mvp[16], const float cam_pos[3]) {
  const float s = 18000.0f;
  const float cx = cam_pos[0], cy = cam_pos[1], cz = cam_pos[2];
  struct SkyFace {
    const char *suffix;
    float p[4][3];
  };
  const SkyFace faces[6] = {
      {"up", {{cx - s, cy + s, cz + s}, {cx + s, cy + s, cz + s}, {cx + s, cy - s, cz + s}, {cx - s, cy - s, cz + s}}},
      {"dn", {{cx - s, cy - s, cz - s}, {cx + s, cy - s, cz - s}, {cx + s, cy + s, cz - s}, {cx - s, cy + s, cz - s}}},
      {"ft", {{cx + s, cy + s, cz + s}, {cx + s, cy - s, cz + s}, {cx + s, cy - s, cz - s}, {cx + s, cy + s, cz - s}}},
      {"bk", {{cx - s, cy - s, cz + s}, {cx - s, cy + s, cz + s}, {cx - s, cy + s, cz - s}, {cx - s, cy - s, cz - s}}},
      {"lf", {{cx - s, cy + s, cz + s}, {cx + s, cy + s, cz + s}, {cx + s, cy + s, cz - s}, {cx - s, cy + s, cz - s}}},
      {"rt", {{cx + s, cy - s, cz + s}, {cx - s, cy - s, cz + s}, {cx - s, cy - s, cz - s}, {cx + s, cy - s, cz - s}}},
  };

  gl_->glDepthMask(GL_FALSE);
  gl_->glDisable(GL_DEPTH_TEST);
  gl_->glUseProgram(mesh_prog_);
  gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(mesh_prog_, "uMVP"), 1, GL_FALSE, mvp);
  gl_->glUniform1i(gl_->glGetUniformLocation(mesh_prog_, "uMode"), 5);  // UnlitSky
  gl_->glUniform1i(gl_->glGetUniformLocation(mesh_prog_, "uTex"), 0);
  gl_->glActiveTexture(GL_TEXTURE0);
  gl_->glBindVertexArray(dyn_vao_);

  std::string sky = doc.skyname.empty() ? "sky_day01_01" : doc.skyname;
  for (int i = 0; i < 6; ++i) {
    auto &te = resolve_texture(doc, "skybox/" + sky + faces[i].suffix);
    const auto &p = faces[i].p;
    GlVertex q[6] = {
        {p[0][0], p[0][1], p[0][2], 0, 0, 1, 0, 0, 1, 1, 1, 1},
        {p[1][0], p[1][1], p[1][2], 0, 0, 1, 1, 0, 1, 1, 1, 1},
        {p[2][0], p[2][1], p[2][2], 0, 0, 1, 1, 1, 1, 1, 1, 1},
        {p[0][0], p[0][1], p[0][2], 0, 0, 1, 0, 0, 1, 1, 1, 1},
        {p[2][0], p[2][1], p[2][2], 0, 0, 1, 1, 1, 1, 1, 1, 1},
        {p[3][0], p[3][1], p[3][2], 0, 0, 1, 0, 1, 1, 1, 1, 1},
    };
    gl_->glBindTexture(GL_TEXTURE_2D, te.id);
    gl_->glBindBuffer(GL_ARRAY_BUFFER, dyn_vbo_);
    gl_->glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STREAM_DRAW);
    gl_->glDrawArrays(GL_TRIANGLES, 0, 6);
  }
  gl_->glEnable(GL_DEPTH_TEST);
  gl_->glDepthMask(GL_TRUE);
}

void GlSceneRenderer::render_gizmo(const Vec3 &origin, double scale, const float mvp[16], int hovered_axis) {
  std::vector<GlVertex> lines;
  const Vec3 dirs[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const float cols[3][3] = {{0.96f, 0.24f, 0.24f}, {0.26f, 0.92f, 0.34f}, {0.28f, 0.56f, 1.0f}};

  for (int a = 0; a < 3; ++a) {
    float r = (hovered_axis == a) ? 1.0f : cols[a][0];
    float g = (hovered_axis == a) ? 0.95f : cols[a][1];
    float b = (hovered_axis == a) ? 0.20f : cols[a][2];
    Vec3 tip = origin + dirs[a] * scale;
    push_line(lines, origin, tip, r, g, b);
    // Arrowhead
    Vec3 perp1 = dirs[(a + 1) % 3] * (scale * 0.12);
    Vec3 perp2 = dirs[(a + 2) % 3] * (scale * 0.12);
    Vec3 base = origin + dirs[a] * (scale * 0.80);
    push_line(lines, tip, base + perp1, r, g, b);
    push_line(lines, tip, base - perp1, r, g, b);
    push_line(lines, tip, base + perp2, r, g, b);
    push_line(lines, tip, base - perp2, r, g, b);
  }

  gl_->glDisable(GL_DEPTH_TEST);
  gl_->glUseProgram(line_prog_);
  gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
  gl_->glLineWidth(3.0f);
  gl_->glBindVertexArray(dyn_vao_);
  gl_->glBindBuffer(GL_ARRAY_BUFFER, dyn_vbo_);
  gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(GlVertex)),
                    lines.data(), GL_STREAM_DRAW);
  gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(lines.size()));
  gl_->glLineWidth(1.0f);
  gl_->glEnable(GL_DEPTH_TEST);
}

void GlSceneRenderer::render(const MapDocument &doc, const float mvp[16], const float cam_pos[3],
                             RenderMode3D mode, int hovered_gizmo_axis) {
  if (!gl_) return;

  if (mode != RenderMode3D::Wireframe) {
    render_skybox(doc, mvp, cam_pos);
  }

  gl_->glEnable(GL_DEPTH_TEST);
  gl_->glDepthFunc(GL_LESS);

  if (doc.show_3d_grid) {
    build_grid_vbo(doc.grid_size);
    gl_->glUseProgram(line_prog_);
    gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
    gl_->glBindVertexArray(grid_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(grid_vert_count_));
  }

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

  // Line overlays: helpers, selection wireframe, I/O links, portals/pointfile
  gl_->glUseProgram(line_prog_);
  gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
  if (doc.show_helpers && helper_vert_count_ > 0) {
    gl_->glLineWidth(1.5f);
    gl_->glBindVertexArray(helper_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(helper_vert_count_));
  }
  if (wire_vert_count_ > 0) {
    gl_->glDepthFunc(GL_LEQUAL);
    gl_->glLineWidth(2.0f);
    gl_->glBindVertexArray(wire_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(wire_vert_count_));
    gl_->glDepthFunc(GL_LESS);
  }
  if (doc.show_io_links && io_vert_count_ > 0) {
    gl_->glLineWidth(2.0f);
    gl_->glBindVertexArray(io_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(io_vert_count_));
  }
  if (diag_vert_count_ > 0) {
    gl_->glLineWidth(2.5f);
    gl_->glBindVertexArray(diag_vao_);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(diag_vert_count_));
  }
  gl_->glLineWidth(1.0f);

  // 3D Translation Gizmo at selection center!
  if (doc.has_selection() && doc.active_tool == ToolMode::Select) {
    BBox sb = doc.selection_bounds();
    if (sb.valid()) {
      Vec3 cen = sb.center();
      double dist = (cen - Vec3{cam_pos[0], cam_pos[1], cam_pos[2]}).length();
      double g_scale = std::clamp(dist * 0.16, 28.0, 240.0);
      render_gizmo(cen, g_scale, mvp, hovered_gizmo_axis);
    }
  }

  // Stage 2: 3D Vertex Tool handles & 3D Displacement Sculpt Brush cursor!
  if (doc.active_tool == ToolMode::Vertex && !doc.vertex_handles.empty()) {
    std::vector<GlVertex> vlines;
    for (const auto &vh : doc.vertex_handles) {
      float r = vh.selected ? 1.0f : (vh.is_edge_mid ? 1.0f : 1.0f);
      float g = vh.selected ? 0.18f : (vh.is_edge_mid ? 0.92f : 1.0f);
      float b = vh.selected ? 0.15f : (vh.is_edge_mid ? 0.20f : 1.0f);
      double sz = vh.is_edge_mid ? 3.5 : 5.0;
      push_box_wire(vlines, {{vh.pos.x - sz, vh.pos.y - sz, vh.pos.z - sz},
                             {vh.pos.x + sz, vh.pos.y + sz, vh.pos.z + sz}}, r, g, b, 1.0f);
    }
    gl_->glDisable(GL_DEPTH_TEST);
    gl_->glUseProgram(line_prog_);
    gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
    gl_->glLineWidth(2.0f);
    gl_->glBindVertexArray(dyn_vao_);
    gl_->glBindBuffer(GL_ARRAY_BUFFER, dyn_vbo_);
    gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vlines.size() * sizeof(GlVertex)),
                      vlines.data(), GL_STREAM_DRAW);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(vlines.size()));
    gl_->glLineWidth(1.0f);
    gl_->glEnable(GL_DEPTH_TEST);
  }

  if (doc.active_tool == ToolMode::TextureApply && doc.disp_brush_mode != DispBrushMode::None &&
      doc.has_disp_cursor) {
    Vec3 n = doc.disp_cursor_normal.normalized();
    Vec3 u = n.cross(std::abs(n.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}).normalized();
    Vec3 v = n.cross(u).normalized();
    std::vector<GlVertex> ring;
    constexpr int kSegs = 28;
    float cr = (doc.disp_brush_mode == DispBrushMode::PaintAlpha) ? 0.25f : 0.25f;
    float cg = (doc.disp_brush_mode == DispBrushMode::PaintAlpha) ? 0.85f : 1.0f;
    float cb = (doc.disp_brush_mode == DispBrushMode::PaintAlpha) ? 1.0f : 0.35f;
    for (int i = 0; i < kSegs; ++i) {
      double a0 = 2.0 * 3.14159265 * i / kSegs;
      double a1 = 2.0 * 3.14159265 * ((i + 1) % kSegs) / kSegs;
      Vec3 p0 = doc.disp_cursor_pos + u * (doc.disp_brush_radius * std::cos(a0)) +
                v * (doc.disp_brush_radius * std::sin(a0)) + n * 2.0;
      Vec3 p1 = doc.disp_cursor_pos + u * (doc.disp_brush_radius * std::cos(a1)) +
                v * (doc.disp_brush_radius * std::sin(a1)) + n * 2.0;
      push_line(ring, p0, p1, cr, cg, cb);
    }
    push_line(ring, doc.disp_cursor_pos, doc.disp_cursor_pos + n * 36.0, 1.0f, 0.95f, 0.25f);
    gl_->glDisable(GL_DEPTH_TEST);
    gl_->glUseProgram(line_prog_);
    gl_->glUniformMatrix4fv(gl_->glGetUniformLocation(line_prog_, "uMVP"), 1, GL_FALSE, mvp);
    gl_->glLineWidth(2.2f);
    gl_->glBindVertexArray(dyn_vao_);
    gl_->glBindBuffer(GL_ARRAY_BUFFER, dyn_vbo_);
    gl_->glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(ring.size() * sizeof(GlVertex)),
                      ring.data(), GL_STREAM_DRAW);
    gl_->glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(ring.size()));
    gl_->glLineWidth(1.0f);
    gl_->glEnable(GL_DEPTH_TEST);
  }
  gl_->glBindVertexArray(0);
}

}  // namespace hammer
