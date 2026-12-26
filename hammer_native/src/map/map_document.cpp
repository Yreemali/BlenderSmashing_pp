#include "map/map_document.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace source_core;

namespace hammer {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool ray_aabb(const Vec3 &orig, const Vec3 &dir, const BBox &bb, double &t_hit) {
  if (!bb.valid()) return false;
  double tmin = 0.0, tmax = 1e30;
  for (int a = 0; a < 3; ++a) {
    double o = (a == 0) ? orig.x : (a == 1 ? orig.y : orig.z);
    double d = (a == 0) ? dir.x : (a == 1 ? dir.y : dir.z);
    double mn = (a == 0) ? bb.mins.x : (a == 1 ? bb.mins.y : bb.mins.z);
    double mx = (a == 0) ? bb.maxs.x : (a == 1 ? bb.maxs.y : bb.maxs.z);
    if (std::abs(d) < 1e-9) {
      if (o < mn || o > mx) return false;
    } else {
      double inv = 1.0 / d;
      double t0 = (mn - o) * inv;
      double t1 = (mx - o) * inv;
      if (t0 > t1) std::swap(t0, t1);
      tmin = std::max(tmin, t0);
      tmax = std::min(tmax, t1);
      if (tmax < tmin) return false;
    }
  }
  t_hit = tmin;
  return true;
}

bool ray_tri(const Vec3 &o, const Vec3 &d, const Vec3 &v0, const Vec3 &v1, const Vec3 &v2,
             double &out_t) {
  Vec3 e1 = v1 - v0;
  Vec3 e2 = v2 - v0;
  Vec3 p = d.cross(e2);
  double det = e1.dot(p);
  if (std::abs(det) < 1e-9) return false;
  double inv = 1.0 / det;
  Vec3 tvec = o - v0;
  double u = tvec.dot(p) * inv;
  if (u < -1e-5 || u > 1.00001) return false;
  Vec3 q = tvec.cross(e1);
  double v = d.dot(q) * inv;
  if (v < -1e-5 || u + v > 1.00001) return false;
  double t = e2.dot(q) * inv;
  if (t > 1e-4) {
    out_t = t;
    return true;
  }
  return false;
}

}  // namespace

std::string MapEntityItem::get_prop(const std::string &key, const std::string &def) const {
  std::string lk = to_lower(key);
  for (const auto &kv : properties) {
    if (to_lower(kv.first) == lk) return kv.second;
  }
  return def;
}

void MapEntityItem::set_prop(const std::string &key, const std::string &val) {
  std::string lk = to_lower(key);
  for (auto &kv : properties) {
    if (to_lower(kv.first) == lk) {
      kv.second = val;
      if (lk == "classname") classname = val;
      if (lk == "origin") { std::istringstream iss(val); iss >> origin.x >> origin.y >> origin.z; }
      if (lk == "angles") { std::istringstream iss(val); iss >> angles.x >> angles.y >> angles.z; }
      return;
    }
  }
  properties.emplace_back(key, val);
  if (lk == "classname") classname = val;
  if (lk == "origin") { std::istringstream iss(val); iss >> origin.x >> origin.y >> origin.z; }
  if (lk == "angles") { std::istringstream iss(val); iss >> angles.x >> angles.y >> angles.z; }
}

BBox MapEntityItem::point_bounds() const {
  double half = 16.0;
  std::string lc = to_lower(classname);
  if (lc.rfind("info_player_", 0) == 0) {
    return {{origin.x - 16, origin.y - 16, origin.z},
            {origin.x + 16, origin.y + 16, origin.z + 72}};
  }
  if (lc.rfind("light", 0) == 0) half = 12.0;
  else if (lc.rfind("prop_", 0) == 0) half = 24.0;
  return {{origin.x - half, origin.y - half, origin.z - half},
          {origin.x + half, origin.y + half, origin.z + half}};
}

MapDocument::MapDocument() {
  static const char *kAutoGroups[] = {
      "World Geometry", "Func Detail", "Displacements", "Water",
      "Tool Brushes/Skybox", "Tool Brushes/Nodraw", "Tool Brushes/Clip",
      "Tool Brushes/Hint & Skip", "Tool Brushes/Trigger",
      "Entities/Brush Entities", "Entities/Lights", "Entities/Props",
      "Entities/Point Entities",
  };
  for (const char *g : kAutoGroups) auto_visgroups[g] = true;
  auto_mount_game_assets();
  new_map();
}

void MapDocument::auto_mount_game_assets() {
  namespace fs = std::filesystem;
  const char *home = std::getenv("HOME");
  std::vector<fs::path> roots;
  if (home) {
    fs::path h(home);
    roots.push_back(h / ".local/share/Steam/steamapps/common/GarrysMod/garrysmod");
    roots.push_back(h / ".local/share/Steam/steamapps/common/GarrysMod/sourceengine");
    roots.push_back(h / ".local/share/Steam/steamapps/common/Half-Life 2/hl2");
    roots.push_back(h / ".local/share/Steam/steamapps/common/Counter-Strike Source/cstrike");
    roots.push_back(h / ".steam/steam/steamapps/common/GarrysMod/garrysmod");
  }
  for (const auto &r : roots) {
    if (!fs::exists(r)) continue;
    assets.add_search_dir(r.string());
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(r, ec)) {
      if (!entry.is_regular_file()) continue;
      std::string fn = entry.path().filename().string();
      if (fn.size() >= 8 && fn.substr(fn.size() - 8) == "_dir.vpk") {
        assets.add_vpk(entry.path().string());
      }
    }
    // Auto-load FGD files if present (garrysmod.fgd / halflife2.fgd / base.fgd)
    for (const char *fgd_rel : {"../bin/garrysmod.fgd", "../bin/halflife2.fgd", "../bin/base.fgd"}) {
      fs::path fp = r / fgd_rel;
      if (fs::exists(fp)) {
        fgd.load_file(fp.string());
      }
    }
  }
}

std::string MapDocument::classify_solid_visgroup(const BrushSolid &b, const std::string &owner_cls,
                                                 bool has_disp) {
  if (has_disp) return "Displacements";
  std::string lc = to_lower(owner_cls);
  if (lc == "func_detail") return "Func Detail";
  if (lc.rfind("trigger_", 0) == 0) return "Tool Brushes/Trigger";
  if (!lc.empty()) return "Entities/Brush Entities";

  bool all_sky = !b.sides.empty();
  bool all_nodraw = !b.sides.empty();
  bool any_clip = false, any_hint = false, any_water = false, any_trigger = false;
  for (const auto &s : b.sides) {
    std::string m = to_lower(s.material);
    if (m.find("skybox") == std::string::npos) all_sky = false;
    if (m.find("nodraw") == std::string::npos) all_nodraw = false;
    if (m.find("clip") != std::string::npos) any_clip = true;
    if (m.find("toolshint") != std::string::npos || m.find("toolsskip") != std::string::npos) any_hint = true;
    if (m.find("water") != std::string::npos) any_water = true;
    if (m.find("trigger") != std::string::npos) any_trigger = true;
  }
  if (all_sky) return "Tool Brushes/Skybox";
  if (any_hint) return "Tool Brushes/Hint & Skip";
  if (any_trigger) return "Tool Brushes/Trigger";
  if (any_clip) return "Tool Brushes/Clip";
  if (any_water) return "Water";
  if (all_nodraw) return "Tool Brushes/Nodraw";
  return "World Geometry";
}

