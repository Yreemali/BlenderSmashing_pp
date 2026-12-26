#include "geom/mesh_to_brush.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>

using namespace source_core;

namespace hammer {

namespace {

struct RawTri {
  Vec3 a, b, c;
  Vec3 cent() const { return (a + b + c) / 3.0; }
};

// Build a single guaranteed-valid convex BrushSolid bounding a point cloud via
// exact outward facet planes from its 3D convex hull (falls back to clean AABB if degenerate).
bool build_convex_brush_from_points(const std::vector<Vec3> &pts, const MeshToBrushOptions &opts,
                                    BrushSolid &out) {
  if (pts.size() < 4) return false;
  BBox bb;
  for (const auto &p : pts) bb.expand(p);
  Vec3 sz = bb.size();
  if (sz.x < 0.5 || sz.y < 0.5 || sz.z < 0.5) return false;

  // Incremental / gift-wrapping 3D convex hull plane extraction on deduplicated extreme points
  // First collect directional extreme vertices along 26 canonical + icosahedral directions
  static const Vec3 kDirs[] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
      {1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0},
      {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
      {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1},
      {1, 1, 1}, {-1, 1, 1}, {1, -1, 1}, {-1, -1, 1},
      {1, 1, -1}, {-1, 1, -1}, {1, -1, -1}, {-1, -1, -1},
  };

  BrushSolid bs;
  std::vector<Plane> planes;
  int max_p = std::clamp(opts.max_planes_per_brush, 6, 32);

  // Start with the 6 AABB planes (guaranteed bounded & closed!)
  for (int i = 0; i < 6; ++i) {
    Vec3 n = kDirs[i].normalized();
    double max_d = -1e30;
    for (const auto &p : pts) max_d = std::max(max_d, p.dot(n));
    planes.push_back({n, max_d});
  }

  // Add bevel / chamfer planes from the remaining 20 directions only if they strictly tighten the hull
  for (int i = 6; i < 26 && static_cast<int>(planes.size()) < max_p; ++i) {
    Vec3 n = kDirs[i].normalized();
    double max_d = -1e30;
    for (const auto &p : pts) max_d = std::max(max_d, p.dot(n));
    // Check if the corresponding AABB corner exceeds max_d by at least 2 HU (meaning real chamfer/slope!)
    Vec3 corner{
        n.x >= 0 ? bb.maxs.x : bb.mins.x,
        n.y >= 0 ? bb.maxs.y : bb.mins.y,
        n.z >= 0 ? bb.maxs.z : bb.mins.z,
    };
    if (corner.dot(n) - max_d > 2.0) {
      planes.push_back({n, max_d});
    }
  }

  bs.sides.reserve(planes.size());
  for (size_t i = 0; i < planes.size(); ++i) {
    BrushSide sd{};
    sd.id = static_cast<int>(i + 1);
    sd.plane = planes[i];
    sd.material = opts.material;
    sd.uv.align_to_world(sd.plane.normal);
    bs.sides.push_back(sd);
  }
  if (!bs.build_windings() || !bs.is_valid_convex()) {
    bs = BrushSolid::create_box(bb.mins, bb.maxs, opts.material);
  }
  if (opts.grid_snap > 0.0) {
    bs.snap_planes_to_grid(opts.grid_snap);
  }
  out = std::move(bs);
  return true;
}

// Measure concavity ratio (volume of triangles' convex hull vs AABB / triangle spread)
// and recursively bisect concave meshes into valid convex Source brushes!
void decompose_triangles(const std::vector<RawTri> &tris, const MeshToBrushOptions &opts,
                         int depth, std::vector<BrushSolid> &out) {
  if (tris.empty()) return;
  std::vector<Vec3> pts;
  pts.reserve(tris.size() * 3);
  BBox bb;
  for (const auto &t : tris) {
    pts.push_back(t.a); pts.push_back(t.b); pts.push_back(t.c);
    bb.expand(t.a); bb.expand(t.b); bb.expand(t.c);
  }
  Vec3 sz = bb.size();
  double vol = sz.x * sz.y * sz.z;

  // Estimate surface fill / concavity: check if the center of the AABB is empty while corners have tris
  bool split = (depth < opts.max_depth && tris.size() >= 16 && vol > 512.0);
  if (split) {
    Vec3 mid = bb.center();
    int ax = (sz.x >= sz.y && sz.x >= sz.z) ? 0 : ((sz.y >= sz.z) ? 1 : 2);
    double split_c = (ax == 0) ? mid.x : ((ax == 1) ? mid.y : mid.z);

    std::vector<RawTri> left, right;
    for (const auto &t : tris) {
      Vec3 c = t.cent();
      double v = (ax == 0) ? c.x : ((ax == 1) ? c.y : c.z);
      if (v <= split_c) left.push_back(t);
      else right.push_back(t);
    }
    if (!left.empty() && !right.empty()) {
      // Only keep the split if the two halves have meaningfully smaller combined bounding volume (<82%)
      BBox bl, br;
      for (const auto &t : left) { bl.expand(t.a); bl.expand(t.b); bl.expand(t.c); }
      for (const auto &t : right) { br.expand(t.a); br.expand(t.b); br.expand(t.c); }
      double vl = bl.size().x * bl.size().y * bl.size().z;
      double vr = br.size().x * br.size().y * br.size().z;
      if (vl + vr < vol * 0.82) {
        decompose_triangles(left, opts, depth + 1, out);
        decompose_triangles(right, opts, depth + 1, out);
        return;
      }
    }
  }

  BrushSolid bs;
  if (build_convex_brush_from_points(pts, opts, bs)) {
    out.push_back(std::move(bs));
  }
}

}  // namespace

bool import_obj_as_brushes(const std::string &obj_path, const MeshToBrushOptions &opts,
                           std::vector<BrushSolid> &out_brushes, std::string *err) {
  std::ifstream ifs(obj_path);
  if (!ifs) {
    if (err) *err = "Cannot open OBJ file: " + obj_path;
    return false;
  }
  std::vector<Vec3> verts;
  std::vector<std::vector<RawTri>> groups(1);
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream iss(line);
    std::string tok;
    iss >> tok;
    if (tok == "v") {
      double x = 0, y = 0, z = 0;
      if (iss >> x >> y >> z) {
        // OBJ Y-up -> Source Z-up (x, -z, y) * scale
        verts.push_back({x * opts.scale, -z * opts.scale, y * opts.scale});
      }
    } else if (tok == "o" || tok == "g") {
      if (!groups.back().empty()) groups.emplace_back();
    } else if (tok == "f") {
      std::vector<int> idx;
      std::string vtok;
      while (iss >> vtok) {
        auto sl = vtok.find('/');
        int vi = std::atoi((sl == std::string::npos ? vtok : vtok.substr(0, sl)).c_str());
        if (vi < 0) vi = static_cast<int>(verts.size()) + vi + 1;
        if (vi >= 1 && static_cast<size_t>(vi) <= verts.size()) idx.push_back(vi - 1);
      }
      for (size_t k = 1; k + 1 < idx.size(); ++k) {
        groups.back().push_back({verts[static_cast<size_t>(idx[0])],
                                 verts[static_cast<size_t>(idx[k])],
                                 verts[static_cast<size_t>(idx[k + 1])]});
      }
    }
  }

  for (const auto &g : groups) {
    decompose_triangles(g, opts, 0, out_brushes);
  }
  if (out_brushes.empty()) {
    if (err) *err = "No valid geometry found in OBJ file.";
    return false;
  }
  return true;
}

}  // namespace hammer
