#include "map/map_document.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

using namespace source_core;

namespace hammer {

namespace {

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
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
      if (lk == "origin") {
        std::istringstream iss(val);
        iss >> origin.x >> origin.y >> origin.z;
      }
      if (lk == "angles") {
        std::istringstream iss(val);
        iss >> angles.x >> angles.y >> angles.z;
      }
      return;
    }
  }
  properties.emplace_back(key, val);
  if (lk == "classname") classname = val;
  if (lk == "origin") {
    std::istringstream iss(val);
    iss >> origin.x >> origin.y >> origin.z;
  }
  if (lk == "angles") {
    std::istringstream iss(val);
    iss >> angles.x >> angles.y >> angles.z;
  }
}

BBox MapEntityItem::point_bounds() const {
  double half = 16.0;
  std::string lc = to_lower(classname);
  if (lc.rfind("info_player_", 0) == 0) {
    return {{origin.x - 16, origin.y - 16, origin.z},
            {origin.x + 16, origin.y + 16, origin.z + 72}};
  }
  if (lc.rfind("light", 0) == 0) half = 10.0;
  else if (lc.rfind("prop_", 0) == 0) half = 20.0;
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

  // Starter sealed test room (floor + player start + light_environment)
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
  undo_stack_.clear();
  redo_stack_.clear();
  next_id = 1;
  file_path = path;
  world_properties.clear();

  // Load user visgroups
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
      if (auto vgid = ed->get_property("visgroupid")) {
        return std::atoi(vgid->c_str());
      }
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
      else if (lk == "origin") {
        std::istringstream iss(p.value);
        iss >> ei.origin.x >> ei.origin.y >> ei.origin.z;
      } else if (lk == "angles") {
        std::istringstream iss(p.value);
        iss >> ei.angles.x >> ei.angles.y >> ei.angles.z;
      }
    }
    if (const auto *conns = ent->find_child("connections")) {
      for (const auto &cp : conns->properties) {
        ei.connections.emplace_back(cp.key, cp.value);
      }
    }
    auto ent_solids = ent->find_children("solid");
    ei.is_brush_entity = !ent_solids.empty();
    ei.auto_visgroup = classify_entity_visgroup(ei.classname, ei.is_brush_entity);
    for (const auto *sblk : ent_solids) {
      load_solid_block(*sblk, ei.id, ei.classname);
    }
    entities.push_back(std::move(ei));
  }

  modified = false;
  ++geometry_revision;
  ++selection_revision;
  return true;
}