std::string MapDocument::classify_entity_visgroup(const std::string &cls, bool is_brush) {
  std::string lc = to_lower(cls);
  if (lc == "func_detail") return "Func Detail";
  if (lc.rfind("trigger_", 0) == 0) return "Tool Brushes/Trigger";
  if (is_brush) return "Entities/Brush Entities";
  if (lc.rfind("light", 0) == 0) return "Entities/Lights";
  if (lc.rfind("prop_", 0) == 0) return "Entities/Props";
  return "Entities/Point Entities";
}

void MapDocument::assign_solid_wire_color(MapSolidItem &item) const {
  if (item.auto_visgroup == "Tool Brushes/Skybox") { item.wire_r = 90; item.wire_g = 175; item.wire_b = 255; }
  else if (item.auto_visgroup == "Tool Brushes/Clip") { item.wire_r = 235; item.wire_g = 70; item.wire_b = 70; }
  else if (item.auto_visgroup == "Tool Brushes/Trigger") { item.wire_r = 240; item.wire_g = 155; item.wire_b = 45; }
  else if (item.auto_visgroup == "Tool Brushes/Hint & Skip") { item.wire_r = 120; item.wire_g = 235; item.wire_b = 120; }
  else if (item.auto_visgroup == "Water") { item.wire_r = 70; item.wire_g = 150; item.wire_b = 245; }
  else if (item.auto_visgroup == "Func Detail") { item.wire_r = 120; item.wire_g = 225; item.wire_b = 165; }
  else if (item.auto_visgroup == "Entities/Brush Entities") { item.wire_r = 210; item.wire_g = 135; item.wire_b = 245; }
  else if (item.auto_visgroup == "Displacements") { item.wire_r = 185; item.wire_g = 220; item.wire_b = 110; }
  else { item.wire_r = 100; item.wire_g = 205; item.wire_b = 215; }
}

void MapDocument::new_map() {
  file_path.clear();
  solids.clear();
  entities.clear();
  user_visgroups.clear();
  portal_windings.clear();
  pointfile_pts.clear();
  undo_stack_.clear();
  redo_stack_.clear();
  next_id = 1;
  skyname = "sky_day01_01";
  world_properties = {
      {"mapversion", "1"},
      {"classname", "worldspawn"},
      {"skyname", skyname},
      {"maxpropscreenwidth", "-1"},
      {"detailvbsp", "detail.vbsp"},
      {"detailmaterial", "detail/detailsprites"},
  };

  create_box_brush({-512, -512, -32}, {512, 512, 0}, "DEV/DEV_MEASUREGENERIC01B");
  create_point_entity("info_player_start", {0, 0, 16});
  int env_idx = create_point_entity("light_environment", {0, 0, 256});
  if (env_idx >= 0) {
    entities[static_cast<size_t>(env_idx)].set_prop("_light", "255 245 225 400");
    entities[static_cast<size_t>(env_idx)].set_prop("_ambient", "140 165 205 180");
    entities[static_cast<size_t>(env_idx)].set_prop("pitch", "-45");
    entities[static_cast<size_t>(env_idx)].set_prop("angles", "0 225 0");
  }
  clear_selection();
  modified = false;
  ++geometry_revision;
}

bool MapDocument::load_vmf(const std::string &path, std::string *err) {
  std::string lerr;
  VmfDocument doc = VmfDocument::load_file(path, &lerr);
  if (!lerr.empty() || doc.blocks.empty()) {
    if (err) *err = lerr.empty() ? "Empty or invalid VMF" : lerr;
    return false;
  }

  solids.clear();
  entities.clear();
  user_visgroups.clear();
  portal_windings.clear();
  pointfile_pts.clear();
  undo_stack_.clear();
  redo_stack_.clear();
  next_id = 1;
  file_path = path;
  world_properties.clear();

  if (const auto *vgs = doc.find_block("visgroups")) {
    for (const auto *vg : vgs->find_children("visgroup")) {
      UserVisGroup u{};
      if (auto n = vg->get_property("name")) u.name = *n;
      if (auto idp = vg->get_property("visgroupid")) u.id = std::atoi(idp->c_str());
      if (auto col = vg->get_property("color")) {
        int r = 120, g = 180, b = 220;
        std::istringstream iss(*col);
        if (iss >> r >> g >> b) {
          u.r = static_cast<uint8_t>(std::clamp(r, 0, 255));
          u.g = static_cast<uint8_t>(std::clamp(g, 0, 255));
          u.b = static_cast<uint8_t>(std::clamp(b, 0, 255));
        }
      }
      user_visgroups.push_back(u);
      next_id = std::max(next_id, u.id + 1);
    }
  }

  auto extract_visgroup_id = [](const VmfBlock &blk) -> int {
    if (const auto *ed = blk.find_child("editor")) {
      if (auto vgid = ed->get_property("visgroupid")) return std::atoi(vgid->c_str());
    }
    return -1;
  };

  auto load_solid_block = [&](const VmfBlock &sblk, int owner_ent_id, const std::string &owner_cls) {
    BrushSolid bs;
    if (!BrushSolid::from_vmf(sblk, bs)) return;
    MapSolidItem item{};
    item.id = (bs.id > 0) ? bs.id : next_id++;
    next_id = std::max(next_id, item.id + 1);
    item.owner_entity_id = owner_ent_id;
    item.user_visgroup_id = extract_visgroup_id(sblk);

    auto vmf_sides = sblk.find_children("side");
    for (size_t si = 0; si < std::min(vmf_sides.size(), bs.sides.size()); ++si) {
      next_id = std::max(next_id, bs.sides[si].id + 1);
      if (const auto *db = vmf_sides[si]->find_child("dispinfo")) {
        Displacement disp;
        if (Displacement::from_vmf(*db, disp)) {
          item.disps[si] = std::move(disp);
          bs.sides[si].has_dispinfo = true;
        }
      }
    }
    item.auto_visgroup = classify_solid_visgroup(bs, owner_cls, !item.disps.empty());
    item.brush = std::move(bs);
    assign_solid_wire_color(item);
    solids.push_back(std::move(item));
  };

  if (const auto *world = doc.find_block("world")) {
    for (const auto &p : world->properties) {
      if (p.key == "id") continue;
      world_properties.emplace_back(p.key, p.value);
      if (p.key == "skyname") skyname = p.value;
    }
    for (const auto *sblk : world->find_children("solid")) {
      load_solid_block(*sblk, -1, "");
    }
  }

  for (const auto *ent : doc.find_blocks("entity")) {
    MapEntityItem ei{};
    if (auto idp = ent->get_property("id")) ei.id = std::atoi(idp->c_str());
    if (ei.id <= 0) ei.id = next_id++;
    next_id = std::max(next_id, ei.id + 1);
    ei.user_visgroup_id = extract_visgroup_id(*ent);
    for (const auto &p : ent->properties) {
      if (p.key == "id") continue;
      ei.properties.emplace_back(p.key, p.value);
      std::string lk = to_lower(p.key);
      if (lk == "classname") ei.classname = p.value;
      else if (lk == "origin") { std::istringstream iss(p.value); iss >> ei.origin.x >> ei.origin.y >> ei.origin.z; }
      else if (lk == "angles") { std::istringstream iss(p.value); iss >> ei.angles.x >> ei.angles.y >> ei.angles.z; }
    }
    if (const auto *conns = ent->find_child("connections")) {
      for (const auto &cp : conns->properties) ei.connections.emplace_back(cp.key, cp.value);
    }
    auto ent_solids = ent->find_children("solid");
    ei.is_brush_entity = !ent_solids.empty();
    ei.auto_visgroup = classify_entity_visgroup(ei.classname, ei.is_brush_entity);
    for (const auto *sblk : ent_solids) {
      load_solid_block(*sblk, ei.id, ei.classname);
    }
    entities.push_back(std::move(ei));
  }

  // Auto-load adjacent .lin pointfile if a leak exists
  std::filesystem::path lin_p(path);
  lin_p.replace_extension(".lin");
  if (std::filesystem::exists(lin_p)) {
    load_pointfile_file(lin_p.string());
  }

  modified = false;
  ++geometry_revision;
  ++selection_revision;
  return true;
}

