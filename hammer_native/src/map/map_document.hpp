#pragma once

#include "source_core/assets.hpp"
#include "source_core/brush.hpp"
#include "source_core/check.hpp"
#include "source_core/disp.hpp"
#include "source_core/fgd.hpp"
#include "source_core/math.hpp"
#include "source_core/vmf.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hammer {

enum class ToolMode {
  Select = 0,
  Magnify,
  Camera,
  Entity,
  Block,
  TextureApply,
  Decal,
  Overlay,
  Clip,
  Vertex,
};

enum class PrimitiveType {
  Block = 0,
  Wedge,
  Cylinder,
  Spike,
  Sphere,
  Arch,
};

enum class ClipKeepMode {
  KeepFront = 0,
  KeepBack = 1,
  KeepBoth = 2,
};

enum class DispBrushMode {
  None = 0,
  PaintGeo = 1,
  PaintAlpha = 2,
};

struct FaceRef {
  int solid_index = -1;
  int side_index = -1;
  bool operator==(const FaceRef &o) const {
    return solid_index == o.solid_index && side_index == o.side_index;
  }
};

struct VertexHandle {
  int solid_index = -1;
  source_core::Vec3 pos{};
  bool is_edge_mid = false;
  source_core::Vec3 edge_a{};
  source_core::Vec3 edge_b{};
  bool selected = false;
};

struct UserVisGroup {
  int id = 1;
  std::string name;
  uint8_t r = 120, g = 180, b = 220;
  bool visible = true;
};

struct MapSolidItem {
  int id = 0;
  source_core::BrushSolid brush;
  std::map<size_t, source_core::Displacement> disps;
  int owner_entity_id = -1;  // -1 = worldspawn, >0 = brush entity ID
  int user_visgroup_id = -1;
  std::string auto_visgroup = "World Geometry";
  bool selected = false;
  bool hidden = false;
  uint8_t wire_r = 100, wire_g = 210, wire_b = 220;

  source_core::BBox bounds() const { return brush.bounds(); }
};

struct MapEntityItem {
  int id = 0;
  std::string classname = "info_player_start";
  source_core::Vec3 origin{0, 0, 0};
  source_core::Vec3 angles{0, 0, 0};
  std::vector<std::pair<std::string, std::string>> properties;
  std::vector<std::pair<std::string, std::string>> connections;
  int user_visgroup_id = -1;
  std::string auto_visgroup = "Point Entities";
  bool is_brush_entity = false;
  bool selected = false;
  bool hidden = false;

  std::string get_prop(const std::string &key, const std::string &def = "") const;
  void set_prop(const std::string &key, const std::string &val);
  source_core::BBox point_bounds() const;
};

struct DocSnapshot {
  std::vector<MapSolidItem> solids;
  std::vector<MapEntityItem> entities;
  std::vector<UserVisGroup> user_visgroups;
  int next_id = 1;
};

struct PickHit {
  bool hit = false;
  double dist = 1e30;
  int solid_index = -1;
  int side_index = -1;
  int entity_index = -1;
  source_core::Vec3 hit_point{};
  source_core::Vec3 hit_normal{0, 0, 1};
};

// Clean-room C++20 mirror of Valve Hammer's CMapDoc + CVisGroup + CHistory
class MapDocument {
 public:
  MapDocument();

  void new_map();
  bool load_vmf(const std::string &path, std::string *err = nullptr);
  bool save_vmf(const std::string &path, std::string *err = nullptr);

  // Undo / Redo (CHistory)
  void push_undo(const std::string &label = "");
  bool can_undo() const { return !undo_stack_.empty(); }
  bool can_redo() const { return !redo_stack_.empty(); }
  bool undo();
  bool redo();

  // Clipboard (Ctrl+C / Ctrl+X / Ctrl+V / Ctrl+Shift+V)
  void copy_selection();
  void cut_selection();
  void paste_clipboard();
  void paste_special(int copies, const source_core::Vec3 &move_step,
                     const source_core::Vec3 &rot_step_deg);
  bool has_clipboard() const { return !clip_solids_.empty() || !clip_entities_.empty(); }

