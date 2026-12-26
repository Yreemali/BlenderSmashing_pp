#pragma once

#include "source_core/brush.hpp"

#include <string>
#include <vector>

namespace hammer {

// Clean-room Mesh-to-Convex-Brush converter (Blender .OBJ -> valid Source CSG BrushSolids).
// Supports:
//  1. Multi-object / connected-component splitting
//  2. Recursive PCA/median concave decomposition into convex sub-hulls
//  3. Exact 3D convex hull plane extraction + Valve220 UV projection + grid snapping
struct MeshToBrushOptions {
  double scale = 40.0;        // Blender meters -> Source Hammer Units (~40 HU/m)
  double grid_snap = 1.0;     // Snap plane coordinates to Source grid
  int max_depth = 3;          // Max recursive convex decomposition depth (up to 8 parts per object)
  int max_planes_per_brush = 24;
  std::string material = "DEV/DEV_MEASUREGENERIC01B";
};

bool import_obj_as_brushes(const std::string &obj_path, const MeshToBrushOptions &opts,
                           std::vector<source_core::BrushSolid> &out_brushes,
                           std::string *err = nullptr);

}  // namespace hammer