VmfDocument MapDocument::build_vmf_document() const {
  VmfDocument doc;

  VmfBlock vi{"versioninfo", {}, {}};
  vi.set_property("editorversion", "400");
  vi.set_property("editorbuild", "8900");
  vi.set_property("mapversion", "1");
  vi.set_property("formatversion", "100");
  vi.set_property("prefab", "0");
  doc.blocks.push_back(std::move(vi));

  VmfBlock vgs{"visgroups", {}, {}};
  for (const auto &ug : user_visgroups) {
    VmfBlock g{"visgroup", {}, {}};
    g.set_property("name", ug.name);
    g.set_property("visgroupid", std::to_string(ug.id));
    g.set_property("color", std::to_string(ug.r) + " " + std::to_string(ug.g) + " " + std::to_string(ug.b));
    vgs.children.push_back(std::move(g));
  }
  doc.blocks.push_back(std::move(vgs));

  auto serialize_solid = [](const MapSolidItem &s) -> VmfBlock {
    VmfBlock sb = s.brush.to_vmf();
    sb.set_property("id", std::to_string(s.id));
    size_t si = 0;
    for (auto &ch : sb.children) {
      if (ch.name == "side") {
        auto it = s.disps.find(si);
        if (it != s.disps.end()) ch.children.push_back(it->second.to_vmf());
        ++si;
      }
    }
    VmfBlock ed{"editor", {}, {}};
    ed.set_property("color", std::to_string(s.wire_r) + " " + std::to_string(s.wire_g) + " " + std::to_string(s.wire_b));
    if (s.user_visgroup_id > 0) ed.set_property("visgroupid", std::to_string(s.user_visgroup_id));
    ed.set_property("visgroupshown", "1");
    ed.set_property("visgroupautoshown", "1");
    sb.children.push_back(std::move(ed));
    return sb;
  };

  VmfBlock world{"world", {}, {}};
  world.set_property("id", "1");
  bool has_cls = false;
  for (const auto &kv : world_properties) {
    world.set_property(kv.first, kv.second);
    if (kv.first == "classname") has_cls = true;
  }
  if (!has_cls) world.set_property("classname", "worldspawn");
  for (const auto &s : solids) {
    if (s.owner_entity_id < 0) world.children.push_back(serialize_solid(s));
  }
  doc.blocks.push_back(std::move(world));

  for (const auto &e : entities) {
    VmfBlock eb{"entity", {}, {}};
    eb.set_property("id", std::to_string(e.id));
    for (const auto &kv : e.properties) eb.set_property(kv.first, kv.second);
    if (!e.connections.empty()) {
      VmfBlock conns{"connections", {}, {}};
      for (const auto &cp : e.connections) conns.properties.push_back({cp.first, cp.second});
      eb.children.push_back(std::move(conns));
    }
    if (e.is_brush_entity) {
      for (const auto &s : solids) {
        if (s.owner_entity_id == e.id) eb.children.push_back(serialize_solid(s));
      }
    }
    VmfBlock ed{"editor", {}, {}};
    ed.set_property("color", "220 30 220");
    if (e.user_visgroup_id > 0) ed.set_property("visgroupid", std::to_string(e.user_visgroup_id));
    ed.set_property("visgroupshown", "1");
    ed.set_property("visgroupautoshown", "1");
    eb.children.push_back(std::move(ed));
    doc.blocks.push_back(std::move(eb));
  }
  return doc;
}

bool MapDocument::save_vmf(const std::string &path, std::string *err) {
  VmfDocument doc = build_vmf_document();
  if (!doc.save_file(path, err)) return false;
  file_path = path;
  modified = false;
  return true;
}

void MapDocument::push_undo(const std::string &) {
  undo_stack_.push_back({solids, entities, user_visgroups, next_id});
  if (undo_stack_.size() > 64) undo_stack_.pop_front();
  redo_stack_.clear();
}

bool MapDocument::undo() {
  if (undo_stack_.empty()) return false;
  redo_stack_.push_back({solids, entities, user_visgroups, next_id});
  auto prev = std::move(undo_stack_.back());
  undo_stack_.pop_back();
  solids = std::move(prev.solids);
  entities = std::move(prev.entities);
  user_visgroups = std::move(prev.user_visgroups);
  next_id = prev.next_id;
  mark_geometry_dirty();
  mark_selection_dirty();
  return true;
}

bool MapDocument::redo() {
  if (redo_stack_.empty()) return false;
  undo_stack_.push_back({solids, entities, user_visgroups, next_id});
  auto nxt = std::move(redo_stack_.back());
  redo_stack_.pop_back();
  solids = std::move(nxt.solids);
  entities = std::move(nxt.entities);
  user_visgroups = std::move(nxt.user_visgroups);
  next_id = nxt.next_id;
  mark_geometry_dirty();
  mark_selection_dirty();
  return true;
}

void MapDocument::copy_selection() {
  clip_solids_.clear();
  clip_entities_.clear();
  for (const auto &s : solids) if (s.selected && is_solid_visible(s)) clip_solids_.push_back(s);
  for (const auto &e : entities) if (!e.is_brush_entity && e.selected && is_entity_visible(e)) clip_entities_.push_back(e);
}

void MapDocument::cut_selection() {
  copy_selection();
  delete_selection();
}

void MapDocument::paste_clipboard() {
  if (!has_clipboard()) return;
  push_undo("Paste");
  clear_selection();
  for (auto s : clip_solids_) {
    s.id = next_id++;
    s.brush.id = s.id;
    for (auto &sd : s.brush.sides) sd.id = next_id++;
    s.selected = true;
    solids.push_back(std::move(s));
  }
  for (auto e : clip_entities_) {
    e.id = next_id++;
    e.selected = true;
    entities.push_back(std::move(e));
  }
  translate_selection({grid_size, grid_size, 0}, texture_lock);
  mark_selection_dirty();
}

bool MapDocument::is_auto_visgroup_visible(const std::string &name) const {
  auto it = auto_visgroups.find(name);
  return (it == auto_visgroups.end()) ? true : it->second;
}

void MapDocument::set_auto_visgroup_visible(const std::string &name, bool vis) {
  auto_visgroups[name] = vis;
  ++geometry_revision;
}

bool MapDocument::is_solid_visible(const MapSolidItem &s) const {
  if (s.hidden) return false;
  if (!is_auto_visgroup_visible(s.auto_visgroup)) return false;
  if (s.user_visgroup_id > 0) {
    for (const auto &ug : user_visgroups) {
      if (ug.id == s.user_visgroup_id && !ug.visible) return false;
    }
  }
  return true;
}

bool MapDocument::is_entity_visible(const MapEntityItem &e) const {
  if (e.hidden) return false;
  if (!is_auto_visgroup_visible(e.auto_visgroup)) return false;
  if (e.user_visgroup_id > 0) {
    for (const auto &ug : user_visgroups) {
      if (ug.id == e.user_visgroup_id && !ug.visible) return false;
    }
  }
  return true;
}

