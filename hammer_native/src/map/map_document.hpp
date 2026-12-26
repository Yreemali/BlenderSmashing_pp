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
  Camera,
  Entity,
  Block,
  TextureApply,
  Clip,
  Vertex,
};

enum class ClipKeepMode {
  KeepFront = 0,
  KeepBack = 1,
  KeepBoth = 2,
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
  // Side index -> Displacement (if side has dispinfo)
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
  int solid_index = -1;   // index into MapDocument::solids
  int side_index = -1;    // face index on brush
  int entity_index = -1;  // index into MapDocument::entities (for point entities)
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

  // VisGroups (Auto + User)
  bool is_solid_visible(const MapSolidItem &s) const;
  bool is_entity_visible(const MapEntityItem &e) const;
  void set_auto_visgroup_visible(const std::string &name, bool vis);
  bool is_auto_visgroup_visible(const std::string &name) const;
  int create_user_visgroup(const std::string &name, uint8_t r, uint8_t g, uint8_t b);
  void assign_selection_to_visgroup(int vg_id);

  // Selection
  void clear_selection();
  bool has_selection() const;
  source_core::BBox selection_bounds() const;
  size_t selected_count() const;

  // Editing operations (CSG / native half-space planes)
  int create_box_brush(const source_core::Vec3 &mins, const source_core::Vec3 &maxs,
                       const std::string &material);
  int create_point_entity(const std::string &classname, const source_core::Vec3 &origin);
  void add_imported_brushes(std::vector<source_core::BrushSolid> brushes,
                            const std::string &visgroup_name = "Imported Meshes");
  void translate_selection(const source_core::Vec3 &delta, bool lock_texture = true);
  void scale_selection(const source_core::BBox &old_box, const source_core::BBox &new_box);
  int clip_selection(const source_core::Plane &clip_plane, ClipKeepMode mode,
                     const std::string &cap_material = "TOOLS/TOOLSNODRAW");
  void tie_selection_to_entity(const std::string &classname);
  void move_selection_to_world();
  void duplicate_selection(const source_core::Vec3 &offset);
  void delete_selection();
  void hide_selection();
  void unhide_all();
  void apply_material_to_selection(const std::string &material);
  void apply_material_to_face(int solid_index, int side_index, const std::string &material);

  // Picking (3D ray & 2D ortho)
  PickHit pick_ray(const source_core::Vec3 &origin, const source_core::Vec3 &dir) const;
  PickHit pick_2d(double u, double v, int ax_u, int ax_v, double tol) const;

  // Map validation (Alt+P)
  std::vector<source_core::MapProblem> check_problems() const;

  // Grid snapping
  double snap(double val) const;
  source_core::Vec3 snap_vec(const source_core::Vec3 &v) const;

  // Dirty notification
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

  int next_id = 1;
  double grid_size = 16.0;
  bool snap_to_grid = true;
  bool texture_lock = true;
  bool modified = false;
  uint64_t geometry_revision = 1;
  uint64_t selection_revision = 1;

  std::string current_material = "DEV/DEV_MEASUREGENERIC01B";
  std::string current_entity_class = "info_player_start";
  ToolMode active_tool = ToolMode::Select;
  ClipKeepMode clip_keep_mode = ClipKeepMode::KeepBoth;

  // Live block-creation / clip-tool preview state shared across 2D & 3D viewports
  bool has_block_preview = false;
  source_core::BBox block_preview_box;
  bool has_clip_preview = false;
  source_core::Vec3 clip_p0{}, clip_p1{};
  int clip_axis_u = 0, clip_axis_v = 1;

  // Mounted Source Engine assets (VPK, GMA, loose game dirs)
  source_core::AssetManager assets;
  void auto_mount_game_assets();

 private:
  static std::string classify_solid_visgroup(const source_core::BrushSolid &b,
                                             const std::string &owner_cls,
                                             bool has_disp);
  static std::string classify_entity_visgroup(const std::string &cls, bool is_brush);
  void assign_solid_wire_color(MapSolidItem &item) const;
  source_core::VmfDocument build_vmf_document() const;

  std::deque<DocSnapshot> undo_stack_;
  std::deque<DocSnapshot> redo_stack_;
};

}  // namespace hammer
