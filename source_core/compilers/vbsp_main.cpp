#include "source_core/assets.hpp"
#include "source_core/brush.hpp"
#include "source_core/bsp.hpp"
#include "source_core/disp.hpp"
#include "source_core/vmf.hpp"
#include "source_core/vphysics_builder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <queue>
#include <sstream>
#include <unordered_map>

using namespace source_core;

namespace {

bool point_inside_brush(const Vec3 &p, const BrushSolid &b, double eps = 0.05) {
  for (const auto &s : b.sides) {
    if (s.plane.signed_distance(p) > eps) return false;
  }
  return true;
}

bool segment_hits_brush(const Vec3 &a, const Vec3 &b, const BrushSolid &brush, double eps = 0.05) {
  // Exact Cyrus-Beck segment [a, b] vs convex half-space brush intersection.
  // Catches arbitrarily thin walls (even 1 unit thick) regardless of voxel step size!
  double t_enter = 0.0;
  double t_exit = 1.0;
  Vec3 d = b - a;
  for (const auto &s : brush.sides) {
    double da = s.plane.signed_distance(a);
    double denom = s.plane.normal.dot(d);
    if (std::abs(denom) < 1e-9) {
      if (da > eps) return false;  // parallel and strictly outside
      continue;
    }
    double t = -da / denom;
    if (denom < 0.0) {
      // Entering half-space
      if (t > t_enter) t_enter = t;
    } else {
      // Exiting half-space
      if (t < t_exit) t_exit = t;
    }
    if (t_enter > t_exit + 1e-6) return false;
  }
  return t_enter <= t_exit + 1e-6 && t_exit >= 0.0 && t_enter <= 1.0;
}

bool detect_leak_and_write_pointfile(const std::vector<BrushSolid> &world_brushes,
                                     const std::vector<Vec3> &entity_origins,
                                     const BBox &world_bounds, const std::string &lin_path) {
  if (entity_origins.empty() || !world_bounds.valid()) return false;

  // Precompute per-brush AABBs for fast spatial rejection during segment tests
  std::vector<BBox> brush_boxes;
  brush_boxes.reserve(world_brushes.size());
  for (const auto &b : world_brushes) {
    brush_boxes.push_back(b.bounds());
  }

  auto edge_blocked = [&](const Vec3 &p0, const Vec3 &p1) -> bool {
    double minx = std::min(p0.x, p1.x) - 1.0, maxx = std::max(p0.x, p1.x) + 1.0;
    double miny = std::min(p0.y, p1.y) - 1.0, maxy = std::max(p0.y, p1.y) + 1.0;
    double minz = std::min(p0.z, p1.z) - 1.0, maxz = std::max(p0.z, p1.z) + 1.0;
    for (size_t i = 0; i < world_brushes.size(); ++i) {
      const BBox &bb = brush_boxes[i];
      if (bb.maxs.x < minx || bb.mins.x > maxx || bb.maxs.y < miny || bb.mins.y > maxy ||
          bb.maxs.z < minz || bb.mins.z > maxz) {
        continue;
      }
      if (segment_hits_brush(p0, p1, world_brushes[i])) {
        return true;
      }
    }
    return false;
  };

  Vec3 size = world_bounds.size();
  double step = std::max({32.0, size.x / 40.0, size.y / 40.0, size.z / 40.0});
  Vec3 pad{step * 2.0, step * 2.0, step * 2.0};
  Vec3 gmin = world_bounds.mins - pad;
  Vec3 gmax = world_bounds.maxs + pad;

  int nx = std::max(4, static_cast<int>(std::ceil((gmax.x - gmin.x) / step)) + 1);
  int ny = std::max(4, static_cast<int>(std::ceil((gmax.y - gmin.y) / step)) + 1);
  int nz = std::max(4, static_cast<int>(std::ceil((gmax.z - gmin.z) / step)) + 1);

  auto idx_of = [&](int x, int y, int z) { return (z * ny + y) * nx + x; };
  auto cell_center = [&](int x, int y, int z) -> Vec3 {
    return {gmin.x + (x + 0.5) * step, gmin.y + (y + 0.5) * step, gmin.z + (z + 0.5) * step};
  };

  // Test up to 8 interior entities (avoid redundant flood fills on 500-entity maps)
  size_t tested = 0;
  for (const auto &org : entity_origins) {
    if (tested >= 8) break;
    int sx = std::clamp(static_cast<int>((org.x - gmin.x) / step), 0, nx - 1);
    int sy = std::clamp(static_cast<int>((org.y - gmin.y) / step), 0, ny - 1);
    int sz = std::clamp(static_cast<int>((org.z - gmin.z) / step), 0, nz - 1);
    Vec3 scenter = cell_center(sx, sy, sz);
    if (edge_blocked(org, scenter)) continue;
    ++tested;

    std::vector<int> parent(static_cast<size_t>(nx) * ny * nz, -1);
    std::queue<int> q;
    int start = idx_of(sx, sy, sz);
    parent[start] = start;
    q.push(start);

    int leaked_cell = -1;
    const int dx[6] = {1, -1, 0, 0, 0, 0};
    const int dy[6] = {0, 0, 1, -1, 0, 0};
    const int dz[6] = {0, 0, 0, 0, 1, -1};

    while (!q.empty()) {
      int cur = q.front();
      q.pop();
      int cx = cur % nx;
      int cy = (cur / nx) % ny;
      int cz = cur / (nx * ny);
      if (cx == 0 || cy == 0 || cz == 0 || cx == nx - 1 || cy == ny - 1 || cz == nz - 1) {
        leaked_cell = cur;
        break;
      }
      Vec3 cpos = cell_center(cx, cy, cz);
      for (int d = 0; d < 6; ++d) {
        int tx = cx + dx[d], ty = cy + dy[d], tz = cz + dz[d];
        int tidx = idx_of(tx, ty, tz);
        if (parent[tidx] == -1 && !edge_blocked(cpos, cell_center(tx, ty, tz))) {
          parent[tidx] = cur;
          q.push(tidx);
        }
      }
    }

    if (leaked_cell != -1) {
      std::vector<Vec3> path;
      int cur = leaked_cell;
      while (cur != start) {
        int cx = cur % nx;
        int cy = (cur / nx) % ny;
        int cz = cur / (nx * ny);
        path.push_back(cell_center(cx, cy, cz));
        cur = parent[cur];
      }
      path.push_back(org);
      std::reverse(path.begin(), path.end());

      std::ofstream ofs(lin_path, std::ios::trunc);
      for (const auto &p : path) {
        ofs << p.x << ' ' << p.y << ' ' << p.z << '\n';
      }
      return true;
    }
  }
  return false;
}

}  // namespace