int MapDocument::create_user_visgroup(const std::string &name, uint8_t r, uint8_t g, uint8_t b) {
  UserVisGroup ug{next_id++, name, r, g, b, true};
  user_visgroups.push_back(ug);
  modified = true;
  return ug.id;
}

void MapDocument::assign_selection_to_visgroup(int vg_id) {
  push_undo("Assign VisGroup");
  for (auto &s : solids) if (s.selected) s.user_visgroup_id = vg_id;
  for (auto &e : entities) if (e.selected) e.user_visgroup_id = vg_id;
  mark_geometry_dirty();
}

void MapDocument::select_visgroup(const std::string &auto_name, int user_vg_id) {
  clear_selection();
  for (auto &s : solids) {
    if (!is_solid_visible(s)) continue;
    if ((!auto_name.empty() && s.auto_visgroup == auto_name) ||
        (user_vg_id > 0 && s.user_visgroup_id == user_vg_id)) {
      s.selected = true;
    }
  }
  for (auto &e : entities) {
    if (e.is_brush_entity || !is_entity_visible(e)) continue;
    if ((!auto_name.empty() && e.auto_visgroup == auto_name) ||
        (user_vg_id > 0 && e.user_visgroup_id == user_vg_id)) {
      e.selected = true;
    }
  }
  mark_selection_dirty();
}

size_t MapDocument::count_auto_visgroup(const std::string &name) const {
  size_t c = 0;
  for (const auto &s : solids) if (s.auto_visgroup == name) ++c;
  for (const auto &e : entities) if (!e.is_brush_entity && e.auto_visgroup == name) ++c;
  return c;
}

size_t MapDocument::count_user_visgroup(int vg_id) const {
  size_t c = 0;
  for (const auto &s : solids) if (s.user_visgroup_id == vg_id) ++c;
  for (const auto &e : entities) if (!e.is_brush_entity && e.user_visgroup_id == vg_id) ++c;
  return c;
}

void MapDocument::clear_selection() {
  for (auto &s : solids) s.selected = false;
  for (auto &e : entities) e.selected = false;
  mark_selection_dirty();
}

bool MapDocument::has_selection() const {
  for (const auto &s : solids) if (s.selected && is_solid_visible(s)) return true;
  for (const auto &e : entities) if (!e.is_brush_entity && e.selected && is_entity_visible(e)) return true;
  return false;
}

size_t MapDocument::selected_count() const {
  size_t c = 0;
  for (const auto &s : solids) if (s.selected && is_solid_visible(s)) ++c;
  for (const auto &e : entities) if (!e.is_brush_entity && e.selected && is_entity_visible(e)) ++c;
  return c;
}

BBox MapDocument::selection_bounds() const {
  BBox bb;
  for (const auto &s : solids) {
    if (s.selected && is_solid_visible(s)) {
      BBox sb = s.bounds();
      if (sb.valid()) { bb.expand(sb.mins); bb.expand(sb.maxs); }
    }
  }
  for (const auto &e : entities) {
    if (!e.is_brush_entity && e.selected && is_entity_visible(e)) {
      BBox eb = e.point_bounds();
      bb.expand(eb.mins);
      bb.expand(eb.maxs);
    }
  }
  return bb;
}

void MapDocument::select_in_box_2d(double u0, double v0, double u1, double v1,
                                   int ax_u, int ax_v, bool add) {
  double lo_u = std::min(u0, u1), hi_u = std::max(u0, u1);
  double lo_v = std::min(v0, v1), hi_v = std::max(v0, v1);
  auto get_c = [](const Vec3 &p, int ax) -> double { return (ax == 0) ? p.x : (ax == 1 ? p.y : p.z); };
  if (!add) clear_selection();
  for (auto &s : solids) {
    if (!is_solid_visible(s)) continue;
    BBox bb = s.bounds();
    if (!bb.valid()) continue;
    double su0 = get_c(bb.mins, ax_u), su1 = get_c(bb.maxs, ax_u);
    double sv0 = get_c(bb.mins, ax_v), sv1 = get_c(bb.maxs, ax_v);
    if (su0 >= lo_u && su1 <= hi_u && sv0 >= lo_v && sv1 <= hi_v) s.selected = true;
  }
  for (auto &e : entities) {
    if (e.is_brush_entity || !is_entity_visible(e)) continue;
    double eu = get_c(e.origin, ax_u), ev = get_c(e.origin, ax_v);
    if (eu >= lo_u && eu <= hi_u && ev >= lo_v && ev <= hi_v) e.selected = true;
  }
  mark_selection_dirty();
}

double MapDocument::snap(double val) const {
  if (!snap_to_grid || grid_size <= 0.0) return val;
  return std::round(val / grid_size) * grid_size;
}

Vec3 MapDocument::snap_vec(const Vec3 &v) const {
  return {snap(v.x), snap(v.y), snap(v.z)};
}

int MapDocument::create_box_brush(const Vec3 &mins, const Vec3 &maxs, const std::string &material) {
  Vec3 lo{std::min(mins.x, maxs.x), std::min(mins.y, maxs.y), std::min(mins.z, maxs.z)};
  Vec3 hi{std::max(mins.x, maxs.x), std::max(mins.y, maxs.y), std::max(mins.z, maxs.z)};
  if (hi.x - lo.x < 1.0) hi.x = lo.x + std::max(8.0, grid_size);
  if (hi.y - lo.y < 1.0) hi.y = lo.y + std::max(8.0, grid_size);
  if (hi.z - lo.z < 1.0) hi.z = lo.z + std::max(8.0, grid_size);
  last_brush_z0 = lo.z;
  last_brush_z1 = hi.z;

  int sid = next_id++;
  int first_side = next_id;
  next_id += 6;
  MapSolidItem item{};
  item.id = sid;
  item.brush = BrushSolid::create_box(lo, hi, material, sid, first_side);
  item.auto_visgroup = classify_solid_visgroup(item.brush, "", false);
  assign_solid_wire_color(item);
  solids.push_back(std::move(item));
  mark_geometry_dirty();
  return static_cast<int>(solids.size()) - 1;
}