VmfDocument MapDocument::build_vmf_document() const {
  VmfDocument doc;

  VmfBlock vi{"versioninfo"};
  vi.set_property("editorversion", "400");
  vi.set_property("editorbuild", "8900");
  vi.set_property("mapversion", "1");
  vi.set_property("formatversion", "100");
  vi.set_property("prefab", "0");
  doc.blocks.push_back(std::move(vi));

  VmfBlock vgs{"visgroups"};
  for (const auto &ug : user_visgroups) {
    VmfBlock g{"visgroup"};
    g.set_property("name", ug.name);
    g.set_property("visgroupid", std::to_string(ug.id));
    g.set_property("color", std::to_string(ug.r) + " " + std::to_string(ug.g) + " " + std::to_string(ug.b));
    vgs.children.push_back(std::move(g));
  }
  doc.blocks.push_back(std::move(vgs));

  auto serialize_solid = [](const MapSolidItem &s) -> VmfBlock {
    VmfBlock sb = s.brush.to_vmf();
    sb.set_property("id", std::to_string(s.id));
    // Attach dispinfo children back onto matching sides
    size_t si = 0;
    for (auto &ch : sb.children) {
      if (ch.name == "side") {
        auto it = s.disps.find(si);
        if (it != s.disps.end()) {
          ch.children.push_back(it->second.to_vmf());
        }
        ++si;
      }
    }
    VmfBlock ed{"editor"};
    ed.set_property("color", std::to_string(s.wire_r) + " " + std::to_string(s.wire_g) + " " + std::to_string(s.wire_b));
    if (s.user_visgroup_id > 0) ed.set_property("visgroupid", std::to_string(s.user_visgroup_id));
    ed.set_property("visgroupshown", "1");
    ed.set_property("visgroupautoshown", "1");
    sb.children.push_back(std::move(ed));
    return sb;
  };

  VmfBlock world{"world"};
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
    VmfBlock eb{"entity"};
    eb.set_property("id", std::to_string(e.id));
    for (const auto &kv : e.properties) {
      eb.set_property(kv.first, kv.second);
    }
    if (!e.connections.empty()) {
      VmfBlock conns{"connections"};
      for (const auto &cp : e.connections) conns.properties.push_back({cp.first, cp.second});
      eb.children.push_back(std::move(conns));
    }
    if (e.is_brush_entity) {
      for (const auto &s : solids) {
        if (s.owner_entity_id == e.id) eb.children.push_back(serialize_solid(s));
      }
    }
    VmfBlock ed{"editor"};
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
  DocSnapshot snap{solids, entities, user_visgroups, next_id};
  undo_stack_.push_back(std::move(snap));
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

void MapDocument::translate_selection(const Vec3 &delta, bool lock_tex) {
  if (delta.length_sq() < 1e-12) return;
  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    for (auto &sd : s.brush.sides) {
      sd.plane.dist += sd.plane.normal.dot(delta);
      for (auto &pt : sd.winding.pts) pt += delta;
      sd.uv.shift_for_translation(delta, lock_tex);
    }
    for (auto &[si, disp] : s.disps) {
      disp.start_position += delta;
    }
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

  auto xform = [&](const Vec3 &p) -> Vec3 {
    return {
        new_box.mins.x + (p.x - old_box.mins.x) * sx,
        new_box.mins.y + (p.y - old_box.mins.y) * sy,
        new_box.mins.z + (p.z - old_box.mins.z) * sz,
    };
  };

  for (auto &s : solids) {
    if (!s.selected || !is_solid_visible(s)) continue;
    for (auto &sd : s.brush.sides) {
      if (sd.winding.size() >= 3) {
        Vec3 p0 = xform(sd.winding.pts[0]);
        Vec3 p1 = xform(sd.winding.pts[1]);
        Vec3 p2 = xform(sd.winding.pts[2]);
        Plane np = Plane::from_points(p0, p1, p2);
        if (np.normal.length_sq() > 1e-6) {
          if (np.normal.dot(sd.plane.normal) < 0.0) {
            np.normal = np.normal * -1.0;
            np.dist = -np.dist;
          }
          sd.plane = np;
        }
      }
    }
    s.brush.build_windings();
    if (snap_to_grid) s.brush.snap_planes_to_grid(std::min(1.0, grid_size));
  }
  for (auto &e : entities) {
    if (!e.is_brush_entity && e.selected && is_entity_visible(e)) {
      e.origin = xform(e.origin);
      std::ostringstream os;
      os << e.origin.x << " " << e.origin.y << " " << e.origin.z;
      e.set_prop("origin", os.str());
    }
  }
  mark_geometry_dirty();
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

    BrushSolid back_copy = s.brush;   // signed_distance <= 0
    BrushSolid front_copy = s.brush;  // signed_distance >= 0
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

PickHit MapDocument::pick_ray(const Vec3 &origin, const Vec3 &dir) const {
  PickHit best{};
  // 1. Test point entities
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
  // 2. Test brush solids (AABB reject then exact face winding fan)
  for (size_t si = 0; si < solids.size(); ++si) {
    const auto &s = solids[si];
    if (!is_solid_visible(s)) continue;
    double tb = 0;
    if (!ray_aabb(origin, dir, s.bounds(), tb) || tb > best.dist) continue;
    for (size_t fi = 0; fi < s.brush.sides.size(); ++fi) {
      const auto &sd = s.brush.sides[fi];
      if (sd.winding.size() < 3) continue;
      // Front-face check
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
  auto get_c = [](const Vec3 &p, int ax) -> double {
    return (ax == 0) ? p.x : (ax == 1 ? p.y : p.z);
  };
  PickHit best{};
  best.dist = tol;

  // Point entities first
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

  // Brush edge proximity pick (standard Hammer 2D edge selection!)
  for (size_t si = 0; si < solids.size(); ++si) {
    const auto &s = solids[si];
    if (!is_solid_visible(s)) continue;
    BBox bb = s.bounds();
    double u0 = get_c(bb.mins, ax_u), u1 = get_c(bb.maxs, ax_u);
    double v0 = get_c(bb.mins, ax_v), v1 = get_c(bb.maxs, ax_v);
    if (u < u0 - tol || u > u1 + tol || v < v0 - tol || v > v1 + tol) continue;

    // Distance to nearest projected edge or center cross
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