int main(int argc, char **argv) {
  std::string vmf_path;
  std::string pak_donor_bsp;
  std::string game_dir;
  bool only_ents = false;
  bool only_props = false;
  bool no_tjunc = false;
  bool no_water = false;
  bool no_detail = false;
  bool no_cull_hidden = false;
  bool verbose = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-pakbsp" && i + 1 < argc) {
      pak_donor_bsp = argv[++i];
    } else if (arg == "-onlyents") {
      only_ents = true;
    } else if (arg == "-onlyprops") {
      only_props = true;
    } else if (arg == "-notjunc") {
      no_tjunc = true;
    } else if (arg == "-nowater") {
      no_water = true;
    } else if (arg == "-nodetail") {
      no_detail = true;
    } else if (arg == "-noprune" || arg == "-low" || arg == "-glview" || arg == "-keepstalezip") {
      // Standard Valve vbsp compatibility flags
    } else if (arg == "-v" || arg == "-verbose") {
      verbose = true;
    } else if (arg == "-nocullhidden") {
      no_cull_hidden = true;
    } else if (arg == "-game" && i + 1 < argc) {
      game_dir = argv[++i];
    } else if (!arg.empty() && arg[0] != '-') {
      vmf_path = arg;
    }
  }
  if (vmf_path.empty()) {
    std::cerr << "Usage: vbsp [-onlyents] [-onlyprops] [-notjunc] [-nowater] [-nodetail] "
                 "[-game <dir>] [-pakbsp <donor.bsp>] <map.vmf>\n";
    return 1;
  }

  std::cout << "Valve Software - vbsp (Hammer++ Linux Native)"
            << (only_ents ? " [-onlyents]" : (only_props ? " [-onlyprops]" : "")) << "\n";
  std::cout << "Loading " << vmf_path << "...\n";

  std::string err;
  VmfDocument doc = VmfDocument::load_file(vmf_path, &err);
  if (!err.empty() || doc.blocks.empty()) {
    std::cerr << "Error loading VMF: " << err << "\n";
    return 1;
  }

  // Fast -onlyprops mode: rebuild LUMP_GAME_LUMP ('sprp' v10) in existing BSP without recompiling geometry
  if (only_props) {
    std::filesystem::path bsp_p(vmf_path);
    bsp_p.replace_extension(".bsp");
    BspFile bsp;
    if (!bsp.load(bsp_p.string(), &err)) {
      std::cerr << "Error loading existing BSP for -onlyprops: " << err << "\n";
      return 1;
    }
    auto nodes_ex = bsp.get_lump_vec<BspNode>(LUMP_NODES);
    auto planes_ex = bsp.get_lump_vec<BspPlane>(LUMP_PLANES);
    auto leafs_ex = bsp.get_lump_vec<BspLeaf>(LUMP_LEAFS);
    auto find_leaf = [&](float px, float py, float pz) -> uint16_t {
      int32_t cur = 0;
      while (cur >= 0 && static_cast<size_t>(cur) < nodes_ex.size()) {
        const auto &nd = nodes_ex[static_cast<size_t>(cur)];
        const auto &pl = planes_ex[static_cast<size_t>(nd.planenum)];
        float d = px * pl.normal[0] + py * pl.normal[1] + pz * pl.normal[2] - pl.dist;
        cur = (d >= 0.0f) ? nd.children[0] : nd.children[1];
      }
      int32_t lf = -(cur + 1);
      if (lf <= 0 || static_cast<size_t>(lf) >= leafs_ex.size()) lf = 1;
      return static_cast<uint16_t>(lf);
    };
    std::vector<std::string> dict;
    std::unordered_map<std::string, uint16_t> dict_map;
    std::vector<uint16_t> prop_leaves;
    std::vector<BspStaticPropV10> sp_lumps;
    for (const auto *ent : doc.find_blocks("entity")) {
      auto cls_p = ent->get_property("classname");
      if (!cls_p) continue;
      std::string ecls = *cls_p;
      std::transform(ecls.begin(), ecls.end(), ecls.begin(), ::tolower);
      if (ecls != "prop_static") continue;
      auto mp = ent->get_property("model");
      if (!mp || mp->empty()) continue;
      uint16_t midx = 0;
      auto it = dict_map.find(*mp);
      if (it != dict_map.end()) midx = it->second;
      else { midx = static_cast<uint16_t>(dict.size()); dict.push_back(*mp); dict_map[*mp] = midx; }
      BspStaticPropV10 sp{};
      if (auto op = ent->get_property("origin")) {
        std::istringstream os(*op); os >> sp.origin[0] >> sp.origin[1] >> sp.origin[2];
      }
      if (auto ap = ent->get_property("angles")) {
        std::istringstream as(*ap); as >> sp.angles[0] >> sp.angles[1] >> sp.angles[2];
      }
      if (auto solp = ent->get_property("solid")) sp.solid = static_cast<uint8_t>(std::atoi(solp->c_str()));
      if (auto skp = ent->get_property("skin")) sp.skin = std::atoi(skp->c_str());
      if (auto fmn = ent->get_property("fademindist")) sp.fadeMinDist = std::strtof(fmn->c_str(), nullptr);
      if (auto fmx = ent->get_property("fademaxdist")) sp.fadeMaxDist = std::strtof(fmx->c_str(), nullptr);
      sp.propType = midx;
      sp.firstLeaf = static_cast<uint16_t>(prop_leaves.size());
      sp.leafCount = 1;
      prop_leaves.push_back(find_leaf(sp.origin[0], sp.origin[1], sp.origin[2] + 16.0f));
      sp.lightingOrigin[0] = sp.origin[0];
      sp.lightingOrigin[1] = sp.origin[1];
      sp.lightingOrigin[2] = sp.origin[2] + 16.0f;
      sp.forcedFadeScale = 1.0f;
      sp.diffuseModulation = 0xFFFFFFFFu;
      sp_lumps.push_back(sp);
    }
    std::vector<uint8_t> sprp;
    auto push_r = [&](const void *ptr, size_t sz) {
      const auto *p = reinterpret_cast<const uint8_t *>(ptr);
      sprp.insert(sprp.end(), p, p + sz);
    };
    int32_t ndict = static_cast<int32_t>(dict.size());
    push_r(&ndict, 4);
    for (const auto &m : dict) { char buf[128] = {}; std::strncpy(buf, m.c_str(), 127); push_r(buf, 128); }
    int32_t nleaves = static_cast<int32_t>(prop_leaves.size());
    push_r(&nleaves, 4);
    if (!prop_leaves.empty()) push_r(prop_leaves.data(), prop_leaves.size() * 2);
    int32_t nprops = static_cast<int32_t>(sp_lumps.size());
    push_r(&nprops, 4);
    if (!sp_lumps.empty()) push_r(sp_lumps.data(), sp_lumps.size() * sizeof(BspStaticPropV10));
    std::vector<uint8_t> gl;
    int32_t gl_cnt = 1;
    BspGameLumpEntry ge{};
    ge.id = 0x73707270; ge.version = 10;
    ge.fileofs = static_cast<int32_t>(4 + sizeof(BspGameLumpEntry));
    ge.filelen = static_cast<int32_t>(sprp.size());
    gl.insert(gl.end(), reinterpret_cast<uint8_t *>(&gl_cnt), reinterpret_cast<uint8_t *>(&gl_cnt) + 4);
    gl.insert(gl.end(), reinterpret_cast<uint8_t *>(&ge), reinterpret_cast<uint8_t *>(&ge) + sizeof(ge));
    gl.insert(gl.end(), sprp.begin(), sprp.end());
    bsp.lumps[LUMP_GAME_LUMP] = std::move(gl);
    if (!bsp.save(bsp_p.string(), &err)) {
      std::cerr << "Error saving BSP (-onlyprops): " << err << "\n";
      return 1;
    }
    std::cout << "Updated " << sp_lumps.size() << " static prop(s) in " << bsp_p.string() << "\n";
    return 0;
  }

  // Fast -onlyents mode: update LUMP_ENTITIES in an existing BSP without recompiling geometry/VIS/RAD
  if (only_ents) {
    std::filesystem::path bsp_p(vmf_path);
    bsp_p.replace_extension(".bsp");
    BspFile bsp;
    if (!bsp.load(bsp_p.string(), &err)) {
      std::cerr << "Error loading existing BSP for -onlyents: " << err << "\n";
      return 1;
    }
    std::ostringstream ent_lump;
    auto emit_kv = [&](const VmfBlock &blk, const std::string &override_model = "") {
      ent_lump << "{\n";
      bool wrote_model = false;
      for (const auto &p : blk.properties) {
        if (p.key == "id") continue;
        if (p.key == "model" && !override_model.empty()) {
          ent_lump << "\"model\" \"" << override_model << "\"\n";
          wrote_model = true;
        } else {
          ent_lump << '"' << p.key << "\" \"" << p.value << "\"\n";
        }
      }
      if (!override_model.empty() && !wrote_model) {
        ent_lump << "\"model\" \"" << override_model << "\"\n";
      }
      if (const auto *conns = blk.find_child("connections")) {
        for (const auto &cp : conns->properties) {
          ent_lump << '"' << cp.key << "\" \"" << cp.value << "\"\n";
        }
      }
      ent_lump << "}\n";
    };
    if (const auto *world = doc.find_block("world")) emit_kv(*world);
    int sub_idx = 0;
    for (const auto *ent : doc.find_blocks("entity")) {
      std::string ecls;
      if (auto cls_p = ent->get_property("classname")) {
        ecls = *cls_p;
        std::transform(ecls.begin(), ecls.end(), ecls.begin(), ::tolower);
      }
      if (ecls == "func_detail" || ecls == "func_viscluster" || ecls == "func_instance" ||
          ecls == "func_areaportal" || ecls == "func_occluder" || ecls == "env_cubemap" ||
          ecls == "info_overlay" || ecls == "prop_static" ||
          ecls == "info_lighting" || ecls == "func_detail_blocker") {
        continue;
      }
      auto solids = ent->find_children("solid");
      if (!solids.empty()) {
        ++sub_idx;
        emit_kv(*ent, "*" + std::to_string(sub_idx));
      } else {
        emit_kv(*ent);
      }
    }
    std::string ent_str = ent_lump.str();
    ent_str.push_back('\0');
    bsp.lumps[LUMP_ENTITIES].assign(ent_str.begin(), ent_str.end());
    if (!bsp.save(bsp_p.string(), &err)) {
      std::cerr << "Error saving BSP (-onlyents): " << err << "\n";
      return 1;
    }
    std::cout << "Updated LUMP_ENTITIES (" << ent_str.size() << " bytes) in " << bsp_p.string() << "\n";
    return 0;
  }

  // Expand func_instance blocks (recursive VMF inclusion with origin translation & $fixup replacement)
  {
    std::filesystem::path base_dir = std::filesystem::path(vmf_path).parent_path();
    std::vector<VmfBlock> extra_world_solids;
    std::vector<VmfBlock> extra_entities;
    int inst_expanded = 0;
    for (const auto *ent : doc.find_blocks("entity")) {
      auto cls_p = ent->get_property("classname");
      if (!cls_p) continue;
      std::string ecls = *cls_p;
      std::transform(ecls.begin(), ecls.end(), ecls.begin(), ::tolower);
      if (ecls != "func_instance") continue;
      auto file_p = ent->get_property("file");
      if (!file_p || file_p->empty()) continue;
      std::string rel = *file_p;
      std::replace(rel.begin(), rel.end(), '\\', '/');
      std::filesystem::path ipath = base_dir / rel;
      if (!std::filesystem::exists(ipath)) ipath.replace_extension(".vmf");
      if (!std::filesystem::exists(ipath)) continue;
      std::string ierr;
      VmfDocument idoc = VmfDocument::load_file(ipath.string(), &ierr);
      if (!ierr.empty() || idoc.blocks.empty()) continue;

      Vec3 ioff{0, 0, 0};
      if (auto op = ent->get_property("origin")) {
        std::istringstream iss(*op);
        iss >> ioff.x >> ioff.y >> ioff.z;
      }
      std::vector<std::pair<std::string, std::string>> fixups;
      for (const auto &p : ent->properties) {
        if (p.key.rfind("replace", 0) == 0) {
          auto sp = p.value.find(' ');
          if (sp != std::string::npos) {
            fixups.emplace_back(p.value.substr(0, sp), p.value.substr(sp + 1));
          }
        }
      }
      auto apply_fixups = [&](std::string &val) {
        for (const auto &[k, v] : fixups) {
          size_t pos = 0;
          while ((pos = val.find(k, pos)) != std::string::npos) {
            val.replace(pos, k.size(), v);
            pos += v.size();
          }
        }
      };
      auto translate_plane_str = [&](std::string &val) {
        std::string clean = val;
        for (char &ch : clean) if (ch == '(' || ch == ')') ch = ' ';
        std::istringstream iss(clean);
        double x1, y1, z1, x2, y2, z2, x3, y3, z3;
        if (iss >> x1 >> y1 >> z1 >> x2 >> y2 >> z2 >> x3 >> y3 >> z3) {
          std::ostringstream oss;
          oss << "(" << (x1 + ioff.x) << " " << (y1 + ioff.y) << " " << (z1 + ioff.z) << ") "
              << "(" << (x2 + ioff.x) << " " << (y2 + ioff.y) << " " << (z2 + ioff.z) << ") "
              << "(" << (x3 + ioff.x) << " " << (y3 + ioff.y) << " " << (z3 + ioff.z) << ")";
          val = oss.str();
        }
      };
      auto translate_solid = [&](VmfBlock sblk) {
        for (auto &ch : sblk.children) {
          if (ch.name == "side") {
            for (auto &p : ch.properties) {
              if (p.key == "plane") translate_plane_str(p.value);
              else apply_fixups(p.value);
            }
          }
        }
        return sblk;
      };
      if (const auto *iw = idoc.find_block("world")) {
        for (const auto *sb : iw->find_children("solid")) {
          extra_world_solids.push_back(translate_solid(*sb));
        }
      }
      for (const auto *ie : idoc.find_blocks("entity")) {
        VmfBlock ec = *ie;
        for (auto &p : ec.properties) {
          apply_fixups(p.value);
          if (p.key == "origin") {
            Vec3 eo{0, 0, 0};
            std::istringstream iss(p.value);
            if (iss >> eo.x >> eo.y >> eo.z) {
              std::ostringstream oss;
              oss << (eo.x + ioff.x) << " " << (eo.y + ioff.y) << " " << (eo.z + ioff.z);
              p.value = oss.str();
            }
          }
        }
        for (auto &ch : ec.children) {
          if (ch.name == "solid") ch = translate_solid(ch);
        }
        extra_entities.push_back(std::move(ec));
      }
      ++inst_expanded;
    }
    if (inst_expanded > 0) {
      for (auto &b : doc.blocks) {
        if (b.name == "world") {
          for (auto &s : extra_world_solids) b.children.push_back(std::move(s));
          break;
        }
      }
      for (auto &e : extra_entities) doc.blocks.push_back(std::move(e));
      std::cout << "Expanded " << inst_expanded << " func_instance(s)\n";
    }
  }

  std::vector<BrushSolid> world_brushes;
  std::vector<BspPlane> planes;
  std::vector<BspVertex> verts;
  std::vector<BspEdge> edges;
  std::vector<int32_t> surfedges;
  std::vector<BspFace> faces;
  std::vector<BspTexInfo> texinfos;
  std::vector<BspTexData> texdatas;
  std::vector<int32_t> texdata_string_table;
  std::string texdata_string_data;
  std::unordered_map<std::string, int32_t> mat_to_texdata;
  std::vector<BspBrush> bsp_brushes;
  std::vector<BspBrushSide> bsp_brushsides;
  std::vector<BBox> bsp_brush_boxes;
  std::vector<BBox> face_boxes;
  std::vector<uint16_t> leaffaces;
  std::vector<uint16_t> leafbrushes;
  std::vector<BspVertex> vertnormals;
  std::vector<uint16_t> vertnormalindices;
  std::unordered_map<std::string, uint16_t> vertnormal_map;

  auto get_or_add_vertnormal = [&](const Vec3 &n) -> uint16_t {
    int64_t nx = static_cast<int64_t>(std::llround(n.x * 1000.0));
    int64_t ny = static_cast<int64_t>(std::llround(n.y * 1000.0));
    int64_t nz = static_cast<int64_t>(std::llround(n.z * 1000.0));
    std::string key = std::to_string(nx) + "," + std::to_string(ny) + "," + std::to_string(nz);
    auto it = vertnormal_map.find(key);
    if (it != vertnormal_map.end()) return it->second;
    if (vertnormals.size() >= 65534) return static_cast<uint16_t>(vertnormals.size() - 1);
    uint16_t idx = static_cast<uint16_t>(vertnormals.size());
    vertnormals.push_back({{static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)}});
    vertnormal_map.emplace(std::move(key), idx);
    return idx;
  };

  // Mount Source game VPKs + loose assets + optional donor BSP LUMP_PAKFILE for real VTF reflectivity & texture dimensions
  AssetManager assets;
  std::vector<uint8_t> donor_pak_bytes;
  if (!pak_donor_bsp.empty() && std::filesystem::exists(pak_donor_bsp)) {
    BspFile donor;
    std::string derr;
    if (donor.load(pak_donor_bsp, &derr) && !donor.lumps[LUMP_PAKFILE].empty()) {
      donor_pak_bytes = std::move(donor.lumps[LUMP_PAKFILE]);
      assets.add_pak_buffer(donor_pak_bytes);
    }
  }
  assets.mount_default_source_games(game_dir);

  struct MaterialMeta {
    bool is_water = false;
    bool is_trans = false;
  };
  std::unordered_map<std::string, MaterialMeta> mat_meta_cache;
  size_t resolved_vtf_mats = 0;

  auto get_or_add_texdata = [&](const std::string &mat) -> int32_t {
    auto it = mat_to_texdata.find(mat);
    if (it != mat_to_texdata.end()) return it->second;
    int32_t str_id = static_cast<int32_t>(texdata_string_table.size());
    texdata_string_table.push_back(static_cast<int32_t>(texdata_string_data.size()));
    texdata_string_data += mat;
    texdata_string_data.push_back('\0');
    BspTexData td{};
    td.nameStringTableID = str_id;

    // Resolve real VMT + VTF to compute true linear RGB reflectivity & exact width/height!
    MaterialMeta meta{};
    VmtMaterial vmt;
    std::string tex_name = mat;
    if (assets.load_vmt(mat, vmt)) {
      std::string sh = vmt.shader;
      std::transform(sh.begin(), sh.end(), sh.begin(), ::tolower);
      if (sh.find("water") != std::string::npos) meta.is_water = true;
      if (vmt.translucent || vmt.alphatest) meta.is_trans = true;
      if (!vmt.basetexture.empty()) tex_name = vmt.basetexture;
    }
    VtfImage vtf;
    if (assets.load_vtf(tex_name, vtf) && vtf.width > 0 && vtf.height > 0 && !vtf.rgba.empty()) {
      td.width = td.view_width = static_cast<int32_t>(vtf.width);
      td.height = td.view_height = static_cast<int32_t>(vtf.height);
      size_t npix = static_cast<size_t>(vtf.width) * static_cast<size_t>(vtf.height);
      size_t stride = std::max<size_t>(1, npix / 2048);
      double sr = 0.0, sg = 0.0, sb = 0.0;
      size_t cnt = 0;
      for (size_t pi = 0; pi < npix && (pi * 4 + 3) < vtf.rgba.size(); pi += stride) {
        double r = static_cast<double>(vtf.rgba[pi * 4 + 0]) / 255.0;
        double g = static_cast<double>(vtf.rgba[pi * 4 + 1]) / 255.0;
        double b = static_cast<double>(vtf.rgba[pi * 4 + 2]) / 255.0;
        sr += std::pow(r, 2.2);
        sg += std::pow(g, 2.2);
        sb += std::pow(b, 2.2);
        ++cnt;
      }
      if (cnt > 0) {
        td.reflectivity[0] = static_cast<float>(std::clamp(sr / cnt, 0.02, 0.98));
        td.reflectivity[1] = static_cast<float>(std::clamp(sg / cnt, 0.02, 0.98));
        td.reflectivity[2] = static_cast<float>(std::clamp(sb / cnt, 0.02, 0.98));
      }
      ++resolved_vtf_mats;
    }
    mat_meta_cache[mat] = meta;

    int32_t td_idx = static_cast<int32_t>(texdatas.size());
    texdatas.push_back(td);
    mat_to_texdata[mat] = td_idx;
    return td_idx;
  };

  auto is_non_rendering_material = [](const std::string &mat) -> bool {
    std::string ml = mat;
    std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
    static const char *kSkipTokens[] = {
        "toolsnodraw", "toolsskip", "toolshint", "toolsclip", "toolsplayerclip",
        "toolsnpcclip", "toolstrigger", "toolsinvisible", "toolsblockbullets",
        "toolsblocklight", "toolsareaportal", "toolsoccluder", "toolsorigin",
        "toolsfog", "toolsblack",
    };
    for (const char *tok : kSkipTokens) {
      if (ml.find(tok) != std::string::npos) return true;
    }
    return false;
  };

  auto is_hint_or_skip_brush = [](const BrushSolid &solid) -> bool {
    for (const auto &s : solid.sides) {
      std::string ml = s.material;
      std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
      if (ml.find("toolshint") != std::string::npos || ml.find("toolsskip") != std::string::npos) {
        return true;
      }
    }
    return false;
  };

  // Deduplication hash maps (matches original Valve vbsp limits: verts < 65535, texinfos < 12288, planes < 65535)
  std::unordered_map<std::string, uint16_t> vert_map;
  auto get_or_add_vertex = [&](double x, double y, double z) -> uint16_t {
    int64_t qx = static_cast<int64_t>(std::llround(x * 8.0));
    int64_t qy = static_cast<int64_t>(std::llround(y * 8.0));
    int64_t qz = static_cast<int64_t>(std::llround(z * 8.0));
    std::string key = std::to_string(qx) + "," + std::to_string(qy) + "," + std::to_string(qz);
    auto it = vert_map.find(key);
    if (it != vert_map.end()) return it->second;
    if (verts.size() >= 65534) return static_cast<uint16_t>(verts.size() - 1);
    uint16_t idx = static_cast<uint16_t>(verts.size());
    verts.push_back({{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)}});
    vert_map.emplace(std::move(key), idx);
    return idx;
  };

  std::unordered_map<std::string, uint16_t> plane_map;
  auto get_or_add_plane = [&](const Plane &pl) -> uint16_t {
    int64_t nx = static_cast<int64_t>(std::llround(pl.normal.x * 1000.0));
    int64_t ny = static_cast<int64_t>(std::llround(pl.normal.y * 1000.0));
    int64_t nz = static_cast<int64_t>(std::llround(pl.normal.z * 1000.0));
    int64_t dd = static_cast<int64_t>(std::llround(pl.dist * 16.0));
    std::string key = std::to_string(nx) + "," + std::to_string(ny) + "," + std::to_string(nz) + "," + std::to_string(dd);
    auto it = plane_map.find(key);
    if (it != plane_map.end()) return it->second;
    if (planes.size() >= 65534) return static_cast<uint16_t>(planes.size() - 1);
    uint16_t pnum = static_cast<uint16_t>(planes.size());
    BspPlane bp{};
    bp.normal[0] = static_cast<float>(pl.normal.x);
    bp.normal[1] = static_cast<float>(pl.normal.y);
    bp.normal[2] = static_cast<float>(pl.normal.z);
    bp.dist = static_cast<float>(pl.dist);
    double ax = std::abs(pl.normal.x), ay = std::abs(pl.normal.y), az = std::abs(pl.normal.z);
    if (ax >= 0.9999) bp.type = 0;
    else if (ay >= 0.9999) bp.type = 1;
    else if (az >= 0.9999) bp.type = 2;
    else if (ax >= ay && ax >= az) bp.type = 3;
    else if (ay >= ax && ay >= az) bp.type = 4;
    else bp.type = 5;
    planes.push_back(bp);
    plane_map.emplace(std::move(key), pnum);
    return pnum;
  };

  std::unordered_map<std::string, int16_t> texinfo_map;
  auto get_or_add_texinfo = [&](const BrushSide &s) -> int16_t {
    BspTexInfo ti{};
    double us = (std::abs(s.uv.uaxis.scale) > 1e-6) ? s.uv.uaxis.scale : 0.25;
    double vs = (std::abs(s.uv.vaxis.scale) > 1e-6) ? s.uv.vaxis.scale : 0.25;
    ti.textureVecs[0][0] = static_cast<float>(s.uv.uaxis.axis.x / us);
    ti.textureVecs[0][1] = static_cast<float>(s.uv.uaxis.axis.y / us);
    ti.textureVecs[0][2] = static_cast<float>(s.uv.uaxis.axis.z / us);
    ti.textureVecs[0][3] = static_cast<float>(s.uv.uaxis.offset);
    ti.textureVecs[1][0] = static_cast<float>(s.uv.vaxis.axis.x / vs);
    ti.textureVecs[1][1] = static_cast<float>(s.uv.vaxis.axis.y / vs);
    ti.textureVecs[1][2] = static_cast<float>(s.uv.vaxis.axis.z / vs);
    ti.textureVecs[1][3] = static_cast<float>(s.uv.vaxis.offset);
    // 32 HU per luxel so large faces (up to 1024 HU) fit cleanly inside 32 luxels without UV overflow
    ti.lightmapVecs[0][0] = static_cast<float>(s.uv.uaxis.axis.x / 32.0);
    ti.lightmapVecs[0][1] = static_cast<float>(s.uv.uaxis.axis.y / 32.0);
    ti.lightmapVecs[0][2] = static_cast<float>(s.uv.uaxis.axis.z / 32.0);
    ti.lightmapVecs[0][3] = 0.0f;
    ti.lightmapVecs[1][0] = static_cast<float>(s.uv.vaxis.axis.x / 32.0);
    ti.lightmapVecs[1][1] = static_cast<float>(s.uv.vaxis.axis.y / 32.0);
    ti.lightmapVecs[1][2] = static_cast<float>(s.uv.vaxis.axis.z / 32.0);
    ti.lightmapVecs[1][3] = 0.0f;
    ti.texdata = get_or_add_texdata(s.material);
    const MaterialMeta &mmeta = mat_meta_cache[s.material];
    std::string ml = s.material;
    std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
    if (ml.find("toolsskybox2d") != std::string::npos) {
      ti.flags = 0x0002 | 0x0400;  // SURF_SKY2D | SURF_NOLIGHT
    } else if (ml.find("toolsskybox") != std::string::npos) {
      ti.flags = 0x0004 | 0x0400;  // SURF_SKY | SURF_NOLIGHT
    } else if (mmeta.is_water || ml.find("water") != std::string::npos) {
      ti.flags = 0x0008 | 0x0400;  // SURF_WARP | SURF_NOLIGHT
    } else if (mmeta.is_trans || ml.find("glass") != std::string::npos || ml.find("window") != std::string::npos) {
      ti.flags = 0x0010;  // SURF_TRANS
    }

    // Quantize key so identical materials & aligned UVs share the same texinfo (< 12288 limit!)
    std::ostringstream ks;
    ks << ti.texdata << ':';
    for (int r = 0; r < 2; ++r)
      for (int c = 0; c < 4; ++c)
        ks << static_cast<int64_t>(std::llround(ti.textureVecs[r][c] * 100.0f)) << ',';
    std::string key = ks.str();
    auto it = texinfo_map.find(key);
    if (it != texinfo_map.end()) return it->second;
    if (texinfos.size() >= 12280) return static_cast<int16_t>(texinfos.size() - 1);
    int16_t ti_idx = static_cast<int16_t>(texinfos.size());
    texinfos.push_back(ti);
    texinfo_map.emplace(std::move(key), ti_idx);
    return ti_idx;
  };

  std::vector<BspDispInfo> disp_infos;
  std::vector<BspDispVert> disp_verts;
  std::vector<BspDispTri> disp_tris;
  std::vector<BspCubemapSample> cubemaps;
  std::vector<BspOverlay> overlays;

  struct PendingSubmodel {
    int32_t model_idx = 0;
    BBox bounds;
    int32_t firstface = 0;
    int32_t numfaces = 0;
    std::vector<uint16_t> face_indices;
    std::vector<uint16_t> brush_indices;
    std::vector<BrushSolid> phys_brushes;
  };
  std::vector<PendingSubmodel> submodels;
  std::vector<BrushSolid> world_phys_brushes;
  size_t world_face_count = 0;
  size_t world_brush_count = 0;

  struct WaterVolume {
    BBox box;
    float surfaceZ = 0.0f;
    float minZ = 0.0f;
    int16_t surfaceTexInfoID = 0;
    int16_t waterDataID = 0;
  };
  std::vector<WaterVolume> water_volumes;

  auto is_water_solid = [&](const BrushSolid &solid) -> bool {
    for (const auto &s : solid.sides) {
      std::string ml = s.material;
      std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
      if (ml.find("water") != std::string::npos) return true;
      auto mit = mat_meta_cache.find(s.material);
      if (mit != mat_meta_cache.end() && mit->second.is_water) return true;
    }
    return false;
  };

  size_t culled_tool_faces = 0;
  auto add_brush = [&](const BrushSolid &solid, bool emit_render_faces = true,
                       const VmfBlock *src_solid_blk = nullptr,
                       PendingSubmodel *sub_out = nullptr) {
    // HINT/SKIP brushes are non-solid vis-splitters: never emit collision brushes or render faces
    if (is_hint_or_skip_brush(solid)) {
      culled_tool_faces += solid.sides.size();
      return;
    }
    bool water_brush = is_water_solid(solid);
    if (water_brush && no_water) {
      culled_tool_faces += solid.sides.size();
      return;
    }

    // Check if any side on this brush has a VMF dispinfo block (displacement terrain!)
    std::vector<const VmfBlock *> side_disps(solid.sides.size(), nullptr);
    bool has_any_disp = false;
    if (src_solid_blk != nullptr && sub_out == nullptr) {
      auto vmf_sides = src_solid_blk->find_children("side");
      for (size_t i = 0; i < std::min(vmf_sides.size(), solid.sides.size()); ++i) {
        if (const auto *db = vmf_sides[i]->find_child("dispinfo")) {
          side_disps[i] = db;
          has_any_disp = true;
        }
      }
    }

    if (water_brush && sub_out == nullptr) {
      BBox wb = solid.bounds();
      if (wb.valid()) {
        int16_t top_ti = 0;
        for (const auto &s : solid.sides) {
          if (s.plane.normal.z > 0.5) {
            top_ti = get_or_add_texinfo(s);
            break;
          }
        }
        water_volumes.push_back({wb, static_cast<float>(wb.maxs.z), static_cast<float>(wb.mins.z), top_ti, -1});
      }
    }

    if (!has_any_disp) {
      BspBrush bb{};
      bb.firstside = static_cast<int32_t>(bsp_brushsides.size());
      bb.numsides = static_cast<int32_t>(solid.sides.size());
      bb.contents = water_brush ? 0x20 : 1;  // CONTENTS_WATER (0x20) vs CONTENTS_SOLID (0x01)
      uint16_t b_idx = static_cast<uint16_t>(bsp_brushes.size());
      if (bsp_brushes.size() < 65534) {
        if (sub_out) {
          sub_out->brush_indices.push_back(b_idx);
        } else {
          leafbrushes.push_back(b_idx);
        }
      }
      bsp_brushes.push_back(bb);
      bsp_brush_boxes.push_back(solid.bounds());
      // Collect solid brushes for VPhysics LUMP_PHYSCOLLIDE (skip skybox, water, triggers)
      bool is_phys_solid = emit_render_faces;
      if (is_phys_solid) {
        bool all_non_phys = true;
        for (const auto &s : solid.sides) {
          std::string lm = s.material;
          std::transform(lm.begin(), lm.end(), lm.begin(), ::tolower);
          if (lm.find("skybox") == std::string::npos && lm.find("water") == std::string::npos &&
              lm.find("trigger") == std::string::npos && lm.find("areaportal") == std::string::npos &&
              lm.find("occluder") == std::string::npos && lm.find("playerclip") == std::string::npos) {
            all_non_phys = false;
            break;
          }
        }
        is_phys_solid = !all_non_phys;
      }
      if (is_phys_solid) {
        if (sub_out) {
          sub_out->phys_brushes.push_back(solid);
        } else {
          world_phys_brushes.push_back(solid);
        }
      }
    }

    for (size_t si = 0; si < solid.sides.size(); ++si) {
      const auto &s = solid.sides[si];
      uint16_t pnum = get_or_add_plane(s.plane);
      int16_t ti_idx = get_or_add_texinfo(s);

      if (!has_any_disp) {
        BspBrushSide bbs{};
        bbs.planenum = pnum;
        bbs.texinfo = ti_idx;
        bsp_brushsides.push_back(bbs);
      }

      // Valve VBSP rule: on a displacement brush, ONLY displacement faces render!
      if (has_any_disp && side_disps[si] == nullptr) {
        culled_tool_faces++;
        continue;
      }

      if (!emit_render_faces || is_non_rendering_material(s.material)) {
        culled_tool_faces++;
        continue;
      }

      // Source Engine / Garry's Mod hard limit: MAX_MAP_SURFACES = 32768
      if (s.winding.size() >= 3 && faces.size() < 32760) {
        BspFace bf{};
        bf.planenum = pnum;
        bf.firstedge = static_cast<int32_t>(surfedges.size());
        bf.numedges = static_cast<int16_t>(s.winding.size());
        bf.texinfo = ti_idx;
        bf.surfaceFogVolumeID = -1;
        bf.area = static_cast<float>(s.winding.area());
        bf.origFace = static_cast<int32_t>(faces.size());
        bf.smoothingGroups = static_cast<uint32_t>(s.uv.smoothing_groups);

        // Compile Displacement into LUMP_DISPINFO / LUMP_DISP_VERTS / LUMP_DISP_TRIS!
        if (side_disps[si] != nullptr && s.winding.size() == 4) {
          Displacement disp;
          if (Displacement::from_vmf(*side_disps[si], disp) && disp.power >= 2 && disp.power <= 4) {
            int16_t disp_idx = static_cast<int16_t>(disp_infos.size());
            BspDispInfo di{};
            di.startPosition[0] = static_cast<float>(disp.start_position.x);
            di.startPosition[1] = static_cast<float>(disp.start_position.y);
            di.startPosition[2] = static_cast<float>(disp.start_position.z);
            di.DispVertStart = static_cast<int32_t>(disp_verts.size());
            di.DispTriStart = static_cast<int32_t>(disp_tris.size());
            di.power = disp.power;
            di.minTess = 0;
            di.smoothingAngle = 0.0f;
            di.contents = 1;
            di.MapFace = static_cast<uint16_t>(faces.size());
            di.LightmapAlphaStart = 0;
            di.LightmapSamplePositionStart = 0;
            // Initialize all 4x2 CDispSubNeighbor::m_iNeighbor (uint16) to 0xFFFF (no neighbor)
            for (int e = 0; e < 8; ++e) {
              di.neighbors[e * 6 + 0] = 0xFF;
              di.neighbors[e * 6 + 1] = 0xFF;
            }
            int nv = disp.num_verts();
            for (int k = 0; k < nv; ++k) {
              BspDispVert dv{};
              if (static_cast<size_t>(k) < disp.normals.size()) {
                dv.vec[0] = static_cast<float>(disp.normals[static_cast<size_t>(k)].x);
                dv.vec[1] = static_cast<float>(disp.normals[static_cast<size_t>(k)].y);
                dv.vec[2] = static_cast<float>(disp.normals[static_cast<size_t>(k)].z);
              }
              double dval = (static_cast<size_t>(k) < disp.distances.size())
                                ? disp.distances[static_cast<size_t>(k)]
                                : 0.0;
              dv.dist = static_cast<float>(dval + disp.elevation);
              dv.alpha = (static_cast<size_t>(k) < disp.alphas.size())
                             ? static_cast<float>(disp.alphas[static_cast<size_t>(k)])
                             : 0.0f;
              disp_verts.push_back(dv);
            }
            int sv = disp.side_verts();
            int ntris = 2 * (sv - 1) * (sv - 1);
            for (int k = 0; k < ntris; ++k) {
              BspDispTri dt{};
              dt.tags = (static_cast<size_t>(k) < disp.triangle_tags.size())
                            ? static_cast<uint16_t>(disp.triangle_tags[static_cast<size_t>(k)] | 0x0001)
                            : 0x0001;
              disp_tris.push_back(dt);
            }
            disp_infos.push_back(di);
            bf.dispinfo = disp_idx;
          }
        }

        // Compute real lightmap extents in luxels (32 HU/luxel)
        const BspTexInfo &ti_ref = texinfos[static_cast<size_t>(ti_idx)];
        double min_lu = 1e18, max_lu = -1e18, min_lv = 1e18, max_lv = -1e18;
        uint16_t vn_idx = get_or_add_vertnormal(s.plane.normal);
        std::vector<uint16_t> face_verts;
        face_verts.reserve(s.winding.size());
        BBox fbox;
        for (const auto &pt : s.winding.pts) {
          face_verts.push_back(get_or_add_vertex(pt.x, pt.y, pt.z));
          vertnormalindices.push_back(vn_idx);
          fbox.expand(pt);
          double lu = pt.x * ti_ref.lightmapVecs[0][0] + pt.y * ti_ref.lightmapVecs[0][1] +
                      pt.z * ti_ref.lightmapVecs[0][2] + ti_ref.lightmapVecs[0][3];
          double lv = pt.x * ti_ref.lightmapVecs[1][0] + pt.y * ti_ref.lightmapVecs[1][1] +
                      pt.z * ti_ref.lightmapVecs[1][2] + ti_ref.lightmapVecs[1][3];
          min_lu = std::min(min_lu, lu);
          max_lu = std::max(max_lu, lu);
          min_lv = std::min(min_lv, lv);
          max_lv = std::max(max_lv, lv);
        }
        int32_t lmin_u = static_cast<int32_t>(std::floor(min_lu));
        int32_t lmin_v = static_cast<int32_t>(std::floor(min_lv));
        int32_t lsz_u = std::clamp(static_cast<int32_t>(std::ceil(max_lu)) - lmin_u, 4, 32);
        int32_t lsz_v = std::clamp(static_cast<int32_t>(std::ceil(max_lv)) - lmin_v, 4, 32);
        bf.lightmapTextureMinsInLuxels[0] = lmin_u;
        bf.lightmapTextureMinsInLuxels[1] = lmin_v;
        bf.lightmapTextureSizeInLuxels[0] = lsz_u;
        bf.lightmapTextureSizeInLuxels[1] = lsz_v;
        for (size_t k = 0; k < face_verts.size(); ++k) {
          BspEdge e{};
          e.v[0] = face_verts[k];
          e.v[1] = face_verts[(k + 1) % face_verts.size()];
          int32_t e_idx = static_cast<int32_t>(edges.size());
          edges.push_back(e);
          surfedges.push_back(e_idx);
        }
        uint16_t f_idx = static_cast<uint16_t>(faces.size());
        if (sub_out) {
          sub_out->face_indices.push_back(f_idx);
        } else {
          leaffaces.push_back(f_idx);
        }
        faces.push_back(bf);
        face_boxes.push_back(fbox);
      }
    }
  };

  // Edge 0 is reserved in Valve BSP format
  edges.push_back({{0, 0}});

  struct PendingWorldSolid {
    BrushSolid solid;
    const VmfBlock *sblk = nullptr;
    bool is_structural = true;
    bool is_opaque_occluder = false;
    BBox box;
  };
  std::vector<PendingWorldSolid> pending_world;
  BBox world_bounds;

  auto classify_opaque_occluder = [&](const BrushSolid &solid, const VmfBlock *sblk) -> bool {
    if (is_hint_or_skip_brush(solid)) return false;
    if (sblk != nullptr) {
      for (const auto *sd : sblk->find_children("side")) {
        if (sd->find_child("dispinfo") != nullptr) return false;
      }
    }
    for (const auto &s : solid.sides) {
      std::string ml = s.material;
      std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
      if (ml.find("water") != std::string::npos || ml.find("glass") != std::string::npos ||
          ml.find("window") != std::string::npos || ml.find("grate") != std::string::npos ||
          ml.find("fence") != std::string::npos || ml.find("trigger") != std::string::npos ||
          ml.find("clip") != std::string::npos || ml.find("areaportal") != std::string::npos ||
          ml.find("occluder") != std::string::npos || ml.find("invisible") != std::string::npos) {
        return false;
      }
    }
    return true;
  };

  if (const auto *world = doc.find_block("world")) {
    for (const auto *sblk : world->find_children("solid")) {
      BrushSolid solid;
      if (!BrushSolid::from_vmf(*sblk, solid, &err)) {
        std::cerr << "Warning: skipping invalid world solid: " << err << "\n";
        continue;
      }
      BBox sb = solid.bounds();
      if (sb.valid()) {
        world_bounds.expand(sb.mins);
        world_bounds.expand(sb.maxs);
      }
      bool opq = classify_opaque_occluder(solid, sblk);
      pending_world.push_back({std::move(solid), sblk, true, opq, sb});
    }
  }
  for (const auto *ent : doc.find_blocks("entity")) {
    std::string ecls;
    if (auto cls_p = ent->get_property("classname")) {
      ecls = *cls_p;
      std::transform(ecls.begin(), ecls.end(), ecls.begin(), ::tolower);
    }
    if (ecls == "func_detail" && !no_detail) {
      for (const auto *sblk : ent->find_children("solid")) {
        BrushSolid solid;
        if (BrushSolid::from_vmf(*sblk, solid)) {
          BBox sb = solid.bounds();
          bool opq = classify_opaque_occluder(solid, sblk);
          pending_world.push_back({std::move(solid), sblk, false, opq, sb});
        }
      }
    }
  }

  // Spatial XY grid (256 HU cells) for fast O(1) hidden interior face culling (FillOutside-style)
  std::unordered_map<int64_t, std::vector<size_t>> occluder_grid;
  auto grid_key = [](int gx, int gy) -> int64_t {
    return (static_cast<int64_t>(gx) << 32) ^ static_cast<uint32_t>(gy);
  };
  if (!no_cull_hidden) {
    for (size_t idx = 0; idx < pending_world.size(); ++idx) {
      if (!pending_world[idx].is_opaque_occluder || !pending_world[idx].box.valid()) continue;
      const BBox &b = pending_world[idx].box;
      int x0 = static_cast<int>(std::floor(b.mins.x / 256.0));
      int x1 = static_cast<int>(std::floor(b.maxs.x / 256.0));
      int y0 = static_cast<int>(std::floor(b.mins.y / 256.0));
      int y1 = static_cast<int>(std::floor(b.maxs.y / 256.0));
      if ((x1 - x0 + 1) * (y1 - y0 + 1) > 64) continue;  // skip giant map-wide sky slabs from grid
      for (int gx = x0; gx <= x1; ++gx) {
        for (int gy = y0; gy <= y1; ++gy) {
          occluder_grid[grid_key(gx, gy)].push_back(idx);
        }
      }
    }
  }

  size_t culled_hidden_faces = 0;
  auto is_face_buried = [&](size_t self_idx, const BrushSide &s) -> bool {
    if (no_cull_hidden || s.winding.size() < 3) return false;
    Vec3 cen{};
    for (const auto &pt : s.winding.pts) cen += pt;
    cen = cen / static_cast<double>(s.winding.pts.size());
    Vec3 out_cen = cen + s.plane.normal * 0.5;
    // 1. Faces strictly on the outer shell of the map facing directly into the void
    if (world_bounds.valid()) {
      if (out_cen.x < world_bounds.mins.x - 0.1 || out_cen.x > world_bounds.maxs.x + 0.1 ||
          out_cen.y < world_bounds.mins.y - 0.1 || out_cen.y > world_bounds.maxs.y + 0.1 ||
          out_cen.z < world_bounds.mins.z - 0.1 || out_cen.z > world_bounds.maxs.z + 0.1) {
        return true;
      }
    }
    // 2. Faces completely buried inside another touching opaque solid brush
    std::vector<Vec3> samples;
    samples.reserve(s.winding.size() + 1);
    samples.push_back(out_cen);
    for (const auto &pt : s.winding.pts) {
      samples.push_back(cen * 0.15 + pt * 0.85 + s.plane.normal * 0.5);
    }
    int gx = static_cast<int>(std::floor(out_cen.x / 256.0));
    int gy = static_cast<int>(std::floor(out_cen.y / 256.0));
    auto it = occluder_grid.find(grid_key(gx, gy));
    if (it == occluder_grid.end()) return false;
    for (size_t oi : it->second) {
      if (oi == self_idx) continue;
      const auto &ob = pending_world[oi];
      if (out_cen.x < ob.box.mins.x || out_cen.x > ob.box.maxs.x ||
          out_cen.y < ob.box.mins.y || out_cen.y > ob.box.maxs.y ||
          out_cen.z < ob.box.mins.z || out_cen.z > ob.box.maxs.z) {
        continue;
      }
      bool all_inside = true;
      for (const auto &sp : samples) {
        if (!point_inside_brush(sp, ob.solid, -0.02)) {
          all_inside = false;
          break;
        }
      }
      if (all_inside) return true;
    }
    return false;
  };

  for (size_t idx = 0; idx < pending_world.size(); ++idx) {
    auto &pw = pending_world[idx];
    // Mark buried non-displacement faces as tools/toolsnodraw on a lightweight copy for face emission
    BrushSolid emit_solid = pw.solid;
    bool has_disp = false;
    if (pw.sblk != nullptr) {
      for (const auto *sd : pw.sblk->find_children("side")) {
        if (sd->find_child("dispinfo") != nullptr) { has_disp = true; break; }
      }
    }
    if (!has_disp && !is_hint_or_skip_brush(emit_solid)) {
      for (auto &sd : emit_solid.sides) {
        if (!is_non_rendering_material(sd.material) && is_face_buried(idx, sd)) {
          sd.material = "tools/toolsnodraw";
          ++culled_hidden_faces;
        }
      }
    }
    add_brush(emit_solid, true, pw.sblk, nullptr);
    if (pw.is_structural) {
      world_brushes.push_back(std::move(pw.solid));
    }
  }
  if (culled_hidden_faces > 0) {
    std::cout << "FillOutside hidden-face culling removed " << culled_hidden_faces
              << " buried/void-facing surface(s)\n";
  }
  if (resolved_vtf_mats > 0) {
    std::cout << "Resolved VTF reflectivity & dimensions for " << resolved_vtf_mats << " material(s)\n";
  }
  world_face_count = faces.size();
  world_brush_count = bsp_brushes.size();

  // FixTjuncs: insert collinear T-junction vertices into world face edges to eliminate hairline cracks!
  if (!no_tjunc && world_face_count > 0 && verts.size() > 3 && surfedges.size() < 400000) {
    constexpr double kCellSz = 64.0;
    auto vgrid_key = [](int gx, int gy, int gz) -> int64_t {
      return (static_cast<int64_t>(gx & 0x1FFFFF) << 42) |
             (static_cast<int64_t>(gy & 0x1FFFFF) << 21) |
             static_cast<int64_t>(gz & 0x1FFFFF);
    };
    std::unordered_map<int64_t, std::vector<uint16_t>> vgrid;
    vgrid.reserve(verts.size());
    for (size_t vi = 0; vi < verts.size(); ++vi) {
      int gx = static_cast<int>(std::floor(verts[vi].point[0] / kCellSz));
      int gy = static_cast<int>(std::floor(verts[vi].point[1] / kCellSz));
      int gz = static_cast<int>(std::floor(verts[vi].point[2] / kCellSz));
      vgrid[vgrid_key(gx, gy, gz)].push_back(static_cast<uint16_t>(vi));
    }

    std::vector<BspEdge> new_edges;
    new_edges.reserve(edges.size() + 1024);
    new_edges.push_back({{0, 0}});
    std::vector<int32_t> new_surfedges;
    new_surfedges.reserve(surfedges.size() + 1024);
    std::vector<uint16_t> new_vni;
    new_vni.reserve(vertnormalindices.size() + 1024);
    size_t tjuncs_fixed = 0;

    for (size_t fi = 0; fi < world_face_count; ++fi) {
      auto &f = faces[fi];
      int orig_first = f.firstedge;
      int orig_num = f.numedges;
      uint16_t face_vni = (orig_first >= 0 && static_cast<size_t>(orig_first) < vertnormalindices.size())
                              ? vertnormalindices[static_cast<size_t>(orig_first)]
                              : 0;
      std::vector<uint16_t> fverts;
      fverts.reserve(static_cast<size_t>(orig_num));
      for (int k = 0; k < orig_num; ++k) {
        int32_t se = surfedges[static_cast<size_t>(orig_first + k)];
        uint16_t v = (se >= 0) ? edges[static_cast<size_t>(se)].v[0] : edges[static_cast<size_t>(-se)].v[1];
        fverts.push_back(v);
      }

      std::vector<uint16_t> fixed_verts;
      if (f.dispinfo >= 0 || fverts.size() < 3) {
        fixed_verts = std::move(fverts);
      } else {
        fixed_verts.reserve(fverts.size() + 4);
        for (size_t k = 0; k < fverts.size(); ++k) {
          uint16_t va = fverts[k];
          uint16_t vb = fverts[(k + 1) % fverts.size()];
          fixed_verts.push_back(va);
          if (fixed_verts.size() >= 48) continue;

          Vec3 pa{verts[va].point[0], verts[va].point[1], verts[va].point[2]};
          Vec3 pb{verts[vb].point[0], verts[vb].point[1], verts[vb].point[2]};
          Vec3 ab = pb - pa;
          double len2 = ab.length_sq();
          if (len2 < 4.0) continue;
          double inv_len2 = 1.0 / len2;

          int gx0 = static_cast<int>(std::floor((std::min(pa.x, pb.x) - 0.2) / kCellSz));
          int gx1 = static_cast<int>(std::floor((std::max(pa.x, pb.x) + 0.2) / kCellSz));
          int gy0 = static_cast<int>(std::floor((std::min(pa.y, pb.y) - 0.2) / kCellSz));
          int gy1 = static_cast<int>(std::floor((std::max(pa.y, pb.y) + 0.2) / kCellSz));
          int gz0 = static_cast<int>(std::floor((std::min(pa.z, pb.z) - 0.2) / kCellSz));
          int gz1 = static_cast<int>(std::floor((std::max(pa.z, pb.z) + 0.2) / kCellSz));
          if ((gx1 - gx0 + 1) * (gy1 - gy0 + 1) * (gz1 - gz0 + 1) > 64) continue;

          std::vector<std::pair<double, uint16_t>> splits;
          for (int gx = gx0; gx <= gx1; ++gx) {
            for (int gy = gy0; gy <= gy1; ++gy) {
              for (int gz = gz0; gz <= gz1; ++gz) {
                auto git = vgrid.find(vgrid_key(gx, gy, gz));
                if (git == vgrid.end()) continue;
                for (uint16_t vc : git->second) {
                  if (vc == va || vc == vb) continue;
                  Vec3 pc{verts[vc].point[0], verts[vc].point[1], verts[vc].point[2]};
                  Vec3 ac = pc - pa;
                  double t = ac.dot(ab) * inv_len2;
                  if (t <= 0.005 || t >= 0.995) continue;
                  Vec3 proj = pa + ab * t;
                  if ((pc - proj).length_sq() < 0.0064) {  // < 0.08 HU perpendicular error
                    splits.emplace_back(t, vc);
                  }
                }
              }
            }
          }
          if (!splits.empty()) {
            std::sort(splits.begin(), splits.end(),
                      [](const auto &x, const auto &y) { return x.first < y.first; });
            double prev_t = 0.0;
            for (const auto &[t, vc] : splits) {
              if (t - prev_t > 0.005 && fixed_verts.size() < 48) {
                fixed_verts.push_back(vc);
                prev_t = t;
                ++tjuncs_fixed;
              }
            }
          }
        }
      }

      f.firstedge = static_cast<int32_t>(new_surfedges.size());
      f.numedges = static_cast<int16_t>(fixed_verts.size());
      for (size_t k = 0; k < fixed_verts.size(); ++k) {
        BspEdge e{};
        e.v[0] = fixed_verts[k];
        e.v[1] = fixed_verts[(k + 1) % fixed_verts.size()];
        int32_t e_idx = static_cast<int32_t>(new_edges.size());
        new_edges.push_back(e);
        new_surfedges.push_back(e_idx);
        new_vni.push_back(face_vni);
      }
    }
    edges = std::move(new_edges);
    surfedges = std::move(new_surfedges);
    vertnormalindices = std::move(new_vni);
    if (tjuncs_fixed > 0) {
      std::cout << "FixTjuncs inserted " << tjuncs_fixed << " collinear T-junction vertex/vertices\n";
    }
  }

  // Serialize entity lump text and collect point entities, submodels (*1..*N), cubemaps, overlays & static props
  std::ostringstream ent_lump;
  auto emit_entity_kv = [&](const VmfBlock &blk, const std::string &override_cls = "",
                            const std::string &override_model = "") {
    ent_lump << "{\n";
    bool wrote_model = false;
    for (const auto &p : blk.properties) {
      if (p.key == "id") continue;
      if (p.key == "classname" && !override_cls.empty()) {
        ent_lump << "\"classname\" \"" << override_cls << "\"\n";
      } else if (p.key == "model" && !override_model.empty()) {
        ent_lump << "\"model\" \"" << override_model << "\"\n";
        wrote_model = true;
      } else {
        ent_lump << '"' << p.key << "\" \"" << p.value << "\"\n";
      }
    }
    if (!override_model.empty() && !wrote_model) {
      ent_lump << "\"model\" \"" << override_model << "\"\n";
    }
    if (const auto *conns = blk.find_child("connections")) {
      for (const auto &cp : conns->properties) {
        ent_lump << '"' << cp.key << "\" \"" << cp.value << "\"\n";
      }
    }
    ent_lump << "}\n";
  };

  if (const auto *world = doc.find_block("world")) {
    emit_entity_kv(*world);
  }

  struct RawStaticProp {
    std::string model;
    float origin[3] = {0, 0, 0};
    float angles[3] = {0, 0, 0};
    uint8_t solid = 6;
    int32_t skin = 0;
    float fade_min = -1.0f;
    float fade_max = 0.0f;
  };
  std::vector<RawStaticProp> static_props;

  struct PendingAreaPortal {
    int32_t portal_key = 1;
    BBox box;
    int32_t planenum = 0;
    uint16_t first_vert = 0;
    uint16_t num_verts = 0;
  };
  std::vector<PendingAreaPortal> pending_areaportals;
  std::vector<BspVertex> clip_portal_verts;
  std::vector<BBox> viscluster_boxes;
  std::vector<BspOccluderData> occluder_datas;
  std::vector<BspOccluderPolyData> occluder_polys;
  std::vector<int32_t> occluder_vert_indices;

  auto emit_entity_kv_extra = [&](const VmfBlock &blk, const std::string &extra_k, const std::string &extra_v) {
    ent_lump << "{\n";
    bool wrote_extra = false;
    for (const auto &p : blk.properties) {
      if (p.key == "id") continue;
      if (p.key == extra_k) {
        ent_lump << '"' << extra_k << "\" \"" << extra_v << "\"\n";
        wrote_extra = true;
      } else {
        ent_lump << '"' << p.key << "\" \"" << p.value << "\"\n";
      }
    }
    if (!wrote_extra) {
      ent_lump << '"' << extra_k << "\" \"" << extra_v << "\"\n";
    }
    if (const auto *conns = blk.find_child("connections")) {
      for (const auto &cp : conns->properties) {
        ent_lump << '"' << cp.key << "\" \"" << cp.value << "\"\n";
      }
    }
    ent_lump << "}\n";
  };

  std::vector<Vec3> entity_origins;
  for (const auto *ent : doc.find_blocks("entity")) {
    Vec3 ent_orig{0, 0, 0};
    bool has_orig = false;
    if (auto orig = ent->get_property("origin")) {
      std::istringstream iss(*orig);
      if (iss >> ent_orig.x >> ent_orig.y >> ent_orig.z) {
        has_orig = true;
        entity_origins.push_back(ent_orig);
      }
    }
    std::string ecls;
    if (auto cls_p = ent->get_property("classname")) {
      ecls = *cls_p;
      std::transform(ecls.begin(), ecls.end(), ecls.begin(), ::tolower);
    }

    // Collect func_viscluster AABBs for visleaf cluster merging
    if (ecls == "func_viscluster") {
      BBox vcb;
      for (const auto *sblk : ent->find_children("solid")) {
        BrushSolid solid;
        if (BrushSolid::from_vmf(*sblk, solid)) {
          BBox sb = solid.bounds();
          if (sb.valid()) { vcb.expand(sb.mins); vcb.expand(sb.maxs); }
        }
      }
      if (vcb.valid()) viscluster_boxes.push_back(vcb);
      continue;
    }

    // Compile func_areaportal / func_areaportalwindow into LUMP_AREAPORTALS + LUMP_CLIPPORTALVERTS
    if (ecls == "func_areaportal" || ecls == "func_areaportalwindow") {
      BBox ap_box;
      const BrushSide *best_side = nullptr;
      double best_area = 0.0;
      std::vector<BrushSolid> ap_solids;
      for (const auto *sblk : ent->find_children("solid")) {
        BrushSolid solid;
        if (BrushSolid::from_vmf(*sblk, solid)) {
          BBox sb = solid.bounds();
          if (sb.valid()) { ap_box.expand(sb.mins); ap_box.expand(sb.maxs); }
          ap_solids.push_back(std::move(solid));
        }
      }
      for (const auto &sol : ap_solids) {
        for (const auto &sd : sol.sides) {
          double a = sd.winding.area();
          if (sd.winding.size() >= 3 && a > best_area) {
            best_area = a;
            best_side = &sd;
          }
        }
      }
      if (best_side && ap_box.valid() && clip_portal_verts.size() + best_side->winding.size() < 65530) {
        PendingAreaPortal pap{};
        pap.portal_key = static_cast<int32_t>(pending_areaportals.size() + 1);
        pap.box = ap_box;
        pap.planenum = static_cast<int32_t>(get_or_add_plane(best_side->plane));
        pap.first_vert = static_cast<uint16_t>(clip_portal_verts.size());
        pap.num_verts = static_cast<uint16_t>(best_side->winding.size());
        for (const auto &pt : best_side->winding.pts) {
          clip_portal_verts.push_back({{static_cast<float>(pt.x), static_cast<float>(pt.y), static_cast<float>(pt.z)}});
        }
        pending_areaportals.push_back(pap);
        emit_entity_kv_extra(*ent, "portalnumber", std::to_string(pap.portal_key));
      }
      continue;
    }

    // Compile func_occluder into LUMP_OCCLUSION (version 2)
    if (ecls == "func_occluder") {
      BspOccluderData od{};
      od.flags = 0;  // 0 = active by default; StartActive=0 -> 1 (OCCLUDER_FLAGS_INACTIVE)
      if (auto sa = ent->get_property("StartActive"); sa && std::atoi(sa->c_str()) == 0) {
        od.flags = 1;
      }
      od.firstpoly = static_cast<int32_t>(occluder_polys.size());
      od.area = 1;
      BBox ob;
      for (const auto *sblk : ent->find_children("solid")) {
        BrushSolid solid;
        if (!BrushSolid::from_vmf(*sblk, solid)) continue;
        bool has_explicit_occ = false;
        for (const auto &sd : solid.sides) {
          std::string ml = sd.material;
          std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
          if (ml.find("occluder") != std::string::npos) { has_explicit_occ = true; break; }
        }
        for (const auto &sd : solid.sides) {
          if (sd.winding.size() < 3) continue;
          std::string ml = sd.material;
          std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
          if (has_explicit_occ && ml.find("occluder") == std::string::npos) continue;
          BspOccluderPolyData op{};
          op.firstvertexindex = static_cast<int32_t>(occluder_vert_indices.size());
          op.vertexcount = static_cast<int32_t>(sd.winding.size());
          op.planenum = static_cast<int32_t>(get_or_add_plane(sd.plane));
          for (const auto &pt : sd.winding.pts) {
            occluder_vert_indices.push_back(static_cast<int32_t>(get_or_add_vertex(pt.x, pt.y, pt.z)));
            ob.expand(pt);
          }
          occluder_polys.push_back(op);
        }
      }
      od.polycount = static_cast<int32_t>(occluder_polys.size()) - od.firstpoly;
      if (od.polycount > 0 && ob.valid()) {
        od.mins[0] = static_cast<float>(ob.mins.x);
        od.mins[1] = static_cast<float>(ob.mins.y);
        od.mins[2] = static_cast<float>(ob.mins.z);
        od.maxs[0] = static_cast<float>(ob.maxs.x);
        od.maxs[1] = static_cast<float>(ob.maxs.y);
        od.maxs[2] = static_cast<float>(ob.maxs.z);
        int32_t occ_id = static_cast<int32_t>(occluder_datas.size());
        occluder_datas.push_back(od);
        emit_entity_kv_extra(*ent, "occludernumber", std::to_string(occ_id));
      }
      continue;
    }

    // Already merged into world geometry or compile-time-only Valve entities
    if (ecls == "func_detail" || ecls == "func_instance" ||
        ecls == "info_lighting" || ecls == "func_detail_blocker") {
      continue;
    }

    // Compile env_cubemap into LUMP_CUBEMAPS (42)
    if (ecls == "env_cubemap") {
      BspCubemapSample cm{};
      cm.origin[0] = static_cast<int32_t>(std::llround(ent_orig.x));
      cm.origin[1] = static_cast<int32_t>(std::llround(ent_orig.y));
      cm.origin[2] = static_cast<int32_t>(std::llround(ent_orig.z));
      if (auto sp = ent->get_property("cubemapsize")) cm.size = std::atoi(sp->c_str());
      cubemaps.push_back(cm);
      continue;
    }

    // Compile info_overlay into LUMP_OVERLAYS (45)
    if (ecls == "info_overlay") {
      auto mat_p = ent->get_property("material");
      if (mat_p && !mat_p->empty()) {
        BspOverlay ov{};
        ov.Id = static_cast<int32_t>(overlays.size());
        BrushSide tmp_s{};
        tmp_s.material = *mat_p;
        ov.TexInfo = get_or_add_texinfo(tmp_s);
        auto parse3 = [&](const char *k, float dst[3], const Vec3 &def) {
          dst[0] = static_cast<float>(def.x);
          dst[1] = static_cast<float>(def.y);
          dst[2] = static_cast<float>(def.z);
          if (auto vp = ent->get_property(k)) {
            std::istringstream vs(*vp);
            vs >> dst[0] >> dst[1] >> dst[2];
          }
        };
        parse3("BasisOrigin", ov.Origin, ent_orig);
        parse3("BasisNormal", ov.BasisNormal, {0, 0, 1});
        parse3("uv0", ov.UVPoints[0], {-32, -32, 0});
        parse3("uv1", ov.UVPoints[1], {-32, 32, 0});
        parse3("uv2", ov.UVPoints[2], {32, 32, 0});
        parse3("uv3", ov.UVPoints[3], {32, -32, 0});
        if (auto p = ent->get_property("StartU")) ov.U[0] = std::strtof(p->c_str(), nullptr);
        if (auto p = ent->get_property("EndU")) ov.U[1] = std::strtof(p->c_str(), nullptr);
        if (auto p = ent->get_property("StartV")) ov.V[0] = std::strtof(p->c_str(), nullptr);
        if (auto p = ent->get_property("EndV")) ov.V[1] = std::strtof(p->c_str(), nullptr);
        int render_order = 0;
        if (auto p = ent->get_property("RenderOrder")) render_order = std::clamp(std::atoi(p->c_str()), 0, 3);

        // Attach to nearest matching world face(s)
        uint16_t fcnt = 0;
        for (size_t fi = 0; fi < world_face_count && fcnt < 8; ++fi) {
          const BBox &fb = face_boxes[fi];
          if (ov.Origin[0] >= fb.mins.x - 48 && ov.Origin[0] <= fb.maxs.x + 48 &&
              ov.Origin[1] >= fb.mins.y - 48 && ov.Origin[1] <= fb.maxs.y + 48 &&
              ov.Origin[2] >= fb.mins.z - 48 && ov.Origin[2] <= fb.maxs.z + 48) {
            const auto &pl = planes[faces[fi].planenum];
            float dot = pl.normal[0] * ov.BasisNormal[0] + pl.normal[1] * ov.BasisNormal[1] +
                        pl.normal[2] * ov.BasisNormal[2];
            if (dot > 0.7f) {
              ov.Ofaces[fcnt++] = static_cast<int32_t>(fi);
            }
          }
        }
        if (fcnt > 0) {
          ov.FaceCountAndRenderOrder = static_cast<uint16_t>((fcnt & 0x3FFF) | ((render_order & 0x3) << 14));
          overlays.push_back(ov);
        }
      }
      continue;
    }

    // Dynamic Brush Entity -> dedicated BspModel (*1, *2, ...) with local pivot & collision leaf!
    auto ent_solids = ent->find_children("solid");
    if (!ent_solids.empty()) {
      bool ent_renders = (ecls.rfind("trigger_", 0) != 0 &&
                          ecls.find("clip") == std::string::npos);
      PendingSubmodel sub{};
      sub.model_idx = static_cast<int32_t>(submodels.size() + 1);
      sub.firstface = static_cast<int32_t>(faces.size());
      for (const auto *sblk : ent_solids) {
        BrushSolid solid;
        if (BrushSolid::from_vmf(*sblk, solid)) {
          // Valve VBSP: submodel geometry is stored relative to entity origin (pivot for rotating doors!)
          if (has_orig) {
            for (auto &sd : solid.sides) {
              sd.plane.dist -= sd.plane.normal.dot(ent_orig);
              for (auto &pt : sd.winding.pts) {
                pt = pt - ent_orig;
              }
            }
          }
          BBox sb = solid.bounds();
          if (sb.valid()) {
            sub.bounds.expand(sb.mins);
            sub.bounds.expand(sb.maxs);
          }
          add_brush(solid, ent_renders, nullptr, &sub);
        }
      }
      sub.numfaces = static_cast<int32_t>(faces.size()) - sub.firstface;
      if (!sub.brush_indices.empty()) {
        std::string mref = "*" + std::to_string(sub.model_idx);
        submodels.push_back(std::move(sub));
        emit_entity_kv(*ent, "", mref);
      }
      continue;
    }

    // Valve VBSP standard: compile prop_static into LUMP_GAME_LUMP ('sprp' v10), never into LUMP_ENTITIES!
    if (ecls == "prop_static") {
      if (auto mp = ent->get_property("model"); mp && !mp->empty()) {
        RawStaticProp sp{};
        sp.model = *mp;
        sp.origin[0] = static_cast<float>(ent_orig.x);
        sp.origin[1] = static_cast<float>(ent_orig.y);
        sp.origin[2] = static_cast<float>(ent_orig.z);
        if (auto ap = ent->get_property("angles")) {
          std::istringstream as(*ap);
          as >> sp.angles[0] >> sp.angles[1] >> sp.angles[2];
        }
        if (auto solp = ent->get_property("solid")) sp.solid = static_cast<uint8_t>(std::atoi(solp->c_str()));
        if (auto skp = ent->get_property("skin")) sp.skin = std::atoi(skp->c_str());
        if (auto fmn = ent->get_property("fademindist")) sp.fade_min = std::strtof(fmn->c_str(), nullptr);
        if (auto fmx = ent->get_property("fademaxdist")) sp.fade_max = std::strtof(fmx->c_str(), nullptr);
        static_props.push_back(std::move(sp));
      }
      continue;
    }
    emit_entity_kv(*ent);
  }

  std::filesystem::path in_p(vmf_path);
  std::filesystem::path bsp_p = in_p;
  bsp_p.replace_extension(".bsp");
  std::filesystem::path prt_p = in_p;
  prt_p.replace_extension(".prt");
  std::filesystem::path lin_p = in_p;
  lin_p.replace_extension(".lin");

  bool leaked = detect_leak_and_write_pointfile(world_brushes, entity_origins, world_bounds,
                                                lin_p.string());
  if (leaked) {
    std::cout << "**** leaked ****\n";
    std::cout << "Wrote pointfile: " << lin_p.string() << "\n";
  } else {
    if (std::filesystem::exists(lin_p)) {
      std::filesystem::remove(lin_p);
    }
  }

  // Build structural BSP tree (partitioning along structural walls + explicit TOOLS/TOOLSHINT planes)
  std::vector<BspNode> nodes;
  std::vector<BspLeaf> leafs;
  std::vector<std::string> portal_lines;
  int num_clusters = 1;

  struct SplitCand {
    int axis = 0;
    double coord = 0.0;
    double weight = 0.0;
  };
  std::vector<SplitCand> split_planes;
  std::vector<BBox> struct_boxes;
  if (world_bounds.valid()) {
    std::unordered_map<int64_t, double> hist[3];
    auto snap32 = [](double v) { return std::round(v / 32.0) * 32.0; };
    for (const auto &b : world_brushes) {
      BBox bb = b.bounds();
      if (!bb.valid()) continue;
      bool is_sky = false;
      for (const auto &s : b.sides) {
        std::string ml = s.material;
        std::transform(ml.begin(), ml.end(), ml.begin(), ::tolower);
        if (ml.find("toolsskybox") != std::string::npos) is_sky = true;
        if (ml.find("toolshint") != std::string::npos) {
          double ax = std::abs(s.plane.normal.x), ay = std::abs(s.plane.normal.y), az = std::abs(s.plane.normal.z);
          int axis = (az >= ax && az >= ay) ? 2 : ((ax >= ay) ? 0 : 1);
          double sgn = (axis == 0 ? s.plane.normal.x : (axis == 1 ? s.plane.normal.y : s.plane.normal.z)) >= 0 ? 1.0 : -1.0;
          split_planes.push_back({axis, snap32(s.plane.dist * sgn), 1e12});
        }
      }
      if (is_sky) continue;
      struct_boxes.push_back(bb);
      Vec3 sz = bb.size();
      if (sz.z >= 128.0) {
        if (sz.y >= 192.0) {
          hist[0][static_cast<int64_t>(snap32(bb.mins.x))] += sz.y * sz.z;
          hist[0][static_cast<int64_t>(snap32(bb.maxs.x))] += sz.y * sz.z;
        }
        if (sz.x >= 192.0) {
          hist[1][static_cast<int64_t>(snap32(bb.mins.y))] += sz.x * sz.z;
          hist[1][static_cast<int64_t>(snap32(bb.maxs.y))] += sz.x * sz.z;
        }
        if (bb.maxs.z < world_bounds.maxs.z - 128.0 && bb.maxs.z > world_bounds.mins.z + 128.0) {
          hist[2][static_cast<int64_t>(snap32(bb.maxs.z))] += sz.x * sz.y * 0.5;
        }
      }
    }
    for (int ax = 0; ax < 3; ++ax) {
      double lo = (ax == 0 ? world_bounds.mins.x : (ax == 1 ? world_bounds.mins.y : world_bounds.mins.z)) + 192.0;
      double hi = (ax == 0 ? world_bounds.maxs.x : (ax == 1 ? world_bounds.maxs.y : world_bounds.maxs.z)) - 192.0;
      for (const auto &[c, w] : hist[ax]) {
        if (static_cast<double>(c) > lo && static_cast<double>(c) < hi) {
          split_planes.push_back({ax, static_cast<double>(c), w});
        }
      }
    }
    std::sort(split_planes.begin(), split_planes.end(),
              [](const SplitCand &a, const SplitCand &b) {
                if (a.weight != b.weight) return a.weight > b.weight;
                if (a.axis != b.axis) return a.axis < b.axis;
                return a.coord < b.coord;
              });
    std::vector<SplitCand> filtered;
    for (const auto &c : split_planes) {
      if (filtered.size() >= 32) break;
      bool close = false;
      for (const auto &ex : filtered) {
        if (ex.axis == c.axis && std::abs(ex.coord - c.coord) < 256.0) {
          close = true;
          break;
        }
      }
      if (!close) filtered.push_back(c);
    }
    split_planes = std::move(filtered);
  }

  struct LeafCell {
    BBox box;
    int cluster_id;
    int leaf_index;
  };
  std::vector<LeafCell> cells;

  if (split_planes.empty() || !world_bounds.valid()) {
    nodes.resize(1);
    nodes[0].planenum = 0;
    nodes[0].children[0] = -2;
    nodes[0].children[1] = -1;
    if (world_bounds.valid()) {
      nodes[0].mins[0] = static_cast<int16_t>(std::clamp(world_bounds.mins.x, -32767.0, 32767.0));
      nodes[0].mins[1] = static_cast<int16_t>(std::clamp(world_bounds.mins.y, -32767.0, 32767.0));
      nodes[0].mins[2] = static_cast<int16_t>(std::clamp(world_bounds.mins.z, -32767.0, 32767.0));
      nodes[0].maxs[0] = static_cast<int16_t>(std::clamp(world_bounds.maxs.x, -32767.0, 32767.0));
      nodes[0].maxs[1] = static_cast<int16_t>(std::clamp(world_bounds.maxs.y, -32767.0, 32767.0));
      nodes[0].maxs[2] = static_cast<int16_t>(std::clamp(world_bounds.maxs.z, -32767.0, 32767.0));
    }
    nodes[0].area = 1;
    leafs.resize(2);
    leafs[0].contents = 1;
    leafs[0].cluster = -1;
    leafs[1].contents = 0;
    leafs[1].cluster = 0;
    leafs[1].area_flags = static_cast<int16_t>(1 | (1 << 9));
    for (int k = 0; k < 3; ++k) {
      leafs[1].mins[k] = nodes[0].mins[k];
      leafs[1].maxs[k] = nodes[0].maxs[k];
    }
    leafs[1].firstleafface = 0;
    leafs[1].numleaffaces = static_cast<uint16_t>(leaffaces.size());
    leafs[1].firstleafbrush = 0;
    leafs[1].numleafbrushes = static_cast<uint16_t>(leafbrushes.size());
    cells.push_back({world_bounds, 0, 1});
  } else {
    BspLeaf solid_leaf{};
    solid_leaf.contents = 1;
    solid_leaf.cluster = -1;
    leafs.push_back(solid_leaf);

    leaffaces.clear();
    leafbrushes.clear();
    auto boxes_overlap = [](const BBox &a, const BBox &b) -> bool {
      constexpr double pad = 1.0;
      return a.mins.x <= b.maxs.x + pad && a.maxs.x >= b.mins.x - pad &&
             a.mins.y <= b.maxs.y + pad && a.maxs.y >= b.mins.y - pad &&
             a.mins.z <= b.maxs.z + pad && a.maxs.z >= b.mins.z - pad;
    };

    std::function<int32_t(const BBox &, size_t)> build_node = [&](const BBox &box, size_t p_idx) -> int32_t {
      while (p_idx < split_planes.size()) {
        const auto &sp = split_planes[p_idx];
        double bmin = (sp.axis == 0) ? box.mins.x : ((sp.axis == 1) ? box.mins.y : box.mins.z);
        double bmax = (sp.axis == 0) ? box.maxs.x : ((sp.axis == 1) ? box.maxs.y : box.maxs.z);
        if (sp.coord > bmin + 128.0 && sp.coord < bmax - 128.0) break;
        ++p_idx;
      }
      if (p_idx >= split_planes.size() || cells.size() >= 256) {
        int cid = static_cast<int>(cells.size());
        int leaf_idx = static_cast<int>(leafs.size());
        cells.push_back({box, cid, leaf_idx});
        BspLeaf lf{};
        lf.contents = 0;
        lf.cluster = static_cast<int16_t>(cid);
        lf.area_flags = static_cast<int16_t>(1 | (1 << 9));
        lf.mins[0] = static_cast<int16_t>(std::clamp(box.mins.x, -32767.0, 32767.0));
        lf.mins[1] = static_cast<int16_t>(std::clamp(box.mins.y, -32767.0, 32767.0));
        lf.mins[2] = static_cast<int16_t>(std::clamp(box.mins.z, -32767.0, 32767.0));
        lf.maxs[0] = static_cast<int16_t>(std::clamp(box.maxs.x, -32767.0, 32767.0));
        lf.maxs[1] = static_cast<int16_t>(std::clamp(box.maxs.y, -32767.0, 32767.0));
        lf.maxs[2] = static_cast<int16_t>(std::clamp(box.maxs.z, -32767.0, 32767.0));
        size_t flf = leaffaces.size();
        for (size_t fi = 0; fi < world_face_count && leaffaces.size() < 65530; ++fi) {
          if (face_boxes[fi].valid() && boxes_overlap(face_boxes[fi], box)) {
            leaffaces.push_back(static_cast<uint16_t>(fi));
          }
        }
        lf.firstleafface = static_cast<uint16_t>(flf);
        lf.numleaffaces = static_cast<uint16_t>(leaffaces.size() - flf);
        size_t flb = leafbrushes.size();
        for (size_t bi = 0; bi < world_brush_count && leafbrushes.size() < 65530; ++bi) {
          if (bsp_brush_boxes[bi].valid() && boxes_overlap(bsp_brush_boxes[bi], box)) {
            leafbrushes.push_back(static_cast<uint16_t>(bi));
          }
        }
        lf.firstleafbrush = static_cast<uint16_t>(flb);
        lf.numleafbrushes = static_cast<uint16_t>(leafbrushes.size() - flb);
        leafs.push_back(lf);
        return -(leaf_idx + 1);
      }

      const auto &sp = split_planes[p_idx];
      BspPlane bp{};
      bp.normal[0] = (sp.axis == 0) ? 1.0f : 0.0f;
      bp.normal[1] = (sp.axis == 1) ? 1.0f : 0.0f;
      bp.normal[2] = (sp.axis == 2) ? 1.0f : 0.0f;
      bp.dist = static_cast<float>(sp.coord);
      bp.type = sp.axis;
      int32_t pnum = static_cast<int32_t>(planes.size());
      planes.push_back(bp);

      BBox front = box, back = box;
      if (sp.axis == 0) {
        front.mins.x = sp.coord;
        back.maxs.x = sp.coord;
      } else if (sp.axis == 1) {
        front.mins.y = sp.coord;
        back.maxs.y = sp.coord;
      } else {
        front.mins.z = sp.coord;
        back.maxs.z = sp.coord;
      }
      int32_t node_idx = static_cast<int32_t>(nodes.size());
      nodes.push_back(BspNode{});
      nodes[node_idx].planenum = pnum;
      nodes[node_idx].mins[0] = static_cast<int16_t>(std::clamp(box.mins.x, -32767.0, 32767.0));
      nodes[node_idx].mins[1] = static_cast<int16_t>(std::clamp(box.mins.y, -32767.0, 32767.0));
      nodes[node_idx].mins[2] = static_cast<int16_t>(std::clamp(box.mins.z, -32767.0, 32767.0));
      nodes[node_idx].maxs[0] = static_cast<int16_t>(std::clamp(box.maxs.x, -32767.0, 32767.0));
      nodes[node_idx].maxs[1] = static_cast<int16_t>(std::clamp(box.maxs.y, -32767.0, 32767.0));
      nodes[node_idx].maxs[2] = static_cast<int16_t>(std::clamp(box.maxs.z, -32767.0, 32767.0));
      nodes[node_idx].area = 1;
      int32_t c0 = build_node(front, p_idx + 1);
      int32_t c1 = build_node(back, p_idx + 1);
      nodes[node_idx].children[0] = c0;
      nodes[node_idx].children[1] = c1;
      return node_idx;
    };

    build_node(world_bounds, 0);

    // Merge visleaf clusters inside any func_viscluster volumes (standard Source optimization)
    if (!viscluster_boxes.empty() && cells.size() > 1) {
      std::vector<int> parent_c(cells.size());
      for (size_t i = 0; i < cells.size(); ++i) parent_c[i] = static_cast<int>(i);
      std::function<int(int)> find_c = [&](int x) -> int {
        return (parent_c[x] == x) ? x : (parent_c[x] = find_c(parent_c[x]));
      };
      for (const auto &vcb : viscluster_boxes) {
        int first_in = -1;
        for (size_t i = 0; i < cells.size(); ++i) {
          Vec3 cen = (cells[i].box.mins + cells[i].box.maxs) * 0.5;
          if (cen.x >= vcb.mins.x && cen.x <= vcb.maxs.x &&
              cen.y >= vcb.mins.y && cen.y <= vcb.maxs.y &&
              cen.z >= vcb.mins.z && cen.z <= vcb.maxs.z) {
            if (first_in < 0) first_in = static_cast<int>(i);
            else parent_c[find_c(static_cast<int>(i))] = find_c(first_in);
          }
        }
      }
      std::unordered_map<int, int> remap;
      int next_cid = 0;
      for (size_t i = 0; i < cells.size(); ++i) {
        int r = find_c(static_cast<int>(i));
        auto it = remap.find(r);
        if (it == remap.end()) {
          remap[r] = next_cid++;
        }
        cells[i].cluster_id = remap[r];
        leafs[static_cast<size_t>(cells[i].leaf_index)].cluster = static_cast<int16_t>(cells[i].cluster_id);
      }
      num_clusters = next_cid;
      if (verbose) {
        std::cout << "func_viscluster merged " << cells.size() << " cells -> " << num_clusters << " clusters\n";
      }
    } else {
      num_clusters = static_cast<int>(cells.size());
    }

    // Emit wall-occluded PRT1 portals between adjacent visleaf clusters!
    auto point_blocked = [&](const Vec3 &pt) -> bool {
      for (const auto &sb : struct_boxes) {
        if (pt.x >= sb.mins.x + 1.0 && pt.x <= sb.maxs.x - 1.0 &&
            pt.y >= sb.mins.y + 1.0 && pt.y <= sb.maxs.y - 1.0 &&
            pt.z >= sb.mins.z + 1.0 && pt.z <= sb.maxs.z - 1.0) {
          return true;
        }
      }
      return false;
    };

    for (size_t i = 0; i < cells.size(); ++i) {
      for (size_t j = i + 1; j < cells.size(); ++j) {
        if (cells[i].cluster_id == cells[j].cluster_id) continue;
        const BBox &a = cells[i].box;
        const BBox &b = cells[j].box;
        for (int ax = 0; ax < 3; ++ax) {
          double a0 = (ax == 0) ? a.mins.x : ((ax == 1) ? a.mins.y : a.mins.z);
          double a1 = (ax == 0) ? a.maxs.x : ((ax == 1) ? a.maxs.y : a.maxs.z);
          double b0 = (ax == 0) ? b.mins.x : ((ax == 1) ? b.mins.y : b.mins.z);
          double b1 = (ax == 0) ? b.maxs.x : ((ax == 1) ? b.maxs.y : b.maxs.z);
          double plane_c = 0.0;
          if (std::abs(a1 - b0) < 1.0) plane_c = a1;
          else if (std::abs(b1 - a0) < 1.0) plane_c = b1;
          else continue;
          int u = (ax + 1) % 3, v = (ax + 2) % 3;
          double u0 = std::max(u == 0 ? a.mins.x : (u == 1 ? a.mins.y : a.mins.z),
                               u == 0 ? b.mins.x : (u == 1 ? b.mins.y : b.mins.z));
          double u1 = std::min(u == 0 ? a.maxs.x : (u == 1 ? a.maxs.y : a.maxs.z),
                               u == 0 ? b.maxs.x : (u == 1 ? b.maxs.y : b.maxs.z));
          double v0 = std::max(v == 0 ? a.mins.x : (v == 1 ? a.mins.y : a.mins.z),
                               v == 0 ? b.mins.x : (v == 1 ? b.mins.y : b.mins.z));
          double v1 = std::min(v == 0 ? a.maxs.x : (v == 1 ? a.maxs.y : a.maxs.z),
                               v == 0 ? b.maxs.x : (v == 1 ? b.maxs.y : b.maxs.z));
          if (u1 - u0 < 16.0 || v1 - v0 < 16.0) continue;

          // Check 5 sample points across the portal; skip if completely sealed by solid structural wall
          bool any_open = false;
          const double fr[5][2] = {{0.5, 0.5}, {0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}, {0.75, 0.75}};
          for (int s = 0; s < 5; ++s) {
            double c[3];
            c[ax] = plane_c;
            c[u] = u0 + (u1 - u0) * fr[s][0];
            c[v] = v0 + (v1 - v0) * fr[s][1];
            if (!point_blocked({c[0], c[1], c[2]})) {
              any_open = true;
              break;
            }
          }
          if (!any_open) continue;

          auto mk = [&](double uc, double vc) {
            double c[3];
            c[ax] = plane_c;
            c[u] = uc;
            c[v] = vc;
            std::ostringstream os;
            os << "(" << c[0] << " " << c[1] << " " << c[2] << ")";
            return os.str();
          };
          std::ostringstream pl;
          pl << "4 " << cells[i].cluster_id << " " << cells[j].cluster_id << " "
             << mk(u0, v0) << " " << mk(u1, v0) << " " << mk(u1, v1) << " " << mk(u0, v1);
          portal_lines.push_back(pl.str());
        }
      }
    }
    std::cout << "Built structural BSP tree: " << nodes.size() << " nodes, "
              << num_clusters << " visleaf cluster(s), " << portal_lines.size() << " portal(s)\n";
  }

  // Compile prop_static into genuine Source LUMP_GAME_LUMP ('sprp' v10, 72-byte BspStaticPropV10)
  std::vector<uint8_t> game_lump_bytes;
  if (!static_props.empty()) {
    std::vector<std::string> dict;
    std::unordered_map<std::string, uint16_t> dict_map;
    std::vector<uint16_t> prop_leaves;
    std::vector<BspStaticPropV10> sp_lumps;
    sp_lumps.reserve(static_props.size());

    auto find_leaf_for_point = [&](float px, float py, float pz) -> uint16_t {
      int32_t cur = 0;
      while (cur >= 0 && static_cast<size_t>(cur) < nodes.size()) {
        const auto &nd = nodes[static_cast<size_t>(cur)];
        const auto &pl = planes[static_cast<size_t>(nd.planenum)];
        float d = px * pl.normal[0] + py * pl.normal[1] + pz * pl.normal[2] - pl.dist;
        cur = (d >= 0.0f) ? nd.children[0] : nd.children[1];
      }
      int32_t lf = -(cur + 1);
      if (lf <= 0 || static_cast<size_t>(lf) >= leafs.size()) lf = 1;
      return static_cast<uint16_t>(lf);
    };

    for (const auto &rp : static_props) {
      uint16_t midx = 0;
      auto it = dict_map.find(rp.model);
      if (it != dict_map.end()) {
        midx = it->second;
      } else {
        midx = static_cast<uint16_t>(dict.size());
        dict.push_back(rp.model);
        dict_map[rp.model] = midx;
      }
      BspStaticPropV10 sp{};
      sp.origin[0] = rp.origin[0];
      sp.origin[1] = rp.origin[1];
      sp.origin[2] = rp.origin[2];
      sp.angles[0] = rp.angles[0];
      sp.angles[1] = rp.angles[1];
      sp.angles[2] = rp.angles[2];
      sp.propType = midx;
      sp.firstLeaf = static_cast<uint16_t>(prop_leaves.size());
      sp.leafCount = 1;
      prop_leaves.push_back(find_leaf_for_point(rp.origin[0], rp.origin[1], rp.origin[2] + 16.0f));
      sp.solid = rp.solid;
      sp.flags = 0;
      sp.skin = rp.skin;
      sp.fadeMinDist = rp.fade_min;
      sp.fadeMaxDist = rp.fade_max;
      sp.lightingOrigin[0] = rp.origin[0];
      sp.lightingOrigin[1] = rp.origin[1];
      sp.lightingOrigin[2] = rp.origin[2] + 16.0f;
      sp.forcedFadeScale = 1.0f;
      sp.diffuseModulation = 0xFFFFFFFFu;
      sp_lumps.push_back(sp);
    }

    // Serialize sprp payload
    std::vector<uint8_t> sprp;
    auto push_raw = [&](const void *ptr, size_t sz) {
      const auto *p = reinterpret_cast<const uint8_t *>(ptr);
      sprp.insert(sprp.end(), p, p + sz);
    };
    int32_t ndict = static_cast<int32_t>(dict.size());
    push_raw(&ndict, sizeof(int32_t));
    for (const auto &m : dict) {
      char buf[128] = {};
      std::strncpy(buf, m.c_str(), 127);
      push_raw(buf, 128);
    }
    int32_t nleaves = static_cast<int32_t>(prop_leaves.size());
    push_raw(&nleaves, sizeof(int32_t));
    if (!prop_leaves.empty()) push_raw(prop_leaves.data(), prop_leaves.size() * sizeof(uint16_t));
    int32_t nprops = static_cast<int32_t>(sp_lumps.size());
    push_raw(&nprops, sizeof(int32_t));
    if (!sp_lumps.empty()) push_raw(sp_lumps.data(), sp_lumps.size() * sizeof(BspStaticPropV10));

    // Wrap in LUMP_GAME_LUMP header (relative fileofs — BspFile::save relocates to absolute!)
    int32_t gl_count = 1;
    BspGameLumpEntry entry{};
    entry.id = 0x73707270;  // 'sprp' (little-endian "prps")
    entry.flags = 0;
    entry.version = 10;
    entry.fileofs = static_cast<int32_t>(sizeof(int32_t) + sizeof(BspGameLumpEntry));
    entry.filelen = static_cast<int32_t>(sprp.size());

    auto push_gl = [&](const void *ptr, size_t sz) {
      const auto *p = reinterpret_cast<const uint8_t *>(ptr);
      game_lump_bytes.insert(game_lump_bytes.end(), p, p + sz);
    };
    push_gl(&gl_count, sizeof(int32_t));
    push_gl(&entry, sizeof(BspGameLumpEntry));
    push_gl(sprp.data(), sprp.size());
    std::cout << "Compiled " << sp_lumps.size() << " static prop(s) (" << dict.size()
              << " unique models) into LUMP_GAME_LUMP ('sprp' v10)\n";
  }

  std::vector<BspModel> models(1);
  if (world_bounds.valid()) {
    models[0].mins[0] = static_cast<float>(world_bounds.mins.x);
    models[0].mins[1] = static_cast<float>(world_bounds.mins.y);
    models[0].mins[2] = static_cast<float>(world_bounds.mins.z);
    models[0].maxs[0] = static_cast<float>(world_bounds.maxs.x);
    models[0].maxs[1] = static_cast<float>(world_bounds.maxs.y);
    models[0].maxs[2] = static_cast<float>(world_bounds.maxs.z);
  }
  models[0].headnode = 0;
  models[0].firstface = 0;
  models[0].numfaces = static_cast<int32_t>(world_face_count);

  // Append brush-entity submodels (*1, *2, ...) with dedicated collision leaves & BSP headnodes!
  for (const auto &sub : submodels) {
    int32_t sub_leaf_idx = static_cast<int32_t>(leafs.size());
    BspLeaf slf{};
    slf.contents = 1;
    slf.cluster = -1;
    slf.area_flags = 0;
    if (sub.bounds.valid()) {
      slf.mins[0] = static_cast<int16_t>(std::clamp(sub.bounds.mins.x, -32767.0, 32767.0));
      slf.mins[1] = static_cast<int16_t>(std::clamp(sub.bounds.mins.y, -32767.0, 32767.0));
      slf.mins[2] = static_cast<int16_t>(std::clamp(sub.bounds.mins.z, -32767.0, 32767.0));
      slf.maxs[0] = static_cast<int16_t>(std::clamp(sub.bounds.maxs.x, -32767.0, 32767.0));
      slf.maxs[1] = static_cast<int16_t>(std::clamp(sub.bounds.maxs.y, -32767.0, 32767.0));
      slf.maxs[2] = static_cast<int16_t>(std::clamp(sub.bounds.maxs.z, -32767.0, 32767.0));
    }
    size_t flf = leaffaces.size();
    for (uint16_t fi : sub.face_indices) {
      if (leaffaces.size() < 65534) leaffaces.push_back(fi);
    }
    slf.firstleafface = static_cast<uint16_t>(flf);
    slf.numleaffaces = static_cast<uint16_t>(leaffaces.size() - flf);
    size_t flb = leafbrushes.size();
    for (uint16_t bi : sub.brush_indices) {
      if (leafbrushes.size() < 65534) leafbrushes.push_back(bi);
    }
    slf.firstleafbrush = static_cast<uint16_t>(flb);
    slf.numleafbrushes = static_cast<uint16_t>(leafbrushes.size() - flb);
    leafs.push_back(slf);

    int32_t sub_node_idx = static_cast<int32_t>(nodes.size());
    BspNode snd{};
    snd.planenum = 0;
    snd.children[0] = -(sub_leaf_idx + 1);
    snd.children[1] = -(sub_leaf_idx + 1);
    for (int k = 0; k < 3; ++k) {
      snd.mins[k] = slf.mins[k];
      snd.maxs[k] = slf.maxs[k];
    }
    snd.area = 0;
    nodes.push_back(snd);

    BspModel sm{};
    if (sub.bounds.valid()) {
      sm.mins[0] = static_cast<float>(sub.bounds.mins.x);
      sm.mins[1] = static_cast<float>(sub.bounds.mins.y);
      sm.mins[2] = static_cast<float>(sub.bounds.mins.z);
      sm.maxs[0] = static_cast<float>(sub.bounds.maxs.x);
      sm.maxs[1] = static_cast<float>(sub.bounds.maxs.y);
      sm.maxs[2] = static_cast<float>(sub.bounds.maxs.z);
    }
    sm.headnode = sub_node_idx;
    sm.firstface = sub.firstface;
    sm.numfaces = sub.numfaces;
    models.push_back(sm);
  }
  if (!submodels.empty() || !disp_infos.empty() || !cubemaps.empty() || !overlays.empty()) {
    std::cout << "Compiled " << submodels.size() << " brush submodel(s), "
              << disp_infos.size() << " displacement(s), "
              << cubemaps.size() << " cubemap(s), "
              << overlays.size() << " overlay(s)\n";
  }

  // Build real LUMP_LEAFWATERDATA (36) & exact Euclidean LUMP_LEAFMINDISTTOWATER (47)
  std::vector<BspLeafWaterData> leaf_water_data;
  for (auto &wv : water_volumes) {
    int16_t found_id = -1;
    for (size_t wi = 0; wi < leaf_water_data.size(); ++wi) {
      if (std::abs(leaf_water_data[wi].surfaceZ - wv.surfaceZ) < 2.0f &&
          leaf_water_data[wi].surfaceTexInfoID == wv.surfaceTexInfoID) {
        leaf_water_data[wi].minZ = std::min(leaf_water_data[wi].minZ, wv.minZ);
        found_id = static_cast<int16_t>(wi);
        break;
      }
    }
    if (found_id < 0) {
      found_id = static_cast<int16_t>(leaf_water_data.size());
      leaf_water_data.push_back({wv.surfaceZ, wv.minZ, wv.surfaceTexInfoID, 0});
    }
    wv.waterDataID = found_id;
  }

  std::vector<uint16_t> leaf_water_dist(leafs.size(), 65535);
  if (!water_volumes.empty()) {
    for (size_t li = 1; li < leafs.size(); ++li) {
      auto &lf = leafs[li];
      if (lf.cluster < 0) continue;
      double best_d = 65535.0;
      for (const auto &wv : water_volumes) {
        // Compute shortest distance between leaf AABB and water volume AABB
        double dx = std::max({0.0, wv.box.mins.x - lf.maxs[0], lf.mins[0] - wv.box.maxs.x});
        double dy = std::max({0.0, wv.box.mins.y - lf.maxs[1], lf.mins[1] - wv.box.maxs.y});
        double dz = std::max({0.0, wv.box.mins.z - lf.maxs[2], lf.mins[2] - wv.box.maxs.z});
        double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < best_d) best_d = dist;
        Vec3 lcen{0.5 * (lf.mins[0] + lf.maxs[0]), 0.5 * (lf.mins[1] + lf.maxs[1]),
                  0.5 * (lf.mins[2] + lf.maxs[2])};
        if (lcen.x >= wv.box.mins.x && lcen.x <= wv.box.maxs.x &&
            lcen.y >= wv.box.mins.y && lcen.y <= wv.box.maxs.y &&
            lcen.z >= wv.box.mins.z && lcen.z <= wv.box.maxs.z) {
          lf.leafWaterDataID = wv.waterDataID;
          lf.contents |= 0x20;  // CONTENTS_WATER
          best_d = 0.0;
        }
      }
      leaf_water_dist[li] = static_cast<uint16_t>(std::clamp(std::llround(best_d), 0LL, 65535LL));
    }
    std::cout << "Compiled " << leaf_water_data.size() << " water volume(s) into LUMP_LEAFWATERDATA\n";
  }

  // Build LUMP_AREAS (20), LUMP_AREAPORTALS (21), LUMP_CLIPPORTALVERTS (41)
  std::vector<BspArea> areas(2);  // Area 0 sentinel + Area 1 world
  std::vector<BspAreaPortal> areaportals(1);  // Portal 0 sentinel
  if (!pending_areaportals.empty()) {
    // Emit portal entries attached to Area 1 (safe across open or sealed portals; valid for CM_LoadAreas)
    areas[1].firstareaportal = 1;
    for (const auto &pap : pending_areaportals) {
      BspAreaPortal ap{};
      ap.m_PortalKey = static_cast<uint16_t>(pap.portal_key);
      ap.otherarea = 1;
      ap.m_FirstClipPortalVert = pap.first_vert;
      ap.m_nClipPortalVerts = pap.num_verts;
      ap.planenum = pap.planenum;
      areaportals.push_back(ap);
    }
    areas[1].numareaportals = static_cast<int32_t>(areaportals.size() - 1);
    std::cout << "Compiled " << pending_areaportals.size() << " func_areaportal(s) ("
              << clip_portal_verts.size() << " clip portal verts)\n";
  }

  // Serialize LUMP_OCCLUSION (version 2: count + occluder_datas + poly_count + occluder_polys + vidx_count + vidx)
  std::vector<uint8_t> occlusion_lump;
  {
    auto push_occ = [&](const void *ptr, size_t sz) {
      const auto *p = reinterpret_cast<const uint8_t *>(ptr);
      occlusion_lump.insert(occlusion_lump.end(), p, p + sz);
    };
    int32_t n_occ = static_cast<int32_t>(occluder_datas.size());
    push_occ(&n_occ, sizeof(int32_t));
    if (!occluder_datas.empty()) {
      push_occ(occluder_datas.data(), occluder_datas.size() * sizeof(BspOccluderData));
    }
    int32_t n_poly = static_cast<int32_t>(occluder_polys.size());
    push_occ(&n_poly, sizeof(int32_t));
    if (!occluder_polys.empty()) {
      push_occ(occluder_polys.data(), occluder_polys.size() * sizeof(BspOccluderPolyData));
    }
    int32_t n_vidx = static_cast<int32_t>(occluder_vert_indices.size());
    push_occ(&n_vidx, sizeof(int32_t));
    if (!occluder_vert_indices.empty()) {
      push_occ(occluder_vert_indices.data(), occluder_vert_indices.size() * sizeof(int32_t));
    }
    if (n_occ > 0) {
      std::cout << "Compiled " << n_occ << " func_occluder(s) (" << n_poly << " polys) into LUMP_OCCLUSION v2\n";
    }
  }

  BspFile bsp;
  std::string ent_str = ent_lump.str();
  ent_str.push_back('\0');
  bsp.lumps[LUMP_ENTITIES].assign(ent_str.begin(), ent_str.end());
  bsp.set_lump_vec(LUMP_PLANES, planes);
  bsp.set_lump_vec(LUMP_TEXDATA, texdatas);
  bsp.set_lump_vec(LUMP_VERTEXES, verts);
  bsp.set_lump_vec(LUMP_NODES, nodes);
  bsp.set_lump_vec(LUMP_TEXINFO, texinfos);
  bsp.set_lump_vec(LUMP_FACES, faces);
  bsp.set_lump_vec(LUMP_LEAFS, leafs);
  bsp.set_lump_vec(LUMP_EDGES, edges);
  bsp.set_lump_vec(LUMP_SURFEDGES, surfedges);
  bsp.set_lump_vec(LUMP_MODELS, models);
  bsp.set_lump_vec(LUMP_LEAFFACES, leaffaces);
  bsp.set_lump_vec(LUMP_LEAFBRUSHES, leafbrushes);
  std::vector<uint16_t> faceids(faces.size(), 0);
  std::vector<BspLeafAmbientIndex> leaf_amb_idx(leafs.size());
  std::vector<BspLeafAmbientLighting> leaf_amb_lit;
  leaf_amb_lit.reserve(leafs.size());
  for (size_t i = 0; i < leafs.size(); ++i) {
    if (i == 0) {
      leaf_amb_idx[i].ambientSampleCount = 0;
      leaf_amb_idx[i].firstAmbientSample = 0;
    } else {
      leaf_amb_idx[i].ambientSampleCount = 1;
      leaf_amb_idx[i].firstAmbientSample = static_cast<uint16_t>(leaf_amb_lit.size());
      BspLeafAmbientLighting amb{};
      for (int s = 0; s < 6; ++s) {
        amb.cube[s] = {160, 160, 165, 0};
      }
      leaf_amb_lit.push_back(amb);
    }
  }
  uint32_t map_flags = 0;

  bsp.lumps[LUMP_OCCLUSION] = std::move(occlusion_lump);
  bsp.set_lump_vec(LUMP_FACEIDS, faceids);
  bsp.set_lump_vec(LUMP_BRUSHES, bsp_brushes);
  bsp.set_lump_vec(LUMP_BRUSHSIDES, bsp_brushsides);
  bsp.set_lump_vec(LUMP_AREAS, areas);
  bsp.set_lump_vec(LUMP_AREAPORTALS, areaportals);
  if (!leaf_water_data.empty()) {
    bsp.set_lump_vec(LUMP_LEAFWATERDATA, leaf_water_data);
  }
  if (!clip_portal_verts.empty()) {
    bsp.set_lump_vec(LUMP_CLIPPORTALVERTS, clip_portal_verts);
  }
  // Build Valve VPhysics LUMP_PHYSCOLLIDE (lump 29) for world + dynamic brush submodels (*1..*N)
  std::vector<uint8_t> phys_lump;
  if (!world_phys_brushes.empty()) {
    vphysics::append_phys_model(phys_lump, 0, world_phys_brushes, true);
  }
  for (const auto &sub : submodels) {
    if (!sub.phys_brushes.empty()) {
      vphysics::append_phys_model(phys_lump, sub.model_idx, sub.phys_brushes, false);
    }
  }
  vphysics::finalize_phys_lump(phys_lump);
  if (!phys_lump.empty()) {
    bsp.lumps[LUMP_PHYSCOLLIDE] = std::move(phys_lump);
    std::cout << "Built VPhysics LUMP_PHYSCOLLIDE (" << (bsp.lumps[LUMP_PHYSCOLLIDE].size() / 1024.0)
              << " KB, world + " << submodels.size() << " submodels)\n";
  }

  if (!disp_infos.empty()) {
    bsp.set_lump_vec(LUMP_DISPINFO, disp_infos);
    bsp.set_lump_vec(LUMP_DISP_VERTS, disp_verts);
    bsp.set_lump_vec(LUMP_DISP_TRIS, disp_tris);
  }
  bsp.set_lump_vec(LUMP_ORIGINALFACES, faces);
  bsp.set_lump_vec(LUMP_VERTNORMALS, vertnormals);
  bsp.set_lump_vec(LUMP_VERTNORMALINDICES, vertnormalindices);
  if (!game_lump_bytes.empty()) {
    bsp.lumps[LUMP_GAME_LUMP] = std::move(game_lump_bytes);
  }
  if (!cubemaps.empty()) {
    bsp.set_lump_vec(LUMP_CUBEMAPS, cubemaps);
  }
  bsp.lumps[LUMP_TEXDATA_STRING_DATA].assign(texdata_string_data.begin(), texdata_string_data.end());
  bsp.set_lump_vec(LUMP_TEXDATA_STRING_TABLE, texdata_string_table);
  if (!overlays.empty()) {
    bsp.set_lump_vec(LUMP_OVERLAYS, overlays);
  }
  bsp.set_lump_vec(LUMP_LEAFMINDISTTOWATER, leaf_water_dist);
  bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX, leaf_amb_idx);
  bsp.set_lump_vec(LUMP_LEAF_AMBIENT_INDEX_HDR, leaf_amb_idx);
  bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING, leaf_amb_lit);
  bsp.set_lump_vec(LUMP_LEAF_AMBIENT_LIGHTING_HDR, leaf_amb_lit);
  bsp.lumps[LUMP_MAP_FLAGS].resize(sizeof(uint32_t));
  std::memcpy(bsp.lumps[LUMP_MAP_FLAGS].data(), &map_flags, sizeof(uint32_t));

  // Preserve embedded custom materials/skybox/models from a donor BSP's LUMP_PAKFILE (lump 40) if provided
  if (!donor_pak_bytes.empty()) {
    bsp.lumps[LUMP_PAKFILE] = std::move(donor_pak_bytes);
    std::cout << "Packed LUMP_PAKFILE (" << (bsp.lumps[LUMP_PAKFILE].size() / 1048576.0)
              << " MB) from " << pak_donor_bsp << "\n";
  }

  if (!bsp.save(bsp_p.string(), &err)) {
    std::cerr << "Error writing BSP: " << err << "\n";
    return 1;
  }

  // Write PRT1 portal file for vvis & 3D Load Portal File (.prt) inspection
  {
    std::ofstream pfs(prt_p, std::ios::trunc);
    pfs << "PRT1\n" << num_clusters << "\n" << portal_lines.size() << "\n";
    for (const auto &pl : portal_lines) {
      pfs << pl << "\n";
    }
  }

  std::cout << "Writing " << bsp_p.string() << " (" << world_brushes.size() << " world brushes, "
            << faces.size() << " faces, " << verts.size() << " verts)\n";
  return 0;
}