int MapDocument::create_primitive(PrimitiveType type, const Vec3 &mins, const Vec3 &maxs,
                                  int sides, const std::string &material) {
  if (type == PrimitiveType::Block) {
    return create_box_brush(mins, maxs, material);
  }
  Vec3 lo{std::min(mins.x, maxs.x), std::min(mins.y, maxs.y), std::min(mins.z, maxs.z)};
  Vec3 hi{std::max(mins.x, maxs.x), std::max(mins.y, maxs.y), std::max(mins.z, maxs.z)};
  if (hi.x - lo.x < 2.0) hi.x = lo.x + std::max(16.0, grid_size);
  if (hi.y - lo.y < 2.0) hi.y = lo.y + std::max(16.0, grid_size);
  if (hi.z - lo.z < 2.0) hi.z = lo.z + std::max(16.0, grid_size);
  last_brush_z0 = lo.z;
  last_brush_z1 = hi.z;

  Vec3 cen = (lo + hi) * 0.5;
  Vec3 rad = (hi - lo) * 0.5;
  int n_sides = std::clamp(sides, 3, 32);

  BrushSolid bs;
  bs.id = next_id++;
  auto add_plane_side = [&](const Vec3 &n_raw, double dist) {
    Vec3 n = n_raw.normalized();
    if (n.length_sq() < 1e-6) return;
    BrushSide sd{};
    sd.id = next_id++;
    sd.plane = {n, dist};
    sd.material = material;
    sd.uv.align_to_world(n);
    bs.sides.push_back(sd);
  };

  if (type == PrimitiveType::Wedge) {
    bs = BrushSolid::create_box(lo, hi, material, bs.id, next_id);
    next_id += 6;
    Vec3 n = Vec3{-(hi.z - lo.z), 0.0, hi.x - lo.x}.normalized();
    bs.clip_by_plane({n, n.dot({lo.x, lo.y, lo.z})}, material);
  } else if (type == PrimitiveType::Cylinder) {
    add_plane_side({0, 0, 1}, hi.z);
    add_plane_side({0, 0, -1}, -lo.z);
    for (int i = 0; i < n_sides; ++i) {
      double a0 = 2.0 * kPi * i / n_sides;
      double a1 = 2.0 * kPi * ((i + 1) % n_sides) / n_sides;
      Vec3 p0{cen.x + rad.x * std::cos(a0), cen.y + rad.y * std::sin(a0), lo.z};
      Vec3 p1{cen.x + rad.x * std::cos(a1), cen.y + rad.y * std::sin(a1), lo.z};
      Vec3 p2{p0.x, p0.y, hi.z};
      Plane pl = Plane::from_points(p0, p1, p2);
      if (pl.normal.dot(p0 - cen) < 0.0) { pl.normal = pl.normal * -1.0; pl.dist = -pl.dist; }
      add_plane_side(pl.normal, pl.dist);
    }
    bs.build_windings();
  } else if (type == PrimitiveType::Spike) {
    add_plane_side({0, 0, -1}, -lo.z);
    Vec3 apex{cen.x, cen.y, hi.z};
    for (int i = 0; i < n_sides; ++i) {
      double a0 = 2.0 * kPi * i / n_sides;
      double a1 = 2.0 * kPi * ((i + 1) % n_sides) / n_sides;
      Vec3 p0{cen.x + rad.x * std::cos(a0), cen.y + rad.y * std::sin(a0), lo.z};
      Vec3 p1{cen.x + rad.x * std::cos(a1), cen.y + rad.y * std::sin(a1), lo.z};
      Plane pl = Plane::from_points(p0, p1, apex);
      if (pl.normal.dot(p0 - cen) < 0.0) { pl.normal = pl.normal * -1.0; pl.dist = -pl.dist; }
      add_plane_side(pl.normal, pl.dist);
    }
    bs.build_windings();
  } else if (type == PrimitiveType::Sphere) {
    int rings = std::clamp(n_sides / 2, 3, 6);
    int segs = std::clamp(n_sides, 6, 12);
    add_plane_side({0, 0, 1}, hi.z);
    add_plane_side({0, 0, -1}, -lo.z);
    for (int r = 0; r < rings; ++r) {
      double phi = -0.5 * kPi + kPi * (r + 0.5) / rings;
      for (int s = 0; s < segs; ++s) {
        double th = 2.0 * kPi * s / segs;
        Vec3 dir{std::cos(phi) * std::cos(th), std::cos(phi) * std::sin(th), std::sin(phi)};
        Vec3 pt{cen.x + rad.x * dir.x, cen.y + rad.y * dir.y, cen.z + rad.z * dir.z};
        Vec3 n{dir.x / std::max(1.0, rad.x), dir.y / std::max(1.0, rad.y), dir.z / std::max(1.0, rad.z)};
        n = n.normalized();
        add_plane_side(n, n.dot(pt));
      }
    }
    bs.build_windings();
  } else if (type == PrimitiveType::Arch) {
    // Classic multi-brush Hammer Arch (180° semicircular arch along X/Z!)
    int segs = std::clamp(n_sides, 4, 16);
    double r_out = rad.x;
    double r_in = std::max(8.0, r_out * 0.65);
    int last_idx = -1;
    for (int i = 0; i < segs; ++i) {
      double a0 = kPi * i / segs;
      double a1 = kPi * (i + 1) / segs;
      Vec3 o0{cen.x + r_out * std::cos(a0), lo.y, lo.z + r_out * std::sin(a0)};
      Vec3 o1{cen.x + r_out * std::cos(a1), lo.y, lo.z + r_out * std::sin(a1)};
      Vec3 i0{cen.x + r_in * std::cos(a0), lo.y, lo.z + r_in * std::sin(a0)};
      Vec3 i1{cen.x + r_in * std::cos(a1), lo.y, lo.z + r_in * std::sin(a1)};
      Vec3 seg_c = (o0 + o1 + i0 + i1) * 0.25;
      BrushSolid seg;
      seg.id = next_id++;
      auto add_s = [&](const Vec3 &p0, const Vec3 &p1, const Vec3 &p2) {
        Plane pl = Plane::from_points(p0, p1, p2);
        if (pl.normal.dot(p0 - seg_c) < 0.0) { pl.normal = pl.normal * -1.0; pl.dist = -pl.dist; }
        BrushSide sd{};
        sd.id = next_id++;
        sd.plane = pl;
        sd.material = material;
        sd.uv.align_to_world(pl.normal);
        seg.sides.push_back(sd);
      };
      add_s({0, hi.y, 0}, {1, hi.y, 0}, {0, hi.y, 1});  // +Y
      add_s({0, lo.y, 0}, {0, lo.y, 1}, {1, lo.y, 0});  // -Y
      add_s(o0, o1, {o0.x, hi.y, o0.z});
      add_s(i1, i0, {i1.x, hi.y, i1.z});
      add_s(i0, o0, {i0.x, hi.y, i0.z});
      add_s(o1, i1, {o1.x, hi.y, o1.z});
      if (seg.build_windings() && seg.is_valid_convex()) {
        MapSolidItem it{};
        it.id = seg.id;
        it.brush = std::move(seg);
        it.auto_visgroup = classify_solid_visgroup(it.brush, "", false);
        it.selected = true;
        assign_solid_wire_color(it);
        solids.push_back(std::move(it));
        last_idx = static_cast<int>(solids.size()) - 1;
      }
    }
    mark_geometry_dirty();
    return last_idx;
  }

  if (!bs.is_valid_convex()) {
    bs = BrushSolid::create_box(lo, hi, material, bs.id, next_id);
    next_id += 6;
  }
  MapSolidItem item{};
  item.id = bs.id;
  item.brush = std::move(bs);
  item.auto_visgroup = classify_solid_visgroup(item.brush, "", false);
  assign_solid_wire_color(item);
  solids.push_back(std::move(item));
  mark_geometry_dirty();
  return static_cast<int>(solids.size()) - 1;
}

int MapDocument::create_point_entity(const std::string &classname, const Vec3 &origin) {
  MapEntityItem e{};
  e.id = next_id++;
  e.classname = classname;
  e.origin = origin;
  e.is_brush_entity = false;
  e.properties.emplace_back("classname", classname);
  std::ostringstream os;
  os << origin.x << " " << origin.y << " " << origin.z;
  e.properties.emplace_back("origin", os.str());
  e.properties.emplace_back("angles", "0 0 0");
  if (to_lower(classname) == "light" || to_lower(classname) == "light_spot") {
    e.properties.emplace_back("_light", "255 240 210 250");
  }
  e.auto_visgroup = classify_entity_visgroup(classname, false);
  entities.push_back(std::move(e));
  mark_geometry_dirty();
  return static_cast<int>(entities.size()) - 1;
}

