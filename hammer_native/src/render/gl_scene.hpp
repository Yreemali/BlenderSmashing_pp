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
  void render(const float mvp[16], const float cam_pos[3], RenderMode3D mode,
              bool show_grid, double grid_size, bool show_io_links);

  // Get a QImage thumbnail for Texture Browser / Texture Bar
  QImage get_material_thumbnail(const MapDocument &doc, const std::string &material);

 private:
  struct TexEntry {
    GLuint id = 0;
    int width = 128;
    int height = 128;
    bool translucent = false;
    QImage thumb;
  };

  TexEntry &resolve_texture(const MapDocument &doc, const std::string &material);
  GLuint upload_rgba_texture(const uint8_t *rgba, int w, int h);
  void build_grid_vbo(double grid_size);

  QOpenGLFunctions_3_3_Core *gl_ = nullptr;
  GLuint mesh_prog_ = 0;
  GLuint line_prog_ = 0;

  GLuint mesh_vao_ = 0;
  GLuint mesh_vbo_ = 0;
  GLuint wire_vao_ = 0;
  GLuint wire_vbo_ = 0;
  uint32_t wire_vert_count_ = 0;

  GLuint io_vao_ = 0;
  GLuint io_vbo_ = 0;
  uint32_t io_vert_count_ = 0;

  GLuint grid_vao_ = 0;
  GLuint grid_vbo_ = 0;
  uint32_t grid_vert_count_ = 0;
  double built_grid_size_ = 0.0;

  std::vector<GlMaterialBatch> batches_;
  std::vector<GlPointLightUniform> lights_;
  float sun_dir_[3] = {0.35f, 0.35f, 0.86f};
  float sun_col_[3] = {1.0f, 0.96f, 0.88f};
  float amb_col_[3] = {0.35f, 0.40f, 0.48f};

  std::unordered_map<std::string, TexEntry> tex_cache_;
  uint64_t synced_geom_rev_ = 0;
  uint64_t synced_sel_rev_ = 0;
};

}  // namespace hammer