  // Face selection & Face Edit Sheet (Shift+A)
  void clear_face_selection();
  void select_face(int solid_index, int side_index, bool add);
  bool is_face_selected(int solid_index, int side_index) const;
  source_core::BrushSide *primary_selected_face();
  void apply_face_uv(double scale_u, double scale_v, double shift_u, double shift_v,
                     double rotation, int lightmap_scale, int smoothing_groups);
  void justify_selected_faces(source_core::TextureJustify mode, int tex_w = 512, int tex_h = 512);
  void align_selected_faces(bool to_world);

  // Displacement creation & 3D sculpting
  int create_displacement_on_selected_faces(int power);
  int destroy_displacement_on_selected_faces();
  bool sculpt_displacement_at(const source_core::Vec3 &center, double radius, double strength,
                              bool raise, bool smooth, bool paint_alpha);
  int noise_selected_displacements(double min_v, double max_v);
  int subdivide_selected_displacements();
  int sew_selected_displacements();

  // Vertex manipulation (Shift+V)
  void rebuild_vertex_handles();
  void move_selected_vertices(const source_core::Vec3 &delta);
  int merge_selected_vertices();

  // Decals & Overlays (Shift+D / Shift+O)
  int create_decal_at(const source_core::Vec3 &pos, const std::string &material);
  int create_overlay_at(const source_core::Vec3 &pos, const source_core::Vec3 &normal,
                        const std::string &material);

  // VisGroups (Auto + User)
  bool is_solid_visible(const MapSolidItem &s) const;
  bool is_entity_visible(const MapEntityItem &e) const;
  void set_auto_visgroup_visible(const std::string &name, bool vis);
  bool is_auto_visgroup_visible(const std::string &name) const;
  int create_user_visgroup(const std::string &name, uint8_t r, uint8_t g, uint8_t b);
  void assign_selection_to_visgroup(int vg_id);
  void select_visgroup(const std::string &auto_name, int user_vg_id);
  size_t count_auto_visgroup(const std::string &name) const;
  size_t count_user_visgroup(int vg_id) const;

  // Selection
  void clear_selection();
  bool has_selection() const;
  source_core::BBox selection_bounds() const;
  size_t selected_count() const;
  void select_in_box_2d(double u0, double v0, double u1, double v1, int ax_u, int ax_v, bool add);

  // Brush & Entity creation
  int create_box_brush(const source_core::Vec3 &mins, const source_core::Vec3 &maxs,
                       const std::string &material);
  int create_primitive(PrimitiveType type, const source_core::Vec3 &mins,
                       const source_core::Vec3 &maxs, int sides, const std::string &material);
  int create_point_entity(const std::string &classname, const source_core::Vec3 &origin);
  void add_imported_brushes(std::vector<source_core::BrushSolid> brushes,
                            const std::string &visgroup_name = "Imported Meshes");

  // Transforms & CSG operations
  void translate_selection(const source_core::Vec3 &delta, bool lock_texture = true);
  void scale_selection(const source_core::BBox &old_box, const source_core::BBox &new_box);
  void rotate_selection(int axis, double angle_deg, const source_core::Vec3 &pivot);
  void skew_selection(int axis_move, int axis_ref, double shear_amount,
                      const source_core::Vec3 &pivot);
  void flip_selection(int axis);
  int clip_selection(const source_core::Plane &clip_plane, ClipKeepMode mode,
                     const std::string &cap_material = "TOOLS/TOOLSNODRAW");
  int make_hollow(double wall_thickness);
  int carve_selection();
  void tie_selection_to_entity(const std::string &classname);
  void move_selection_to_world();
  void duplicate_selection(const source_core::Vec3 &offset);
  void delete_selection();
  void hide_selection();
  void hide_unselected();
  void unhide_all();
  void apply_material_to_selection(const std::string &material);
  void apply_material_to_face(int solid_index, int side_index, const std::string &material);

  // Diagnostics overlays (.prt portals & .lin pointfile)
  bool load_portal_file(const std::string &prt_path);
  bool load_pointfile_file(const std::string &lin_path);