void MapDocument::add_imported_brushes(std::vector<BrushSolid> brushes,
                                       const std::string &visgroup_name) {
  if (brushes.empty()) return;
  push_undo("Import Mesh as Brushes");
  clear_selection();
  int vg_id = create_user_visgroup(visgroup_name, 240, 175, 85);
  for (auto &bs : brushes) {
    MapSolidItem item{};
    item.id = next_id++;
    bs.id = item.id;
    for (auto &sd : bs.sides) sd.id = next_id++;
    item.brush = std::move(bs);
    item.user_visgroup_id = vg_id;
    item.auto_visgroup = classify_solid_visgroup(item.brush, "", false);
    item.selected = true;
    assign_solid_wire_color(item);
    solids.push_back(std::move(item));
  }
  mark_geometry_dirty();
  mark_selection_dirty();
}

void MapDocument::transform_selected_brush_planes(const std::function<Vec3(const Vec3 &)> &fn,
                                                  bool invert_winding) {
  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    Vec3 old_cen = s.bounds().center();
    Vec3 new_cen = fn(old_cen);
    for (auto &sd : s.brush.sides) {
      if (sd.winding.size() < 3) continue;
      Vec3 p0 = fn(sd.winding.pts[0]);
      Vec3 p1 = fn(sd.winding.pts[1]);
      Vec3 p2 = fn(sd.winding.pts[2]);
      if (invert_winding) std::swap(p1, p2);
      Plane np = Plane::from_points(p0, p1, p2);
      if (np.normal.length_sq() > 1e-6) {
        if (np.normal.dot(p0 - new_cen) < 0.0) {
          np.normal = np.normal * -1.0;
          np.dist = -np.dist;
        }
        sd.plane = np;
        if (!texture_lock) sd.uv.align_to_world(np.normal);
      }
    }
    s.brush.build_windings();
  }
  for (auto &e : entities) {
    if (!e.is_brush_entity && e.selected && is_entity_visible(e)) {
      e.origin = fn(e.origin);
      std::ostringstream os;
      os << e.origin.x << " " << e.origin.y << " " << e.origin.z;
      e.set_prop("origin", os.str());
    }
  }
  mark_geometry_dirty();
}

void MapDocument::translate_selection(const Vec3 &delta, bool lock_tex) {
  if (delta.length_sq() < 1e-12) return;
  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    for (auto &sd : s.brush.sides) {
      sd.plane.dist += sd.plane.normal.dot(delta);
      for (auto &pt : sd.winding.pts) pt += delta;
      sd.uv.shift_for_translation(delta, lock_tex);
    }
    for (auto &[si, disp] : s.disps) disp.start_position += delta;
  }
  for (auto &e : entities) {
    if (!e.is_brush_entity && e.selected && is_entity_visible(e)) {
      e.origin += delta;
      std::ostringstream os;
      os << e.origin.x << " " << e.origin.y << " " << e.origin.z;
      e.set_prop("origin", os.str());
    }
  }
  mark_geometry_dirty();
}

void MapDocument::scale_selection(const BBox &old_box, const BBox &new_box) {
  Vec3 osz = old_box.size();
  Vec3 nsz = new_box.size();
  double sx = (osz.x > 1e-3) ? (nsz.x / osz.x) : 1.0;
  double sy = (osz.y > 1e-3) ? (nsz.y / osz.y) : 1.0;
  double sz = (osz.z > 1e-3) ? (nsz.z / osz.z) : 1.0;
  if (sx <= 0.01 || sy <= 0.01 || sz <= 0.01) return;

  transform_selected_brush_planes([&](const Vec3 &p) -> Vec3 {
    return {
        new_box.mins.x + (p.x - old_box.mins.x) * sx,
        new_box.mins.y + (p.y - old_box.mins.y) * sy,
        new_box.mins.z + (p.z - old_box.mins.z) * sz,
    };
  });
}

void MapDocument::rotate_selection(int axis, double angle_deg, const Vec3 &pivot) {
  if (std::abs(angle_deg) < 1e-5) return;
  double rad = angle_deg * kPi / 180.0;
  double c = std::cos(rad), s = std::sin(rad);
  transform_selected_brush_planes([&](const Vec3 &p) -> Vec3 {
    Vec3 d = p - pivot;
    if (axis == 2) return {pivot.x + d.x * c - d.y * s, pivot.y + d.x * s + d.y * c, p.z};
    if (axis == 1) return {pivot.x + d.x * c + d.z * s, p.y, pivot.z - d.x * s + d.z * c};
    return {p.x, pivot.y + d.y * c - d.z * s, pivot.z + d.y * s + d.z * c};
  });
  for (auto &e : entities) {
    if (!e.is_brush_entity && e.selected && is_entity_visible(e)) {
      if (axis == 2) e.angles.y = std::fmod(e.angles.y + angle_deg + 360.0, 360.0);
      else if (axis == 1) e.angles.x = std::fmod(e.angles.x + angle_deg + 360.0, 360.0);
      else e.angles.z = std::fmod(e.angles.z + angle_deg + 360.0, 360.0);
      std::ostringstream os;
      os << e.angles.x << " " << e.angles.y << " " << e.angles.z;
      e.set_prop("angles", os.str());
    }
  }
}

void MapDocument::skew_selection(int axis_move, int axis_ref, double shear_amount, const Vec3 &pivot) {
  if (std::abs(shear_amount) < 1e-6) return;
  transform_selected_brush_planes([&](const Vec3 &p) -> Vec3 {
    Vec3 r = p;
    double ref_v = (axis_ref == 0) ? (p.x - pivot.x) : (axis_ref == 1 ? (p.y - pivot.y) : (p.z - pivot.z));
    if (axis_move == 0) r.x += ref_v * shear_amount;
    else if (axis_move == 1) r.y += ref_v * shear_amount;
    else r.z += ref_v * shear_amount;
    return r;
  });
}

void MapDocument::flip_selection(int axis) {
  if (!has_selection()) return;
  push_undo("Flip Selection");
  Vec3 cen = selection_bounds().center();
  transform_selected_brush_planes([&](const Vec3 &p) -> Vec3 {
    Vec3 r = p;
    if (axis == 0) r.x = 2.0 * cen.x - p.x;
    else if (axis == 1) r.y = 2.0 * cen.y - p.y;
    else r.z = 2.0 * cen.z - p.z;
    return r;
  }, true);
}

int MapDocument::clip_selection(const Plane &clip_plane, ClipKeepMode mode,
                                const std::string &cap_material) {
  push_undo("Clip Brush");
  int clipped_count = 0;
  std::vector<MapSolidItem> new_solids;
  Plane inv_plane{clip_plane.normal * -1.0, -clip_plane.dist};

  for (size_t i = 0; i < solids.size(); ++i) {
    auto &s = solids[i];
    if (!s.selected || !is_solid_visible(s)) continue;
    BrushSolid back_copy = s.brush;
    BrushSolid front_copy = s.brush;
    bool has_back = back_copy.clip_by_plane(clip_plane, cap_material);
    bool has_front = front_copy.clip_by_plane(inv_plane, cap_material);

    if (mode == ClipKeepMode::KeepBack && has_back) {
      s.brush = std::move(back_copy);
      ++clipped_count;
    } else if (mode == ClipKeepMode::KeepFront && has_front) {
      s.brush = std::move(front_copy);
      ++clipped_count;
    } else if (mode == ClipKeepMode::KeepBoth && has_back && has_front) {
      s.brush = std::move(back_copy);
      MapSolidItem split_item = s;
      split_item.id = next_id++;
      front_copy.id = split_item.id;
      for (auto &sd : front_copy.sides) sd.id = next_id++;
      split_item.brush = std::move(front_copy);
      split_item.disps.clear();
      new_solids.push_back(std::move(split_item));
      ++clipped_count;
    }
  }
  for (auto &ns : new_solids) solids.push_back(std::move(ns));
  if (clipped_count > 0) mark_geometry_dirty();
  return clipped_count;
}

