#pragma once

#include "map/map_document.hpp"

#include <QImage>
#include <QOpenGLFunctions_3_3_Core>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hammer {

enum class RenderMode3D {
  TexturedShaded = 0,
  TexturedLit = 1,
  Flat = 2,
  Wireframe = 3,
  LightmapGrid = 4,
};

struct GlVertex {
  float px, py, pz;
  float nx, ny, nz;
  float u, v;
  float r, g, b, a;
};

struct GlMaterialBatch {
  std::string material;
  GLuint tex_id = 0;
  bool translucent = false;
  uint32_t first_vert = 0;
  uint32_t vert_count = 0;
};

struct GlPointLightUniform {
  float pos[3];
  float radius;
  float color[3];
  float intensity;
};

class GlSceneRenderer {
 public:
  GlSceneRenderer() = default;
  ~GlSceneRenderer();

  bool initialize(QOpenGLFunctions_3_3_Core *gl);
  void shutdown();

  void sync_document(const MapDocument &doc);
  void render(const MapDocument &doc, const float mvp[16], const float cam_pos[3],
              RenderMode3D mode, int hovered_gizmo_axis);

  QImage get_material_thumbnail(const MapDocument &doc, const std::string &material);

 private:
  struct TexEntry {
    GLuint id = 0;
    int width = 128;
    int height = 128;
    bool translucent = false;
    QImage thumb;
  };

  struct CachedMdl {
    bool tried = false;
    bool valid = false;
    source_core::MdlModel mdl;
  };

  TexEntry &resolve_texture(const MapDocument &doc, const std::string &material);
  const CachedMdl &resolve_mdl(const MapDocument &doc, const std::string &model_path);
  GLuint upload_rgba_texture(const uint8_t *rgba, int w, int h, bool clamp_edge = false);
  void build_grid_vbo(double grid_size);
  void render_skybox(const MapDocument &doc, const float mvp[16], const float cam_pos[3]);
  void render_gizmo(const source_core::Vec3 &origin, double scale, const float mvp[16], int hovered_axis);

  QOpenGLFunctions_3_3_Core *gl_ = nullptr;
  GLuint mesh_prog_ = 0;
  GLuint line_prog_ = 0;

  GLuint mesh_vao_ = 0, mesh_vbo_ = 0;
  GLuint wire_vao_ = 0, wire_vbo_ = 0;
  uint32_t wire_vert_count_ = 0;

  GLuint helper_vao_ = 0, helper_vbo_ = 0;
  uint32_t helper_vert_count_ = 0;

  GLuint io_vao_ = 0, io_vbo_ = 0;
  uint32_t io_vert_count_ = 0;

  GLuint diag_vao_ = 0, diag_vbo_ = 0;
  uint32_t diag_vert_count_ = 0;

  GLuint grid_vao_ = 0, grid_vbo_ = 0;
  uint32_t grid_vert_count_ = 0;
  double built_grid_size_ = 0.0;

  GLuint dyn_vao_ = 0, dyn_vbo_ = 0;  // skybox & 3D gizmo

  std::vector<GlMaterialBatch> batches_;
  std::vector<GlPointLightUniform> lights_;
  float sun_dir_[3] = {0.35f, 0.35f, 0.86f};
  float sun_col_[3] = {1.0f, 0.96f, 0.88f};
  float amb_col_[3] = {0.36f, 0.42f, 0.50f};

  std::unordered_map<std::string, TexEntry> tex_cache_;
  std::unordered_map<std::string, CachedMdl> mdl_cache_;
  uint64_t synced_geom_rev_ = 0;
  uint64_t synced_sel_rev_ = 0;
  bool synced_show_models_ = true;
};

}  // namespace hammer