  // Picking (3D ray & 2D ortho)
  PickHit pick_ray(const source_core::Vec3 &origin, const source_core::Vec3 &dir) const;
  PickHit pick_2d(double u, double v, int ax_u, int ax_v, double tol) const;

  // Map validation (Alt+P)
  std::vector<source_core::MapProblem> check_problems() const;

  // Grid snapping
  double snap(double val) const;
  source_core::Vec3 snap_vec(const source_core::Vec3 &v) const;

  void mark_geometry_dirty() { ++geometry_revision; modified = true; }
  void mark_selection_dirty() { ++selection_revision; }

  // Public state
  std::string file_path;
  std::string skyname = "sky_day01_01";
  std::vector<std::pair<std::string, std::string>> world_properties;
  std::vector<MapSolidItem> solids;
  std::vector<MapEntityItem> entities;
  std::vector<UserVisGroup> user_visgroups;
  std::map<std::string, bool> auto_visgroups;

  // Diagnostics geometry
  std::vector<std::vector<source_core::Vec3>> portal_windings;
  std::vector<source_core::Vec3> pointfile_pts;

  // Shared 3D camera state (rendered as camera frustum in all 2D viewports!)
  source_core::Vec3 cam_pos{-380.0, -380.0, 260.0};
  double cam_yaw_deg = 45.0;
  double cam_pitch_deg = -25.0;

  int next_id = 1;
  double grid_size = 16.0;
  bool snap_to_grid = true;
  bool texture_lock = true;
  bool show_2d_grid = true;
  bool show_3d_grid = true;
  bool show_models = true;
  bool show_helpers = true;
  bool show_io_links = true;
  bool show_portals = false;
  bool show_pointfile = true;
  bool cordon_active = false;
  source_core::BBox cordon_box{{-1024, -1024, -512}, {1024, 1024, 1024}};
  bool modified = false;
  uint64_t geometry_revision = 1;
  uint64_t selection_revision = 1;

  std::string current_material = "DEV/DEV_MEASUREGENERIC01B";
  std::string current_entity_class = "info_player_start";
  ToolMode active_tool = ToolMode::Select;
  PrimitiveType active_primitive = PrimitiveType::Block;
  int primitive_faces = 8;
  double last_brush_z0 = 0.0;
  double last_brush_z1 = 128.0;
  ClipKeepMode clip_keep_mode = ClipKeepMode::KeepBoth;

  // Live previews shared across 2D & 3D viewports
  bool has_block_preview = false;
  source_core::BBox block_preview_box;
  bool has_clip_preview = false;
  source_core::Vec3 clip_p0{}, clip_p1{};
  int clip_axis_u = 0, clip_axis_v = 1;

  // Stage 2: Face selection, Displacement sculpt brush, & Vertex Tool handles
  std::vector<FaceRef> selected_faces;
  DispBrushMode disp_brush_mode = DispBrushMode::None;
  double disp_brush_radius = 96.0;
  double disp_brush_strength = 12.0;
  bool has_disp_cursor = false;
  source_core::Vec3 disp_cursor_pos{};
  source_core::Vec3 disp_cursor_normal{0, 0, 1};
  std::vector<VertexHandle> vertex_handles;

  source_core::AssetManager assets;
  source_core::FgdDatabase fgd;
  void auto_mount_game_assets();

 private:
  static std::string classify_solid_visgroup(const source_core::BrushSolid &b,
                                             const std::string &owner_cls,
                                             bool has_disp);
  static std::string classify_entity_visgroup(const std::string &cls, bool is_brush);
  void assign_solid_wire_color(MapSolidItem &item) const;
  source_core::VmfDocument build_vmf_document() const;
  void transform_selected_brush_planes(const std::function<source_core::Vec3(const source_core::Vec3 &)> &fn,
                                       bool invert_winding = false);

  std::deque<DocSnapshot> undo_stack_;
  std::deque<DocSnapshot> redo_stack_;
  std::vector<MapSolidItem> clip_solids_;
  std::vector<MapEntityItem> clip_entities_;
};

}  // namespace hammer