int MapDocument::make_hollow(double wall_thickness) {
  if (std::abs(wall_thickness) < 1.0) return 0;
  std::vector<size_t> sel;
  for (size_t i = 0; i < solids.size(); ++i) {
    if (solids[i].selected && is_solid_visible(solids[i])) sel.push_back(i);
  }
  if (sel.empty()) return 0;
  push_undo("Make Hollow");

  std::vector<MapSolidItem> created;
  std::vector<bool> to_remove(solids.size(), false);
  for (size_t idx : sel) {
    const auto &src = solids[idx];
    BBox bb = src.bounds();
    if (!bb.valid()) continue;
    std::string mat = src.brush.sides.empty() ? current_material : src.brush.sides[0].material;
    double t = std::abs(wall_thickness);
    bool outward = (wall_thickness < 0.0);
    Vec3 mn = bb.mins, mx = bb.maxs;
    if (outward) {
      mn = {mn.x - t, mn.y - t, mn.z - t};
      mx = {mx.x + t, mx.y + t, mx.z + t};
    }
    if (mx.x - mn.x <= 2 * t || mx.y - mn.y <= 2 * t || mx.z - mn.z <= 2 * t) continue;

    auto emit_slab = [&](const Vec3 &a, const Vec3 &b) {
      MapSolidItem item{};
      item.id = next_id++;
      item.brush = BrushSolid::create_box(a, b, mat, item.id, next_id);
      next_id += 6;
      item.owner_entity_id = src.owner_entity_id;
      item.user_visgroup_id = src.user_visgroup_id;
      item.auto_visgroup = src.auto_visgroup;
      item.selected = true;
      assign_solid_wire_color(item);
      created.push_back(std::move(item));
    };
    emit_slab({mn.x, mn.y, mn.z}, {mx.x, mx.y, mn.z + t});  // floor
    emit_slab({mn.x, mn.y, mx.z - t}, {mx.x, mx.y, mx.z});  // ceiling
    emit_slab({mn.x, mn.y, mn.z + t}, {mn.x + t, mx.y, mx.z - t});  // -X wall
    emit_slab({mx.x - t, mn.y, mn.z + t}, {mx.x, mx.y, mx.z - t});  // +X wall
    emit_slab({mn.x + t, mn.y, mn.z + t}, {mx.x - t, mn.y + t, mx.z - t});  // -Y wall
    emit_slab({mn.x + t, mx.y - t, mn.z + t}, {mx.x - t, mx.y, mx.z - t});  // +Y wall
    to_remove[idx] = true;
  }
  if (created.empty()) return 0;

  std::vector<MapSolidItem> kept;
  for (size_t i = 0; i < solids.size(); ++i) {
    if (!to_remove[i]) kept.push_back(std::move(solids[i]));
  }
  int cnt = static_cast<int>(created.size());
  for (auto &c : created) kept.push_back(std::move(c));
  solids = std::move(kept);
  mark_geometry_dirty();
  mark_selection_dirty();
  return cnt;
}

int MapDocument::carve_selection() {
  std::vector<BrushSolid> cutters;
  for (const auto &s : solids) {
    if (s.selected && is_solid_visible(s)) cutters.push_back(s.brush);
  }
  if (cutters.empty()) return 0;
  push_undo("CSG Carve");

  int carved_ops = 0;
  std::vector<MapSolidItem> result;
  for (const auto &s : solids) {
    if (s.selected || !is_solid_visible(s)) {
      result.push_back(s);
      continue;
    }
    std::vector<BrushSolid> pieces = {s.brush};
    for (const auto &cutter : cutters) {
      BBox cb = cutter.bounds();
      std::vector<BrushSolid> next_pieces;
      for (const auto &pc : pieces) {
        BBox pb = pc.bounds();
        if (!pb.valid() || pb.maxs.x <= cb.mins.x + 0.1 || pb.mins.x >= cb.maxs.x - 0.1 ||
            pb.maxs.y <= cb.mins.y + 0.1 || pb.mins.y >= cb.maxs.y - 0.1 ||
            pb.maxs.z <= cb.mins.z + 0.1 || pb.mins.z >= cb.maxs.z - 0.1) {
          next_pieces.push_back(pc);
          continue;
        }
        BrushSolid rem = pc;
        bool any_cut = false;
        for (const auto &cs : cutter.sides) {
          BrushSolid outside = rem;
          Plane out_plane{cs.plane.normal * -1.0, -cs.plane.dist};
          if (outside.clip_by_plane(out_plane, cs.material)) {
            next_pieces.push_back(std::move(outside));
            any_cut = true;
          }
          if (!rem.clip_by_plane(cs.plane, cs.material)) break;
        }
        if (any_cut) ++carved_ops;
      }
      pieces = std::move(next_pieces);
    }
    for (auto &pc : pieces) {
      MapSolidItem item = s;
      item.id = next_id++;
      pc.id = item.id;
      for (auto &sd : pc.sides) sd.id = next_id++;
      item.brush = std::move(pc);
      result.push_back(std::move(item));
    }
  }
  if (carved_ops > 0) {
    solids = std::move(result);
    mark_geometry_dirty();
  }
  return carved_ops;
}

void MapDocument::tie_selection_to_entity(const std::string &classname) {
  bool any_solid = false;
  for (const auto &s : solids) if (s.selected) { any_solid = true; break; }
  if (!any_solid) return;
  push_undo("Tie to Entity");
  MapEntityItem e{};
  e.id = next_id++;
  e.classname = classname;
  e.is_brush_entity = true;
  e.properties.emplace_back("classname", classname);
  e.auto_visgroup = classify_entity_visgroup(classname, true);
  for (auto &s : solids) {
    if (s.selected) {
      s.owner_entity_id = e.id;
      s.auto_visgroup = classify_solid_visgroup(s.brush, classname, !s.disps.empty());
      assign_solid_wire_color(s);
    }
  }
  entities.push_back(std::move(e));
  mark_geometry_dirty();
}

void MapDocument::move_selection_to_world() {
  push_undo("Move to World");
  for (auto &s : solids) {
    if (s.selected) {
      s.owner_entity_id = -1;
      s.auto_visgroup = classify_solid_visgroup(s.brush, "", !s.disps.empty());
      assign_solid_wire_color(s);
    }
  }
  mark_geometry_dirty();
}

void MapDocument::duplicate_selection(const Vec3 &offset) {
  if (!has_selection()) return;
  push_undo("Duplicate");
  std::vector<MapSolidItem> add_s;
  std::vector<MapEntityItem> add_e;
  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    s.selected = false;
    MapSolidItem cp = s;
    cp.id = next_id++;
    cp.brush.id = cp.id;
    for (auto &sd : cp.brush.sides) sd.id = next_id++;
    cp.selected = true;
    add_s.push_back(std::move(cp));
  }
  for (auto &e : entities) {
    if (e.is_brush_entity || !e.selected || !is_entity_visible(e)) continue;
    e.selected = false;
    MapEntityItem cp = e;
    cp.id = next_id++;
    cp.selected = true;
    add_e.push_back(std::move(cp));
  }
  for (auto &s : add_s) solids.push_back(std::move(s));
  for (auto &e : add_e) entities.push_back(std::move(e));
  translate_selection(offset, texture_lock);
  mark_selection_dirty();
}

void MapDocument::delete_selection() {
  if (!has_selection()) return;
  push_undo("Delete");
  solids.erase(std::remove_if(solids.begin(), solids.end(),
                              [&](const MapSolidItem &s) { return s.selected && is_solid_visible(s); }),
               solids.end());
  entities.erase(std::remove_if(entities.begin(), entities.end(),
                                [&](const MapEntityItem &e) {
                                  return !e.is_brush_entity && e.selected && is_entity_visible(e);
                                }),
                 entities.end());
  mark_geometry_dirty();
  mark_selection_dirty();
}

void MapDocument::hide_selection() {
  if (!has_selection()) return;
  push_undo("Hide Selected");
  for (auto &s : solids) if (s.selected) { s.hidden = true; s.selected = false; }
  for (auto &e : entities) if (e.selected) { e.hidden = true; e.selected = false; }
  mark_geometry_dirty();
  mark_selection_dirty();
}

void MapDocument::hide_unselected() {
  if (!has_selection()) return;
  push_undo("Hide Unselected");
  for (auto &s : solids) if (!s.selected) s.hidden = true;
  for (auto &e : entities) if (!e.is_brush_entity && !e.selected) e.hidden = true;
  mark_geometry_dirty();
}

void MapDocument::unhide_all() {
  push_undo("Unhide All");
  for (auto &s : solids) s.hidden = false;
  for (auto &e : entities) e.hidden = false;
  mark_geometry_dirty();
}

void MapDocument::apply_material_to_selection(const std::string &material) {
  if (material.empty()) return;
  push_undo("Apply Material");
  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    for (auto &sd : s.brush.sides) sd.material = material;
    s.auto_visgroup = classify_solid_visgroup(s.brush, "", !s.disps.empty());
    assign_solid_wire_color(s);
  }
  mark_geometry_dirty();
}

void MapDocument::apply_material_to_face(int solid_index, int side_index, const std::string &material) {
  if (solid_index < 0 || static_cast<size_t>(solid_index) >= solids.size()) return;
  auto &s = solids[static_cast<size_t>(solid_index)];
  if (side_index < 0 || static_cast<size_t>(side_index) >= s.brush.sides.size()) return;
  push_undo("Apply Face Material");
  s.brush.sides[static_cast<size_t>(side_index)].material = material;
  mark_geometry_dirty();
}

bool MapDocument::load_portal_file(const std::string &prt_path) {
  std::ifstream ifs(prt_path);
  if (!ifs) return false;
  std::string magic;
  int nc = 0, np = 0;
  if (!(ifs >> magic >> nc >> np) || magic != "PRT1") return false;
  std::string line;
  std::getline(ifs, line);
  portal_windings.clear();
  while (std::getline(ifs, line)) {
    if (line.empty()) continue;
    for (char &ch : line) if (ch == '(' || ch == ')') ch = ' ';
    std::istringstream iss(line);
    int npts = 0, c0 = 0, c1 = 0;
    if (!(iss >> npts >> c0 >> c1) || npts < 3) continue;
    std::vector<Vec3> pts;
    for (int i = 0; i < npts; ++i) {
      Vec3 pt{};
      if (iss >> pt.x >> pt.y >> pt.z) pts.push_back(pt);
    }
    if (pts.size() >= 3) portal_windings.push_back(std::move(pts));
  }
  show_portals = true;
  ++geometry_revision;
  return !portal_windings.empty();
}

bool MapDocument::load_pointfile_file(const std::string &lin_path) {
  pointfile_pts = load_pointfile(lin_path);
  show_pointfile = !pointfile_pts.empty();
  ++geometry_revision;
  return !pointfile_pts.empty();
}

PickHit MapDocument::pick_ray(const Vec3 &origin, const Vec3 &dir) const {
  PickHit best{};
  for (size_t ei = 0; ei < entities.size(); ++ei) {
    const auto &e = entities[ei];
    if (e.is_brush_entity || !is_entity_visible(e)) continue;
    double t = 0;
    if (ray_aabb(origin, dir, e.point_bounds(), t) && t < best.dist) {
      best.hit = true;
      best.dist = t;
      best.entity_index = static_cast<int>(ei);
      best.solid_index = -1;
      best.side_index = -1;
      best.hit_point = origin + dir * t;
      best.hit_normal = {0, 0, 1};
    }
  }
  for (size_t si = 0; si < solids.size(); ++si) {
    const auto &s = solids[si];
    if (!is_solid_visible(s)) continue;
    double tb = 0;
    if (!ray_aabb(origin, dir, s.bounds(), tb) || tb > best.dist) continue;
    for (size_t fi = 0; fi < s.brush.sides.size(); ++fi) {
      const auto &sd = s.brush.sides[fi];
      if (sd.winding.size() < 3) continue;
      if (sd.plane.normal.dot(dir) >= 0.0) continue;
      for (size_t k = 1; k + 1 < sd.winding.size(); ++k) {
        double t = 0;
        if (ray_tri(origin, dir, sd.winding.pts[0], sd.winding.pts[k], sd.winding.pts[k + 1], t) &&
            t < best.dist) {
          best.hit = true;
          best.dist = t;
          best.solid_index = static_cast<int>(si);
          best.side_index = static_cast<int>(fi);
          best.entity_index = -1;
          best.hit_point = origin + dir * t;
          best.hit_normal = sd.plane.normal;
        }
      }
    }
  }
  return best;
}

PickHit MapDocument::pick_2d(double u, double v, int ax_u, int ax_v, double tol) const {
  auto get_c = [](const Vec3 &p, int ax) -> double { return (ax == 0) ? p.x : (ax == 1 ? p.y : p.z); };
  PickHit best{};
  best.dist = tol;

  for (size_t ei = 0; ei < entities.size(); ++ei) {
    const auto &e = entities[ei];
    if (e.is_brush_entity || !is_entity_visible(e)) continue;
    BBox eb = e.point_bounds();
    double u0 = get_c(eb.mins, ax_u), u1 = get_c(eb.maxs, ax_u);
    double v0 = get_c(eb.mins, ax_v), v1 = get_c(eb.maxs, ax_v);
    if (u >= u0 - tol && u <= u1 + tol && v >= v0 - tol && v <= v1 + tol) {
      double d = std::hypot(u - 0.5 * (u0 + u1), v - 0.5 * (v0 + v1));
      if (!best.hit || d < best.dist) {
        best.hit = true;
        best.dist = d;
        best.entity_index = static_cast<int>(ei);
        best.solid_index = -1;
      }
    }
  }
  if (best.hit) return best;

  for (size_t si = 0; si < solids.size(); ++si) {
    const auto &s = solids[si];
    if (!is_solid_visible(s)) continue;
    BBox bb = s.bounds();
    double u0 = get_c(bb.mins, ax_u), u1 = get_c(bb.maxs, ax_u);
    double v0 = get_c(bb.mins, ax_v), v1 = get_c(bb.maxs, ax_v);
    if (u < u0 - tol || u > u1 + tol || v < v0 - tol || v > v1 + tol) continue;

    double d_edge = std::min({
        std::abs(u - u0), std::abs(u - u1), std::abs(v - v0), std::abs(v - v1),
        std::hypot(u - 0.5 * (u0 + u1), v - 0.5 * (v0 + v1)),
    });
    if (d_edge <= best.dist) {
      best.hit = true;
      best.dist = d_edge;
      best.solid_index = static_cast<int>(si);
      best.entity_index = -1;
    }
  }
  return best;
}

std::vector<MapProblem> MapDocument::check_problems() const {
  VmfDocument doc = build_vmf_document();
  return check_vmf_for_problems(doc);
}

}  // namespace hammer
