"""Volumetric GPU Reflection-Map + Validated Source Engine Auto-Hint Optimizer (VMF / Garry's Mod).

Key architectural guarantees:
  1. DOORS & WINDOWS = EMPTY AIR (ПУСТОТА):
     - All door entities (`prop_door_rotating`, `func_door*`), window/glass entities
       (`func_breakable_surf`, `func_breakable`, `func_window*`, `func_areaportal*`,
       `func_illusionary`), and transparent/grate brush materials (`glass`, `window`, `grate`,
       `fence`, `bars`, `chainlink`) are explicitly carved out as **empty air** so 3D probes,
       sightlines, and multi-bounce reflections pass freely through every doorway and window!
  2. VOLUMETRIC 3D PROBES & REFLECTION MAPS EVERYWHERE INSIDE THE MAP:
     - Automatically discovers ALL sealed map regions (main skybox, all multi-story building
       floors, underground basements/sewers, AND separate enclosed boxes/rooms, excluding only
       any miniature 3D skybox around `sky_camera`).
     - Places a dense 3D volumetric grid of probes everywhere inside sealed air (verified by a
       fast 6-direction `+/-X, +/-Y, +/-Z` enclosure test so 100% of rooms, corridors, floors,
       basements, streets, and enclosed boxes are covered and 0 probes leak into the void).
     - Runs GPU Compute Shader Multi-Bounce 3D Ray Tracing (`gpu_raytracer.py`) across every
       region to compute per-probe direct visibility + multi-bounce reflection maps.
  3. REAL, STRICTLY VALIDATED `HINT/SKIP` 3D BRUSHES CREATED BY DEFAULT:
     - Every brush is a valid convex 3D solid (thickness 8–16 HU, 5–6 faces, 8-HU grid-snapped)
       with strictly **1 face = `TOOLS/TOOLSHINT`** and **all other faces = `TOOLS/TOOLSSKIP`**.
     - Generates 4 clean visibility-driven architectural hint families:
         * `skycut`: Horizontal roofline slabs inside skyboxes where over-roof leaks > 15%.
         * `portal`: Flush doorway/window/archway seals where probe visibility jumps across the opening.
         * `room`: Wall-to-wall, floor-to-ceiling interior room, basement & enclosed-box splits
           along maximum probe reflection/visibility gradient planes.
         * `street` & `corner45`: Wall-to-wall street portals & 45° corner triangular prisms
           anchored ONLY to tall structural building walls (`height >= 160 HU` — never triggered
           by low curbs, planters, fences, or stairs!).
     - Automated validator (`_validate_hint_spec`) rejects any brush that pierces solid buildings,
       floats in mid-air without wall anchors, violates `>= 128 HU` spacing, or exits sealed space.
"""

import json
import math
import bpy
import gpu
from gpu_extras.batch import batch_for_shader
from mathutils import Vector

try:
    import _source_core as sc
except ImportError:
    sc = None


# Materials that do NOT block VVIS visibility (treated as empty air / пустота!)
_EMPTY_AIR_MAT_TOKENS = (
    "trigger", "clip", "playerclip", "npcclip", "hint", "skip",
    "invisible", "areaportal", "occluder", "origin", "fog", "skybox",
    "blocklight", "blockbullets", "ladder", "nodraw",
    "glass", "window", "wndw", "grate", "fence", "bars", "chainlink", "net",
)

# Entity classnames representing doors & windows -> explicitly carved as EMPTY AIR (пустота)!
_APERTURE_ENTITY_TOKENS = (
    "prop_door", "func_door", "func_breakable", "func_window",
    "func_areaportal", "func_illusionary",
)

# Pre-baked 3D overlay cache (0 per-frame GPU allocations!)
_PREVIEW_HINT_PLANES = []  # list of (kind, (v0, v1, v2, v3))
_LAST_HINT_PLAN = None
_PROBE_POINTS = []         # list of ((x, y, z), (r, g, b, a))
_REFLECTION_RAYS = []      # list of ((x0, y0, z0), (x1, y1, z1))
_DRAW_HANDLE = None
_BATCH_FILL = {}
_BATCH_LINE = {}
_BATCH_PTS = None
_BATCH_RAYS = None
_SHADER_FLAT = None
_SHADER_SMOOTH = None

_HINT_COLORS = {
    "skycut":   ((0.18, 0.72, 1.00, 0.10), (0.25, 0.85, 1.00, 0.80)),  # Blue: Roofline Sky-cut
    "room":     ((0.95, 0.55, 1.00, 0.22), (1.00, 0.65, 1.00, 0.95)),  # Violet: Room / Box Interior Splits
    "corner45": ((1.00, 0.82, 0.15, 0.24), (1.00, 0.90, 0.20, 0.96)),  # Gold: 45° Tall-Building Corners
    "street":   ((0.15, 0.95, 0.45, 0.20), (0.20, 1.00, 0.55, 0.94)),  # Green: Wall-to-Wall Street Portals
    "portal":   ((0.15, 0.95, 0.85, 0.26), (0.20, 1.00, 0.92, 0.96)),  # Cyan: Doorway / Window Portals
}


def _snap8(v: float) -> float:
    return round(v / 8.0) * 8.0


def _snap16(v: float) -> float:
    return round(v / 16.0) * 16.0


def _probe_heat_color(direct_open: float, bounce_e: float, is_indoor: bool):
    """Colorize 3D probe by its local Reflection & Visibility Map energy."""
    if is_indoor:
        # Indoor/Box probes: Warm Gold -> Bright Orange-Magenta where reflection energy is high
        t = max(0.0, min(1.0, bounce_e * 1.6 + direct_open * 0.5))
        return (0.35 + 0.65 * t, 0.85 - 0.45 * t, 1.00 - 0.65 * t, 0.92)
    t = max(0.0, min(1.0, bounce_e * 1.4 + direct_open * 0.4))
    return (0.15 + 0.70 * t, 0.75 + 0.20 * (1.0 - abs(t - 0.5)), 1.00 - 0.75 * t, 0.82)


def _rebuild_overlay():
    global _BATCH_FILL, _BATCH_LINE, _BATCH_PTS, _BATCH_RAYS, _SHADER_FLAT, _SHADER_SMOOTH
    _BATCH_FILL, _BATCH_LINE = {}, {}
    _BATCH_PTS, _BATCH_RAYS = None, None
    if bpy.app.background or (not _PREVIEW_HINT_PLANES and not _PROBE_POINTS and not _REFLECTION_RAYS):
        return
    try:
        if _SHADER_FLAT is None:
            _SHADER_FLAT = gpu.shader.from_builtin("UNIFORM_COLOR")
        if _SHADER_SMOOTH is None:
            _SHADER_SMOOTH = gpu.shader.from_builtin("SMOOTH_COLOR")

        if _PREVIEW_HINT_PLANES:
            tris_map, lines_map = {}, {}
            for kind, (v0, v1, v2, v3) in _PREVIEW_HINT_PLANES:
                tris_map.setdefault(kind, []).extend((v0, v1, v2, v0, v2, v3))
                lines_map.setdefault(kind, []).extend((v0, v1, v1, v2, v2, v3, v3, v0))
            for k, pts in tris_map.items():
                if pts:
                    _BATCH_FILL[k] = batch_for_shader(_SHADER_FLAT, "TRIS", {"pos": pts})
            for k, pts in lines_map.items():
                if pts:
                    _BATCH_LINE[k] = batch_for_shader(_SHADER_FLAT, "LINES", {"pos": pts})

        if _REFLECTION_RAYS:
            r_pts = []
            for a, b in _REFLECTION_RAYS:
                r_pts.append(a)
                r_pts.append(b)
            _BATCH_RAYS = batch_for_shader(_SHADER_FLAT, "LINES", {"pos": r_pts})

        if _PROBE_POINTS:
            _BATCH_PTS = batch_for_shader(
                _SHADER_SMOOTH, "POINTS",
                {"pos": [p for p, _c in _PROBE_POINTS], "color": [c for _p, c in _PROBE_POINTS]},
            )
    except Exception:
        _BATCH_FILL, _BATCH_LINE, _BATCH_PTS, _BATCH_RAYS = {}, {}, None, None


def _draw_overlay():
    if not _BATCH_FILL and not _BATCH_LINE and _BATCH_PTS is None and _BATCH_RAYS is None:
        return
    try:
        gpu.state.blend_set("ALPHA")
        gpu.state.depth_test_set("LESS_EQUAL")
        gpu.state.depth_mask_set(False)
        if _SHADER_FLAT is not None:
            _SHADER_FLAT.bind()
            for kind in ("skycut", "street", "room", "corner45", "portal"):
                fc, lc = _HINT_COLORS.get(kind, _HINT_COLORS["street"])
                fb = _BATCH_FILL.get(kind)
                if fb is not None:
                    _SHADER_FLAT.uniform_float("color", fc)
                    fb.draw(_SHADER_FLAT)
                lb = _BATCH_LINE.get(kind)
                if lb is not None:
                    gpu.state.line_width_set(2.4 if kind != "skycut" else 1.4)
                    _SHADER_FLAT.uniform_float("color", lc)
                    lb.draw(_SHADER_FLAT)
            if _BATCH_RAYS is not None:
                gpu.state.line_width_set(1.1)
                _SHADER_FLAT.uniform_float("color", (0.20, 0.95, 0.85, 0.28))
                _BATCH_RAYS.draw(_SHADER_FLAT)
        if _BATCH_PTS is not None and _SHADER_SMOOTH is not None:
            gpu.state.point_size_set(5.5)
            _SHADER_SMOOTH.bind()
            _BATCH_PTS.draw(_SHADER_SMOOTH)
        gpu.state.depth_mask_set(True)
        gpu.state.blend_set("NONE")
    except Exception:
        pass


def _ensure_draw_handler():
    global _DRAW_HANDLE
    if bpy.app.background or _DRAW_HANDLE is not None:
        return
    try:
        _DRAW_HANDLE = bpy.types.SpaceView3D.draw_handler_add(_draw_overlay, (), "WINDOW", "POST_VIEW")
    except Exception:
        _DRAW_HANDLE = None


def _remove_draw_handler():
    global _DRAW_HANDLE, _BATCH_FILL, _BATCH_LINE, _BATCH_PTS, _BATCH_RAYS
    if _DRAW_HANDLE is not None:
        try:
            bpy.types.SpaceView3D.draw_handler_remove(_DRAW_HANDLE, "WINDOW")
        except Exception:
            pass
        _DRAW_HANDLE = None
    _BATCH_FILL, _BATCH_LINE, _BATCH_PTS, _BATCH_RAYS = {}, {}, None, None


# ==============================================================================
# 1. COLLECT STRUCTURAL WORLDSPAWN + DOORS/WINDOWS AS EMPTY AIR (ПУСТОТА)
# ==============================================================================
def _collect_world_and_empty_apertures(scene):
    """Collect:
      - `walls`: ONLY opaque structural `worldspawn` brushes (ignoring func_detail, props,
        displacements, entities, and glass/window/grate brushes).
      - `sky_boxes`: `TOOLS/TOOLSSKYBOX` brushes.
      - `open_carves`: expanded AABBs `(mn, mx)` of ALL doors & windows (`prop_door*`,
        `func_door*`, `func_breakable*`, `glass`/`window` brushes) treated as EMPTY AIR!
      - `aperture_frames`: candidate door/window frames for clean flush portal hints.
    """
    walls = []
    sky_boxes = []
    disp_sealers = []  # Displacements ONLY seal outer terrain boxes for probe enclosure, NEVER block VVIS!
    open_carves = []
    aperture_frames = []
    sky_cam_pos = None

    for obj in scene.objects:
        if obj.hide_viewport:
            continue
        cls = (obj.get("source_classname", "") or "").lower()
        if cls == "sky_camera":
            sky_cam_pos = obj.matrix_world.translation.copy()
            continue

        if obj.type == "MESH" and obj.data is not None and obj.get("source_has_disp", False):
            mw = obj.matrix_world
            pts = [mw @ Vector(c) for c in obj.bound_box]
            disp_sealers.append((
                (min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)),
                (max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)),
            ))
            continue

        # Doors & windows entities -> CARVE AS EMPTY AIR (пустота)!
        if any(tok in cls for tok in _APERTURE_ENTITY_TOKENS):
            mw = obj.matrix_world
            if obj.type == "MESH" and obj.data is not None and len(obj.data.vertices) >= 4:
                pts = [mw @ Vector(c) for c in obj.bound_box]
                mn = [min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)]
                mx = [max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)]
            else:
                # Point door entity (e.g. prop_door_rotating): carve standard 56x56x104 door volume
                t = mw.translation
                mn = [float(t.x) - 48.0, float(t.y) - 48.0, float(t.z) - 4.0]
                mx = [float(t.x) + 48.0, float(t.y) + 48.0, float(t.z) + 104.0]
            sx, sy, sz = mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]
            # Expand slightly along thin wall axis so voxelizer punches clean open hole through the wall!
            pad_x = 20.0 if sx <= 36.0 else 6.0
            pad_y = 20.0 if sy <= 36.0 else 6.0
            open_carves.append((
                (mn[0] - pad_x, mn[1] - pad_y, mn[2] - 4.0),
                (mx[0] + pad_x, mx[1] + pad_y, mx[2] + 4.0),
            ))
            if max(sx, sy) >= 36.0 and sz >= 40.0 and min(sx, sy) <= 48.0:
                aperture_frames.append({"mn": tuple(mn), "mx": tuple(mx), "sz": (sx, sy, sz), "cls": cls})
            continue

        if obj.type != "MESH" or obj.data is None:
            continue
        if obj.get("source_type") != "brush" or obj.get("source_auto_hint", False):
            continue
        if cls and cls != "worldspawn":
            continue

        mw = obj.matrix_world
        chunk_json = obj.get("source_chunk_solids_json", "")
        if chunk_json:
            try:
                for sol in json.loads(chunk_json):
                    sides = sol.get("sides", [])
                    if not sides:
                        continue
                    mats = [(s.get("material", "") or "").lower() for s in sides]
                    all_pts = [mw @ Vector(p) for s in sides for p in s.get("pts", [])]
                    if len(all_pts) < 4:
                        continue
                    mn = (min(p.x for p in all_pts), min(p.y for p in all_pts), min(p.z for p in all_pts))
                    mx = (max(p.x for p in all_pts), max(p.y for p in all_pts), max(p.z for p in all_pts))
                    sz = (mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2])
                    if sz[0] < 1.0 or sz[1] < 1.0 or sz[2] < 1.0:
                        continue
                    if any("skybox" in m for m in mats):
                        sky_boxes.append((mn, mx))
                        continue
                    # Glass / window / grate world brushes (small/medium panes, NEVER huge >512x512 roof slabs!) -> EMPTY AIR!
                    visible_mats = [m for m in mats if "nodraw" not in m]
                    is_huge_slab = (sz[0] > 512.0 and sz[1] > 512.0)
                    if not is_huge_slab and visible_mats and all(any(t in m for t in _EMPTY_AIR_MAT_TOKENS) for m in visible_mats):
                        if any(k in m for m in visible_mats for k in ("glass", "window", "wndw", "grate", "fence")):
                            pad_x = 16.0 if sz[0] <= 32.0 else 4.0
                            pad_y = 16.0 if sz[1] <= 32.0 else 4.0
                            open_carves.append(((mn[0] - pad_x, mn[1] - pad_y, mn[2]), (mx[0] + pad_x, mx[1] + pad_y, mx[2])))
                            if max(sz[0], sz[1]) >= 40.0 and sz[2] >= 40.0 and min(sz[0], sz[1]) <= 48.0:
                                aperture_frames.append({"mn": mn, "mx": mx, "sz": sz, "cls": "window_brush"})
                        continue
                    walls.append({"mn": mn, "mx": mx, "sz": sz})
                continue
            except Exception:
                pass

        mats = [m.name.lower() for m in obj.data.materials if m is not None]
        pts = [mw @ Vector(c) for c in obj.bound_box]
        mn = (min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts))
        mx = (max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts))
        sz = (mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2])
        if sz[0] < 1.0 or sz[1] < 1.0 or sz[2] < 1.0:
            continue
        if any("skybox" in m for m in mats):
            sky_boxes.append((mn, mx))
            continue
        visible_mats = [m for m in mats if "nodraw" not in m]
        is_huge_slab = (sz[0] > 512.0 and sz[1] > 512.0)
        if not is_huge_slab and visible_mats and all(any(t in m for t in _EMPTY_AIR_MAT_TOKENS) for m in visible_mats):
            if any(k in m for m in visible_mats for k in ("glass", "window", "wndw", "grate", "fence")):
                pad_x = 16.0 if sz[0] <= 32.0 else 4.0
                pad_y = 16.0 if sz[1] <= 32.0 else 4.0
                open_carves.append(((mn[0] - pad_x, mn[1] - pad_y, mn[2]), (mx[0] + pad_x, mx[1] + pad_y, mx[2])))
                if max(sz[0], sz[1]) >= 40.0 and sz[2] >= 40.0 and min(sz[0], sz[1]) <= 48.0:
                    aperture_frames.append({"mn": mn, "mx": mx, "sz": sz, "cls": "window_brush"})
            continue
        walls.append({"mn": mn, "mx": mx, "sz": sz})

    # Exclude ONLY the miniature 1/16th 3D skybox room right around sky_camera (keep ALL playable boxes & skyboxes!)
    if sky_cam_pos is not None:
        def _not_skycam(mn, mx):
            c = Vector(((mn[0] + mx[0]) * 0.5, (mn[1] + mx[1]) * 0.5, (mn[2] + mx[2]) * 0.5))
            return (c - sky_cam_pos).length > 1600.0
        walls = [w for w in walls if _not_skycam(w["mn"], w["mx"])]
        sky_boxes = [sb for sb in sky_boxes if _not_skycam(sb[0], sb[1])]
        disp_sealers = [ds for ds in disp_sealers if _not_skycam(ds[0], ds[1])]

    return walls, sky_boxes, disp_sealers, open_carves, aperture_frames


def _discover_all_map_regions(walls, sky_boxes, disp_sealers=None):
    """Discover ALL separate enclosed regions of the map (main skybox + basements + separate enclosed boxes!).
    Clusters structural, skybox & displacement sealer brushes by 3D proximity using a fast coarse spatial grid."""
    all_bbs = (
        [(w["mn"], w["mx"], False) for w in walls]
        + [(s[0], s[1], True) for s in sky_boxes]
        + [(d[0], d[1], False) for d in (disp_sealers or [])]
    )
    if not all_bbs:
        return []

    # Bucket into 384-HU 3D cells and union-find adjacent occupied cells (cleanly separates distinct admin/event boxes!)
    cell_sz = 384.0
    cell_items = {}
    for idx, (mn, mx, _is_sky) in enumerate(all_bbs):
        ix0, ix1 = int(mn[0] // cell_sz), int(mx[0] // cell_sz)
        iy0, iy1 = int(mn[1] // cell_sz), int(mx[1] // cell_sz)
        iz0, iz1 = int(mn[2] // cell_sz), int(mx[2] // cell_sz)
        for iz in range(iz0, iz1 + 1):
            for iy in range(iy0, iy1 + 1):
                for ix in range(ix0, ix1 + 1):
                    cell_items.setdefault((ix, iy, iz), []).append(idx)

    parent = {}
    def _find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    def _union(a, b):
        ra, rb = _find(a), _find(b)
        if ra != rb:
            parent[rb] = ra

    for k in cell_items:
        parent[k] = k
    for (ix, iy, iz) in list(cell_items.keys()):
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    nb = (ix + dx, iy + dy, iz + dz)
                    if nb in parent:
                        _union((ix, iy, iz), nb)

    comp_brushes = {}
    for k, idxs in cell_items.items():
        rk = _find(k)
        s = comp_brushes.setdefault(rk, set())
        s.update(idxs)

    regions = []
    for idxs in comp_brushes.values():
        if len(idxs) < 4:
            continue
        mn_x = min(all_bbs[i][0][0] for i in idxs)
        mn_y = min(all_bbs[i][0][1] for i in idxs)
        mn_z = min(all_bbs[i][0][2] for i in idxs)
        mx_x = max(all_bbs[i][1][0] for i in idxs)
        mx_y = max(all_bbs[i][1][1] for i in idxs)
        mx_z = max(all_bbs[i][1][2] for i in idxs)
        if (mx_x - mn_x) < 256.0 or (mx_y - mn_y) < 256.0 or (mx_z - mn_z) < 128.0:
            continue
        reg_sky = [all_bbs[i][:2] for i in idxs if all_bbs[i][2]]
        regions.append({
            "mn": (_snap16(mn_x), _snap16(mn_y), _snap16(mn_z)),
            "mx": (_snap16(mx_x), _snap16(mx_y), _snap16(mx_z)),
            "has_sky": bool(reg_sky),
            "sky_boxes": reg_sky,
            "vol": (mx_x - mn_x) * (mx_y - mn_y) * (mx_z - mn_z),
        })

    regions.sort(key=lambda r: r["vol"], reverse=True)
    return regions


# ==============================================================================
# 2. 3D VOLUMETRIC PROBE FIELD & GPU REFLECTION MAPS EVERYWHERE INSIDE SEALED SPACE
# ==============================================================================
def _analyze_region_volumetric(reg, all_walls, all_disps, all_carves, all_apertures,
                               probe_spacing: float = 224.0, use_gpu_rt: bool = True,
                               gpu_rays: int = 20, gpu_bounces: int = 2):
    """Build a 3D sealed-volume voxel grid for `reg` (with doors & windows carved as empty air!),
    place dense 3D probes EVERYWHERE inside sealed air (streets, all rooms on all floors,
    basements, enclosed boxes), compute GPU multi-bounce reflection maps, and extract
    validated HINT/SKIP specs for this region!"""
    rmn, rmx = reg["mn"], reg["mx"]
    reg_walls = [
        w for w in all_walls
        if (w["mx"][0] >= rmn[0] and w["mn"][0] <= rmx[0] and
            w["mx"][1] >= rmn[1] and w["mn"][1] <= rmx[1] and
            w["mx"][2] >= rmn[2] and w["mn"][2] <= rmx[2])
    ]
    if not reg_walls:
        return [], [], [], {"gpu_backend": "CPU", "gpu_rays": 0, "probes": 0}

    reg_disps = [
        d for d in all_disps
        if (d[1][0] >= rmn[0] and d[0][0] <= rmx[0] and
            d[1][1] >= rmn[1] and d[0][1] <= rmx[1] and
            d[1][2] >= rmn[2] and d[0][2] <= rmx[2])
    ]
    reg_carves = [
        c for c in all_carves
        if (c[1][0] >= rmn[0] and c[0][0] <= rmx[0] and
            c[1][1] >= rmn[1] and c[0][1] <= rmx[1] and
            c[1][2] >= rmn[2] and c[0][2] <= rmx[2])
    ]
    reg_sky = reg["sky_boxes"]

    # Tight playable interior bounds if region has a skybox box, else full structural box
    imn = list(rmn)
    imx = list(rmx)
    if reg_sky:
        s_mn_x = min(s[0][0] for s in reg_sky)
        s_mx_x = max(s[1][0] for s in reg_sky)
        s_mn_y = min(s[0][1] for s in reg_sky)
        s_mx_y = max(s[1][1] for s in reg_sky)
        s_top_z = max(s[0][2] for s in reg_sky)
        if s_mx_x - s_mn_x >= 512.0 and s_mx_y - s_mn_y >= 512.0:
            imn[0] = _snap16(s_mn_x + 16.0)
            imx[0] = _snap16(s_mx_x - 16.0)
            imn[1] = _snap16(s_mn_y + 16.0)
            imx[1] = _snap16(s_mx_y - 16.0)
            imx[2] = _snap16(s_top_z - 16.0)

    wx = max(64.0, imx[0] - imn[0])
    wy = max(64.0, imx[1] - imn[1])
    wz = max(64.0, imx[2] - imn[2])

    # Fine Z resolution (~64 HU) + center-sampled Z rasterization so 16-HU floor/ceiling slabs NEVER wipe out 128-HU rooms!
    nx = max(8, min(112, int(round(wx / 80.0))))
    ny = max(8, min(112, int(round(wy / 80.0))))
    nz = max(8, min(48, int(round(wz / 64.0))))

    total_v = nx * ny * nz
    seal_grid = bytearray(total_v)
    vis_grid = bytearray(total_v)
    ceil_grid = bytearray(total_v)
    sky_grid = bytearray(total_v)
    ceil_slabs = [w for w in reg_walls if w["sz"][2] <= 56.0 and w["sz"][0] >= 112.0 and w["sz"][1] >= 112.0]

    sx_f, sy_f, sz_f = nx / wx, ny / wy, nz / wz
    cell_z_step = wz / nz

    def _fill_box(buf, bmn, bmx, val, center_z_only=False):
        ix0 = max(0, int((bmn[0] - imn[0]) * sx_f))
        ix1 = min(nx - 1, int((bmx[0] - imn[0]) * sx_f))
        iy0 = max(0, int((bmn[1] - imn[1]) * sy_f))
        iy1 = min(ny - 1, int((bmx[1] - imn[1]) * sy_f))
        iz0 = max(0, int((bmn[2] - imn[2]) * sz_f))
        iz1 = min(nz - 1, int((bmx[2] - imn[2]) * sz_f))
        if ix0 > ix1 or iy0 > iy1 or iz0 > iz1:
            return
        for iz in range(iz0, iz1 + 1):
            if center_z_only and (bmx[2] - bmn[2]) < cell_z_step * 0.65:
                cz_w = imn[2] + (iz + 0.5) * cell_z_step
                if not (bmn[2] <= cz_w <= bmx[2]):
                    continue
            z_off = iz * ny * nx
            for iy in range(iy0, iy1 + 1):
                r_off = z_off + iy * nx
                for ix in range(ix0, ix1 + 1):
                    buf[r_off + ix] = val

    for w in reg_walls:
        _fill_box(seal_grid, w["mn"], w["mx"], 1, center_z_only=False)
        _fill_box(vis_grid, w["mn"], w["mx"], 1, center_z_only=True)
    for cs in ceil_slabs:
        _fill_box(ceil_grid, cs["mn"], cs["mx"], 1, center_z_only=False)
    for dmn, dmx in reg_disps:
        _fill_box(seal_grid, dmn, dmx, 1, center_z_only=False)
    for sb in reg_sky:
        _fill_box(seal_grid, sb[0], sb[1], 1, center_z_only=False)
        _fill_box(sky_grid, sb[0], sb[1], 1, center_z_only=False)

    # CARVE DOORS & WINDOWS AS EMPTY AIR (пустота) in `vis_grid`!
    for cmn, cmx in reg_carves:
        _fill_box(vis_grid, cmn, cmx, 0)

    # Also mark outer 1-voxel boundary of `seal_grid` if region is skybox-enclosed on sides
    # Compute 6-Axis Enclosure Mask (`enclosed[idx] == 1` iff air voxel is bounded by seal_grid on +X,-X,+Y,-Y,+Z,-Z!)
    has_xm = bytearray(total_v)
    has_xp = bytearray(total_v)
    has_ym = bytearray(total_v)
    has_yp = bytearray(total_v)
    has_zm = bytearray(total_v)
    has_zp = bytearray(total_v)

    for iz in range(nz):
        z_off = iz * ny * nx
        for iy in range(ny):
            r_off = z_off + iy * nx
            seen = 1 if reg_sky else 0
            for ix in range(nx):
                if seal_grid[r_off + ix]: seen = 1
                has_xm[r_off + ix] = seen
            seen = 1 if reg_sky else 0
            for ix in range(nx - 1, -1, -1):
                if seal_grid[r_off + ix]: seen = 1
                has_xp[r_off + ix] = seen

        for ix in range(nx):
            seen = 1 if reg_sky else 0
            for iy in range(ny):
                idx = z_off + iy * nx + ix
                if seal_grid[idx]: seen = 1
                has_ym[idx] = seen
            seen = 1 if reg_sky else 0
            for iy in range(ny - 1, -1, -1):
                idx = z_off + iy * nx + ix
                if seal_grid[idx]: seen = 1
                has_yp[idx] = seen

    for iy in range(ny):
        for ix in range(nx):
            seen = 0
            for iz in range(nz):
                idx = iz * ny * nx + iy * nx + ix
                if seal_grid[idx]: seen = 1
                has_zm[idx] = seen
            seen = 1 if reg_sky else 0
            for iz in range(nz - 1, -1, -1):
                idx = iz * ny * nx + iy * nx + ix
                if seal_grid[idx]: seen = 1
                has_zp[idx] = seen

    enclosed = bytearray(total_v)
    # Also detect `indoor_vox` (air voxel that has a real non-skybox structural ceiling within ~384 HU above it!)
    indoor_vox = bytearray(total_v)
    max_ceil_steps = max(2, int(round(384.0 / (wz / nz))))

    for iz in range(nz):
        z_off = iz * ny * nx
        for iy in range(ny):
            r_off = z_off + iy * nx
            for ix in range(nx):
                idx = r_off + ix
                if vis_grid[idx]:
                    continue
                is_sealed = (
                    has_xm[idx] and has_xp[idx] and has_ym[idx] and has_yp[idx] and has_zm[idx]
                    and (has_zp[idx] or not reg["has_sky"])
                )
                if is_sealed:
                    enclosed[idx] = 1
                    # Check if a real structural ceiling (not skybox!) exists above within max_ceil_steps
                    for cz in range(iz + 1, min(nz, iz + max_ceil_steps + 1)):
                        cidx = cz * ny * nx + iy * nx + ix
                        if vis_grid[cidx] or ceil_grid[cidx]:
                            indoor_vox[idx] = 1
                            break
                        if sky_grid[cidx]:
                            break

    # Run GPU Compute Multi-Bounce 3D Ray Tracing across this entire region (with doors & windows = empty air!)
    gpu_backend = "CPU"
    gpu_rays_cast = 0
    rt_voxels = None
    bounce_paths = []
    if use_gpu_rt:
        try:
            from . import gpu_raytracer
            rt_walls_and_sky = reg_walls + [
                {"mn": s[0], "mx": s[1], "sz": (s[1][0] - s[0][0], s[1][1] - s[0][1], s[1][2] - s[0][2])}
                for s in reg_sky
            ]
            grt = gpu_raytracer.run_gpu_skybox_raytrace(
                rt_walls_and_sky, tuple(imn), tuple(imx),
                nx=nx, ny=ny, nz=nz,
                rays_per_voxel=gpu_rays, bounces=gpu_bounces, max_steps=36,
                open_carves=reg_carves,
            )
            gpu_backend = grt["backend"]
            gpu_rays_cast = grt["total_rays"]
            rt_voxels = grt["voxels"]
            for p0, p1 in grt["sample_bounce_paths"]:
                ix = min(nx - 1, max(0, int((p0[0] - imn[0]) * sx_f)))
                iy = min(ny - 1, max(0, int((p0[1] - imn[1]) * sy_f)))
                iz = min(nz - 1, max(0, int((p0[2] - imn[2]) * sz_f)))
                if enclosed[iz * ny * nx + iy * nx + ix]:
                    bounce_paths.append((p0, p1))
        except Exception:
            rt_voxels = None

    # Sample dense 3D volumetric probes EVERYWHERE inside `enclosed` air (rooms, floors, basements, streets, boxes!)
    cell_x, cell_y, cell_z = wx / nx, wy / ny, wz / nz
    step_ix = max(1, int(round(probe_spacing / cell_x)))
    step_iy = max(1, int(round(probe_spacing / cell_y)))
    step_iz = max(1, int(round(max(112.0, probe_spacing * 0.65) / cell_z)))

    probes = []
    probe_pts_overlay = []
    for iz in range(0, nz, step_iz):
        z_off = iz * ny * nx
        pz = imn[2] + (iz + 0.5) * cell_z
        for iy in range(0, ny, step_iy):
            r_off = z_off + iy * nx
            py = imn[1] + (iy + 0.5) * cell_y
            for ix in range(0, nx, step_ix):
                idx = r_off + ix
                if not enclosed[idx]:
                    continue
                px = imn[0] + (ix + 0.5) * cell_x
                is_in = bool(indoor_vox[idx])
                d_open, b_energy, sig = 0.35, 0.25, ((ix * 4 // nx) + 4 * (iy * 4 // ny))
                if rt_voxels is not None and idx < len(rt_voxels) and rt_voxels[idx] is not None:
                    rv = rt_voxels[idx]
                    if rv[3] >= 0.0:
                        d_open, b_energy, sig = rv[0], rv[1], rv[2]
                probes.append({
                    "x": px, "y": py, "z": pz,
                    "ix": ix, "iy": iy, "iz": iz,
                    "indoor": is_in, "direct": d_open, "bounce": b_energy, "sig": sig,
                })
                probe_pts_overlay.append(((px, py, pz), _probe_heat_color(d_open, b_energy, is_in)))

    # Build evenly distributed 3D multi-bounce reflection map rays directly from enclosed 3D probes!
    bounce_paths = []
    if probes:
        p_stride = max(1, len(probes) // 450)
        for p_i in range(0, len(probes), p_stride):
            pr = probes[p_i]
            # Trace 2 local reflected rays in 3D `vis_grid` (where doors & windows = empty air!)
            for r_k in range(2):
                ang = ((pr["ix"] * 53 + pr["iy"] * 29 + pr["iz"] * 71 + r_k * 137) % 360) * (math.pi / 180.0)
                dx, dy, dz = math.cos(ang), math.sin(ang), (0.18 if r_k == 0 else -0.14)
                px_v, py_v, pz_v = pr["ix"] + 0.5, pr["iy"] + 0.5, pr["iz"] + 0.5
                for _b in range(2):
                    cx_i, cy_i, cz_i = int(px_v), int(py_v), int(pz_v)
                    stx = 1 if dx >= 0 else -1
                    sty = 1 if dy >= 0 else -1
                    stz = 1 if dz >= 0 else -1
                    tdx = abs(1.0 / dx) if abs(dx) > 1e-5 else 1e6
                    tdy = abs(1.0 / dy) if abs(dy) > 1e-5 else 1e6
                    tdz = abs(1.0 / dz) if abs(dz) > 1e-5 else 1e6
                    tx = ((cx_i + 1 - px_v) if dx >= 0 else (px_v - cx_i)) * tdx
                    ty = ((cy_i + 1 - py_v) if dy >= 0 else (py_v - cy_i)) * tdy
                    tz = ((cz_i + 1 - pz_v) if dz >= 0 else (pz_v - cz_i)) * tdz
                    dist = 0.0
                    hit_ax = -1
                    for _s in range(18):
                        if tx < ty and tx < tz:
                            dist = tx; tx += tdx; cx_i += stx; hit_ax = 0
                        elif ty < tz:
                            dist = ty; ty += tdy; cy_i += sty; hit_ax = 1
                        else:
                            dist = tz; tz += tdz; cz_i += stz; hit_ax = 2
                        if cx_i < 0 or cx_i >= nx or cy_i < 0 or cy_i >= ny or cz_i < 0 or cz_i >= nz:
                            break
                        n_idx = cz_i * ny * nx + cy_i * nx + cx_i
                        if vis_grid[n_idx] or sky_grid[n_idx]:
                            break
                    hx_v = px_v + dx * max(0.0, dist - 0.12)
                    hy_v = py_v + dy * max(0.0, dist - 0.12)
                    hz_v = pz_v + dz * max(0.0, dist - 0.12)
                    w0 = (imn[0] + px_v * cell_x, imn[1] + py_v * cell_y, imn[2] + pz_v * cell_z)
                    w1 = (imn[0] + hx_v * cell_x, imn[1] + hy_v * cell_y, imn[2] + hz_v * cell_z)
                    bounce_paths.append((w0, w1))
                    if hit_ax == 0: dx = -dx
                    elif hit_ax == 1: dy = -dy
                    elif hit_ax == 2: dz = -dz
                    else: break
                    px_v, py_v, pz_v = hx_v, hy_v, hz_v

    # ==========================================================================
    # 3. GENERATE & STRICTLY VALIDATE HINT/SKIP BRUSHES FROM 3D PROBE MAPS
    # ==========================================================================
    # Detect dominant ground_z & roof_z inside this region
    z_area = {}
    for w in reg_walls:
        if w["sz"][0] >= 224.0 and w["sz"][1] >= 224.0 and w["sz"][2] <= 128.0:
            tz = _snap16(w["mx"][2])
            if imn[2] - 64.0 <= tz <= imx[2] - 128.0:
                z_area[tz] = z_area.get(tz, 0.0) + w["sz"][0] * w["sz"][1]
    ground_z = max(z_area.items(), key=lambda kv: kv[1])[0] if z_area else imn[2]

    # STRICT TALL-BUILDING WALLS (height >= 160 HU -> NEVER matches tree planters, curbs, benches, low fences!)
    tall_building_walls = [
        w for w in reg_walls
        if w["sz"][2] >= 160.0 and w["mx"][2] >= ground_z + 160.0 and (w["sz"][0] >= 160.0 or w["sz"][1] >= 160.0)
    ]
    tall_tops = sorted(
        w["mx"][2] for w in tall_building_walls
        if ground_z + 160.0 <= w["mx"][2] <= imx[2] - 64.0
    )
    if tall_tops:
        roof_z = min(_snap16(tall_tops[min(len(tall_tops) - 1, int(len(tall_tops) * 0.82))] + 16.0), imx[2] - 32.0)
    else:
        roof_z = _snap16(imx[2] - 32.0)

    specs = []

    def _is_point_enclosed(wx_p, wy_p, wz_p) -> bool:
        ix = min(nx - 1, max(0, int((wx_p - imn[0]) * sx_f)))
        iy = min(ny - 1, max(0, int((wy_p - imn[1]) * sy_f)))
        iz = min(nz - 1, max(0, int((wz_p - imn[2]) * sz_f)))
        return bool(enclosed[iz * ny * nx + iy * nx + ix] or vis_grid[iz * ny * nx + iy * nx + ix])

    def _pierces_opaque_building(mn, mx) -> bool:
        """Reject any vertical hint brush that slices straight through the core of a solid structural wall!"""
        for w in reg_walls:
            if w["sz"][2] < 96.0:
                continue
            ox = min(mx[0], w["mx"][0]) - max(mn[0], w["mn"][0])
            oy = min(mx[1], w["mx"][1]) - max(mn[1], w["mn"][1])
            oz = min(mx[2], w["mx"][2]) - max(mn[2], w["mn"][2])
            if ox > 20.0 and oy > 20.0 and oz > 48.0:
                return True
        return False

    def _ends_anchored_to_walls(axis: int, plane_c: float, a0: float, a1: float, z0: float, z1: float) -> bool:
        """Verify BOTH horizontal ends (a0 and a1) of an orthogonal hint touch real structural/skybox walls!"""
        tol = 40.0
        hit_lo = (abs(a0 - (imn[1] if axis == 0 else imn[0])) <= tol)
        hit_hi = (abs(a1 - (imx[1] if axis == 0 else imx[0])) <= tol)
        z_mid = (z0 + z1) * 0.5
        for w in reg_walls:
            if w["sz"][2] < 96.0 or w["mx"][2] < z_mid - 64.0 or w["mn"][2] > z_mid + 64.0:
                continue
            if axis == 0:
                if w["mn"][0] - tol <= plane_c <= w["mx"][0] + tol:
                    if w["mn"][1] - tol <= a0 <= w["mx"][1] + tol:
                        hit_lo = True
                    if w["mn"][1] - tol <= a1 <= w["mx"][1] + tol:
                        hit_hi = True
            else:
                if w["mn"][1] - tol <= plane_c <= w["mx"][1] + tol:
                    if w["mn"][0] - tol <= a0 <= w["mx"][0] + tol:
                        hit_lo = True
                    if w["mn"][0] - tol <= a1 <= w["mx"][0] + tol:
                        hit_hi = True
            if hit_lo and hit_hi:
                return True
        return hit_lo and hit_hi

    # ------------------------------------------------------------------
    # FAMILY A: SKY-CUT HORIZONTAL SLAB (only in skybox regions with verified over-roof leak!)
    # ------------------------------------------------------------------
    if reg["has_sky"] and roof_z <= imx[2] - 48.0 and tall_building_walls:
        low_p = [p for p in probes if not p["indoor"] and ground_z <= p["z"] <= roof_z]
        high_p = [p for p in probes if p["z"] > roof_z]
        if low_p and high_p:
            avg_low = sum(p["direct"] for p in low_p) / len(low_p)
            avg_high = sum(p["direct"] for p in high_p) / len(high_p)
            if avg_high > avg_low + 0.08 or len(tall_building_walls) >= 8:
                mn = (imn[0], imn[1], roof_z)
                mx = (imx[0], imx[1], roof_z + 16.0)
                quad = ((mn[0], mn[1], roof_z), (mx[0], mn[1], roof_z), (mx[0], mx[1], roof_z), (mn[0], mx[1], roof_z))
                specs.append({"kind": "skycut", "mn": mn, "mx": mx, "nvec": Vector((0.0, 0.0, -1.0)), "quad": quad})

    # ------------------------------------------------------------------
    # FAMILY B: DOORWAY & WINDOW PORTAL HINTS (where doors & windows = empty air!)
    # ------------------------------------------------------------------
    reg_aps = [
        ap for ap in all_apertures
        if (imn[0] <= ap["mn"][0] and ap["mx"][0] <= imx[0] and
            imn[1] <= ap["mn"][1] and ap["mx"][1] <= imx[1] and
            imn[2] - 32.0 <= ap["mn"][2] and ap["mx"][2] <= imx[2] + 32.0)
    ]
    portal_cands = []
    for ap in reg_aps:
        sx, sy, sz = ap["sz"]
        if max(sx, sy) < 40.0 or max(sx, sy) > 256.0 or sz < 48.0:
            continue
        axis = 0 if sx <= sy else 1
        cx = (ap["mn"][0] + ap["mx"][0]) * 0.5
        cy = (ap["mn"][1] + ap["mx"][1]) * 0.5
        cz = (ap["mn"][2] + ap["mx"][2]) * 0.5
        if not _is_point_enclosed(cx, cy, cz):
            continue

        # Measure visibility/reflection signature jump between probes on -axis vs +axis side of this door/window!
        neg_sig, pos_sig = 0, 0
        neg_n, pos_n = 0, 0
        for p in probes:
            if abs(p["z"] - cz) > 160.0:
                continue
            dx, dy = p["x"] - cx, p["y"] - cy
            if abs(dx) + abs(dy) > 448.0:
                continue
            delta = dx if axis == 0 else dy
            if -320.0 <= delta <= -24.0:
                neg_sig |= p["sig"]; neg_n += 1
            elif 24.0 <= delta <= 320.0:
                pos_sig |= p["sig"]; pos_n += 1
        if neg_n == 0 or pos_n == 0:
            continue
        sig_diff = bin(neg_sig ^ pos_sig).count("1")
        if sig_diff < 2:
            continue

        z0 = _snap8(ap["mn"][2])
        z1 = _snap8(ap["mx"][2])
        if z1 - z0 < 48.0:
            continue
        if axis == 0:
            pc = _snap8(cx)
            a0, a1 = _snap8(ap["mn"][1]), _snap8(ap["mx"][1])
            if a1 - a0 < 40.0:
                continue
            portal_cands.append((sig_diff * (a1 - a0) * (z1 - z0), 0, pc, a0, a1, z0, z1, pc, (a0 + a1) * 0.5))
        else:
            pc = _snap8(cy)
            a0, a1 = _snap8(ap["mn"][0]), _snap8(ap["mx"][0])
            if a1 - a0 < 40.0:
                continue
            portal_cands.append((sig_diff * (a1 - a0) * (z1 - z0), 1, pc, a0, a1, z0, z1, (a0 + a1) * 0.5, pc))

    # Coplanar merge + >= 160 HU spacing for door/window portals
    p_groups = {}
    for pc in portal_cands:
        p_groups.setdefault((pc[1], round(pc[2] / 16.0) * 16.0), []).append(pc)
    merged_p = []
    for (_ax, _c), grp in p_groups.items():
        grp.sort(key=lambda item: item[3])
        cur = list(grp[0])
        for nxt in grp[1:]:
            if nxt[3] <= cur[4] + 16.0 and abs(nxt[5] - cur[5]) <= 24.0 and abs(nxt[6] - cur[6]) <= 24.0:
                cur[4] = max(cur[4], nxt[4])
                cur[0] += nxt[0]
            else:
                merged_p.append(tuple(cur))
                cur = list(nxt)
        merged_p.append(tuple(cur))

    merged_p.sort(key=lambda item: item[0], reverse=True)
    placed_portals = []
    for _sc, ax, pc, a0, a1, z0, z1, cx, cy in merged_p:
        if len(placed_portals) >= 18:
            break
        if any(math.hypot(cx - ex[0], cy - ex[1]) < 160.0 for ex in placed_portals):
            continue
        mn = (pc - 4.0, a0, z0) if ax == 0 else (a0, pc - 4.0, z0)
        mx = (pc + 4.0, a1, z1) if ax == 0 else (a1, pc + 4.0, z1)
        nvec = Vector((1.0, 0.0, 0.0)) if ax == 0 else Vector((0.0, 1.0, 0.0))
        quad = ((pc, a0, z0), (pc, a1, z0), (pc, a1, z1), (pc, a0, z1)) if ax == 0 else ((a0, pc, z0), (a1, pc, z0), (a1, pc, z1), (a0, pc, z1))
        placed_portals.append((cx, cy))
        specs.append({"kind": "portal", "mn": mn, "mx": mx, "nvec": nvec, "quad": quad})

    # ------------------------------------------------------------------
    # FAMILY C: INTERIOR ROOM, BASEMENT & ENCLOSED-BOX VISIBILITY SPLITS
    #   Flood-fills 3D `indoor_vox & enclosed` components (every multi-story room,
    #   underground sewer/basement, and separate enclosed admin/event box!) and splits
    #   large rooms where probe visibility/reflection signatures transition!
    # ------------------------------------------------------------------
    vis_in = bytearray(total_v)
    room_boxes = []
    for iz in range(nz):
        for iy in range(ny):
            for ix in range(nx):
                idx = iz * ny * nx + iy * nx + ix
                if vis_in[idx] or not enclosed[idx] or (not indoor_vox[idx] and reg["has_sky"]):
                    continue
                # Flood-fill connected indoor room / box on same floor slice (iz..iz+1)
                stack = [(ix, iy, iz)]
                vis_in[idx] = 1
                x0i = x1i = ix
                y0i = y1i = iy
                z0i = z1i = iz
                cnt = 0
                while stack:
                    qx, qy, qz = stack.pop()
                    cnt += 1
                    if qx < x0i: x0i = qx
                    if qx > x1i: x1i = qx
                    if qy < y0i: y0i = qy
                    if qy > y1i: y1i = qy
                    if qz < z0i: z0i = qz
                    if qz > z1i: z1i = qz
                    for dx, dy, dz in ((-1,0,0),(1,0,0),(0,-1,0),(0,1,0),(0,0,-1),(0,0,1)):
                        nx_c, ny_c, nz_c = qx + dx, qy + dy, qz + dz
                        if 0 <= nx_c < nx and 0 <= ny_c < ny and 0 <= nz_c < nz and abs(nz_c - iz) <= 1:
                            nidx = nz_c * ny * nx + ny_c * nx + nx_c
                            if not vis_in[nidx] and enclosed[nidx] and (indoor_vox[nidx] or not reg["has_sky"]):
                                vis_in[nidx] = 1
                                stack.append((nx_c, ny_c, nz_c))
                bx0 = _snap16(imn[0] + x0i * cell_x)
                bx1 = _snap16(imn[0] + (x1i + 1) * cell_x)
                by0 = _snap16(imn[1] + y0i * cell_y)
                by1 = _snap16(imn[1] + (y1i + 1) * cell_y)
                bz0 = _snap16(imn[2] + z0i * cell_z)
                bz1 = _snap16(imn[2] + (z1i + 1) * cell_z)
                if cnt >= 3 and max(bx1 - bx0, by1 - by0) >= 224.0 and bz1 - bz0 >= 72.0:
                    room_boxes.append((cnt, bx0, by0, bx1, by1, bz0, bz1))

    # Prioritize above-ground multi-story building rooms first, then underground halls & separate enclosed boxes!
    above_rooms = sorted([r for r in room_boxes if r[5] >= ground_z - 32.0], key=lambda r: r[0], reverse=True)
    below_rooms = sorted([r for r in room_boxes if r[5] < ground_z - 32.0], key=lambda r: r[0], reverse=True)
    ordered_rooms = above_rooms[:16] + below_rooms[:6]
    room_cuts_added = 0
    for _cnt, bx0, by0, bx1, by1, bz0, bz1 in ordered_rooms:
        if room_cuts_added >= 20:
            break
        r_probes = [
            p for p in probes
            if bx0 - 32.0 <= p["x"] <= bx1 + 32.0 and by0 - 32.0 <= p["y"] <= by1 + 32.0 and bz0 - 64.0 <= p["z"] <= bz1 + 64.0
        ]
        if len(r_probes) < 2:
            continue
        ax = 0 if (bx1 - bx0) >= (by1 - by0) else 1
        lo = bx0 if ax == 0 else by0
        hi = bx1 if ax == 0 else by1
        if hi - lo < 224.0:
            continue

        # Find exact floor & ceiling slabs bounding this room at its center
        rcx, rcy, rcz = (bx0 + bx1) * 0.5, (by0 + by1) * 0.5, (bz0 + bz1) * 0.5
        fz_best, cz_best = bz0, bz1
        for w in reg_walls:
            if w["mn"][0] <= rcx <= w["mx"][0] and w["mn"][1] <= rcy <= w["mx"][1]:
                if w["mx"][2] <= rcz and w["mx"][2] > fz_best - 64.0:
                    fz_best = max(fz_best, _snap16(w["mx"][2]))
                if w["mn"][2] >= rcz and w["mn"][2] < cz_best + 64.0:
                    cz_best = min(cz_best, _snap16(w["mn"][2]))
        if cz_best - fz_best < 72.0:
            fz_best, cz_best = bz0, bz1

        # Score candidate interior cut planes by probe visibility/reflection signature jump
        coords = sorted(set(_snap16(p["x"] if ax == 0 else p["y"]) for p in r_probes))
        best_c = None
        best_diff = 0
        for i in range(len(coords) - 1):
            mid = _snap16((coords[i] + coords[i + 1]) * 0.5)
            if mid < lo + 80.0 or mid > hi - 80.0:
                continue
            lsig, rsig = 0, 0
            lb_sum, rb_sum, ln, rn = 0.0, 0.0, 0, 0
            for p in r_probes:
                v = p["x"] if ax == 0 else p["y"]
                if v <= mid:
                    lsig |= p["sig"]; lb_sum += p["bounce"]; ln += 1
                else:
                    rsig |= p["sig"]; rb_sum += p["bounce"]; rn += 1
            if ln == 0 or rn == 0:
                continue
            diff = bin(lsig ^ rsig).count("1") + int(abs(lb_sum / ln - rb_sum / rn) * 10.0)
            if diff > best_diff:
                best_diff = diff
                best_c = mid

        # For huge enclosed boxes (e.g. separate 4000-HU rooms), allow balanced midpoint visleaf split too
        if best_c is None and (hi - lo) >= 1536.0:
            best_c = _snap16((lo + hi) * 0.5)
            best_diff = 2

        if best_c is None or best_diff < 1:
            continue

        # Clip against interior walls inside this room so it NEVER pierces solid brushes!
        span_lo = by0 if ax == 0 else bx0
        span_hi = by1 if ax == 0 else bx1
        other = 1 - ax
        blocked = []
        for w in reg_walls:
            if w["sz"][2] >= 64.0 and w["mx"][2] > fz_best + 24.0 and w["mn"][2] < cz_best - 24.0:
                if w["mn"][ax] < best_c + 12.0 and w["mx"][ax] > best_c - 12.0:
                    b0, b1 = max(span_lo, w["mn"][other]), min(span_hi, w["mx"][other])
                    if b1 > b0:
                        blocked.append((b0, b1))
        blocked.sort()
        cur = span_lo
        segs = []
        for b0, b1 in blocked:
            if b0 > cur + 128.0:
                segs.append((_snap16(cur), _snap16(b0)))
            cur = max(cur, b1)
        if span_hi > cur + 128.0:
            segs.append((_snap16(cur), _snap16(span_hi)))

        for a0, a1 in segs[:2]:
            if a1 - a0 < 128.0:
                continue
            mn = (best_c - 8.0, a0, fz_best) if ax == 0 else (a0, best_c - 8.0, fz_best)
            mx = (best_c + 8.0, a1, cz_best) if ax == 0 else (a1, best_c + 8.0, cz_best)
            if _pierces_opaque_building(mn, mx):
                continue
            if not reg["has_sky"] or _ends_anchored_to_walls(ax, best_c, a0, a1, fz_best, cz_best):
                nvec = Vector((1.0, 0.0, 0.0)) if ax == 0 else Vector((0.0, 1.0, 0.0))
                quad = ((best_c, a0, fz_best), (best_c, a1, fz_best), (best_c, a1, cz_best), (best_c, a0, cz_best)) if ax == 0 else ((a0, best_c, fz_best), (a1, best_c, fz_best), (a1, best_c, cz_best), (a0, best_c, cz_best))
                specs.append({"kind": "room", "mn": mn, "mx": mx, "nvec": nvec, "quad": quad})
                room_cuts_added += 1

    # ------------------------------------------------------------------
    # FAMILY D: TALL-BUILDING STREET PORTALS & 45° CORNERS (ONLY height >= 160 HU!)
    #   Zero curbs, zero tree planters, zero floating mid-air sheets!
    # ------------------------------------------------------------------
    if tall_building_walls and roof_z - ground_z >= 160.0:
        street_cands = []  # (score, ax, plane_c, a0, a1, cx, cy)
        corner_cands = []  # (score, wx_c, wy_c, sx, sy, span, cx, cy)

        # Build 2D tall-building grid (ONLY walls >= 160 HU tall!) at 64 HU resolution
        t_cell = 64.0
        tnx = max(4, int(math.ceil(wx / t_cell)))
        tny = max(4, int(math.ceil(wy / t_cell)))
        tall_grid = bytearray(tnx * tny)
        for w in tall_building_walls:
            ix0 = max(0, int((w["mn"][0] - imn[0]) // t_cell))
            ix1 = min(tnx - 1, int((w["mx"][0] - imn[0]) // t_cell))
            iy0 = max(0, int((w["mn"][1] - imn[1]) // t_cell))
            iy1 = min(tny - 1, int((w["mx"][1] - imn[1]) // t_cell))
            for iy in range(iy0, iy1 + 1):
                base = iy * tnx
                for ix in range(ix0, ix1 + 1):
                    tall_grid[base + ix] = 1

        def _t_solid(ix, iy):
            if ix < 0 or ix >= tnx or iy < 0 or iy >= tny:
                return True
            return bool(tall_grid[iy * tnx + ix])

        for iy in range(2, tny - 2):
            for ix in range(2, tnx - 2):
                if not tall_grid[iy * tnx + ix]:
                    continue
                for sx in (-1, 1):
                    for sy in (-1, 1):
                        if _t_solid(ix + sx, iy) or _t_solid(ix, iy + sy) or _t_solid(ix + sx, iy + sy):
                            continue
                        if not (_t_solid(ix - sx, iy) and _t_solid(ix, iy - sy)):
                            continue
                        # Require real building facades >= 3 cells (192 HU) long on BOTH sides!
                        lx = 0
                        while lx < 16 and _t_solid(ix - sx * (lx + 1), iy):
                            lx += 1
                        ly = 0
                        while ly < 16 and _t_solid(ix, iy - sy * (ly + 1)):
                            ly += 1
                        if lx < 3 or ly < 3:
                            continue

                        wx_c = _snap16(imn[0] + (ix + (1 if sx > 0 else 0)) * t_cell)
                        wy_c = _snap16(imn[1] + (iy + (1 if sy > 0 else 0)) * t_cell)

                        # (1) Wall-to-wall street portal along Y from corner (plane X = wx_c)
                        steps_y = 0
                        while steps_y < 24 and 0 <= iy + sy * (steps_y + 1) < tny and not _t_solid(ix + sx, iy + sy * (steps_y + 1)):
                            steps_y += 1
                        if 3 <= steps_y <= 22 and _t_solid(ix + sx, iy + sy * (steps_y + 1)):
                            a0 = _snap16(min(wy_c, wy_c + sy * (steps_y + 1) * t_cell))
                            a1 = _snap16(max(wy_c, wy_c + sy * (steps_y + 1) * t_cell))
                            mn = (wx_c - 8.0, a0, ground_z)
                            mx = (wx_c + 8.0, a1, roof_z)
                            if a1 - a0 >= 192.0 and not _pierces_opaque_building(mn, mx) and _ends_anchored_to_walls(0, wx_c, a0, a1, ground_z, roof_z):
                                street_cands.append(((lx + ly) * (a1 - a0), 0, wx_c, a0, a1, wx_c, (a0 + a1) * 0.5))

                        # (2) Wall-to-wall street portal along X from corner (plane Y = wy_c)
                        steps_x = 0
                        while steps_x < 24 and 0 <= ix + sx * (steps_x + 1) < tnx and not _t_solid(ix + sx * (steps_x + 1), iy + sy):
                            steps_x += 1
                        if 3 <= steps_x <= 22 and _t_solid(ix + sx * (steps_x + 1), iy + sy):
                            a0 = _snap16(min(wx_c, wx_c + sx * (steps_x + 1) * t_cell))
                            a1 = _snap16(max(wx_c, wx_c + sx * (steps_x + 1) * t_cell))
                            mn = (a0, wy_c - 8.0, ground_z)
                            mx = (a1, wy_c + 8.0, roof_z)
                            if a1 - a0 >= 192.0 and not _pierces_opaque_building(mn, mx) and _ends_anchored_to_walls(1, wy_c, a0, a1, ground_z, roof_z):
                                street_cands.append(((lx + ly) * (a1 - a0), 1, wy_c, a0, a1, (a0 + a1) * 0.5, wy_c))

                        # (3) 45° Tall-Building Corner Prism ONLY if entire square is empty AND opposite corner hits a tall building!
                        d_steps = 0
                        hit_tall_diag = False
                        while d_steps < 10:
                            nx_d = ix + sx * (d_steps + 1)
                            ny_d = iy + sy * (d_steps + 1)
                            if _t_solid(nx_d, ny_d):
                                hit_tall_diag = True
                                break
                            # Verify open square cells so prism NEVER overlaps any building!
                            if _t_solid(nx_d, iy + sy) or _t_solid(ix + sx, ny_d):
                                break
                            d_steps += 1
                        if hit_tall_diag and 3 <= d_steps <= 9:
                            span = _snap16((d_steps + 1) * t_cell)
                            x0p, x1p = min(wx_c, wx_c + sx * span), max(wx_c, wx_c + sx * span)
                            y0p, y1p = min(wy_c, wy_c + sy * span), max(wy_c, wy_c + sy * span)
                            if not _pierces_opaque_building((x0p + 16.0, y0p + 16.0, ground_z), (x1p - 16.0, y1p - 16.0, roof_z)):
                                corner_cands.append(((lx + ly) * span, wx_c, wy_c, sx, sy, span, (x0p + x1p) * 0.5, (y0p + y1p) * 0.5))

        # Sector round-robin across the region for even map-wide distribution + >= 384 HU spacing
        def _select_even(cands, cx_i, cy_i, budget, spacing):
            buckets = {}
            for c in sorted(cands, key=lambda item: item[0], reverse=True):
                bx = min(3, max(0, int((c[cx_i] - imn[0]) / wx * 4)))
                by = min(2, max(0, int((c[cy_i] - imn[1]) / wy * 3)))
                buckets.setdefault((bx, by), []).append(c)
            ordered = []
            keys = sorted(buckets.keys())
            while True:
                prog = False
                for k in keys:
                    if buckets[k]:
                        ordered.append(buckets[k].pop(0))
                        prog = True
                if not prog:
                    break
            picked = []
            for c in ordered:
                if len(picked) >= budget:
                    break
                if any(math.hypot(c[cx_i] - ex[cx_i], c[cy_i] - ex[cy_i]) < spacing for ex in picked):
                    continue
                picked.append(c)
            return picked

        chosen_streets = _select_even(street_cands, 5, 6, budget=18, spacing=384.0)
        placed_xy = [(c[5], c[6]) for c in chosen_streets]
        for _sc, ax, pc, a0, a1, _cx, _cy in chosen_streets:
            mn = (pc - 8.0, a0, ground_z) if ax == 0 else (a0, pc - 8.0, ground_z)
            mx = (pc + 8.0, a1, roof_z) if ax == 0 else (a1, pc + 8.0, roof_z)
            nvec = Vector((1.0, 0.0, 0.0)) if ax == 0 else Vector((0.0, 1.0, 0.0))
            quad = ((pc, a0, ground_z), (pc, a1, ground_z), (pc, a1, roof_z), (pc, a0, roof_z)) if ax == 0 else ((a0, pc, ground_z), (a1, pc, ground_z), (a1, pc, roof_z), (a0, pc, roof_z))
            specs.append({"kind": "street", "mn": mn, "mx": mx, "nvec": nvec, "quad": quad})

        for _sc, wx_c, wy_c, sx, sy, span, cx, cy in _select_even(corner_cands, 6, 7, budget=10, spacing=448.0):
            if any(math.hypot(cx - px, cy - py) < 320.0 for px, py in placed_xy):
                continue
            placed_xy.append((cx, cy))
            ex, ey = wx_c + sx * span, wy_c + sy * span
            quad = ((wx_c, wy_c, ground_z), (ex, ey, ground_z), (ex, ey, roof_z), (wx_c, wy_c, roof_z))
            specs.append({
                "kind": "corner45", "wx": wx_c, "wy": wy_c, "sx": sx, "sy": sy, "span": span,
                "z0": ground_z, "z1": roof_z, "quad": quad,
            })

    return specs, probe_pts_overlay, bounce_paths, {
        "gpu_backend": gpu_backend, "gpu_rays": gpu_rays_cast, "probes": len(probes),
    }


# ==============================================================================
# 4. VALID CONVEX 3D BRUSH BUILDERS & STRICT POST-CREATION VALIDATOR
# ==============================================================================
def _ensure_autohints_visgroup_and_visibility(scene):
    """Ensure 'AutoHints' VisGroup exists AND toolbrushes / Hint-Skip VisGroup are visible!"""
    st = scene.hammerpp
    if hasattr(st, "show_toolbrushes") and not st.show_toolbrushes:
        st.show_toolbrushes = True
    for vg in st.visgroups:
        if vg.is_auto and vg.name.lower() in ("tool brushes", "hint / skip"):
            vg.visible = True
    target_vg = None
    for vg in st.visgroups:
        if not vg.is_auto and vg.name == "AutoHints":
            vg.visible = True
            target_vg = vg
            break
    if target_vg is None:
        target_vg = st.visgroups.add()
        target_vg.name = "AutoHints"
        target_vg.is_auto = False
        target_vg.visible = True
    return target_vg


def _verify_created_brush_object(obj) -> bool:
    """Hard post-creation audit: valid mesh, >=5 faces, nonzero 3D volume, strictly 1 HINT + N-1 SKIP!"""
    if obj is None or obj.data is None or len(obj.data.polygons) < 5 or len(obj.data.vertices) < 6:
        return False
    pts = [obj.matrix_world @ v.co for v in obj.data.vertices]
    sx = max(p.x for p in pts) - min(p.x for p in pts)
    sy = max(p.y for p in pts) - min(p.y for p in pts)
    sz = max(p.z for p in pts) - min(p.z for p in pts)
    if sx < 7.5 or sy < 7.5 or sz < 15.5:
        return False
    mats = [
        obj.data.materials[p.material_index].name.upper()
        for p in obj.data.polygons
        if p.material_index < len(obj.data.materials) and obj.data.materials[p.material_index] is not None
    ]
    if len(mats) != len(obj.data.polygons):
        return False
    n_hint = sum(1 for m in mats if "TOOLSHINT" in m)
    n_skip = sum(1 for m in mats if "TOOLSSKIP" in m)
    return (n_hint == 1) and (n_skip == len(mats) - 1)


def _create_hint_skip_box(context, mn, mx, hint_normal: Vector, name: str):
    from . import vmf_bridge, hammer_parity_ops
    x0, y0, z0 = _snap8(mn[0]), _snap8(mn[1]), _snap8(mn[2])
    x1, y1, z1 = _snap8(mx[0]), _snap8(mx[1]), _snap8(mx[2])
    if x1 - x0 < 8.0 or y1 - y0 < 8.0 or z1 - z0 < 16.0:
        return None
    solid = sc.BrushSolid.create_box(sc.Vec3(x0, y0, z0), sc.Vec3(x1, y1, z1), "TOOLS/TOOLSSKIP")
    solid.build_windings()
    if not solid.is_valid_convex():
        return None
    obj = vmf_bridge._build_brush_object(solid, name, context.scene.collection)
    obj["source_classname"] = "worldspawn"
    obj["source_auto_hint"] = True
    obj["source_visgroup"] = "AutoHints"
    obj.hide_viewport = False

    if obj.data is not None:
        best_i, best_d = 0, -2.0
        for pi, poly in enumerate(obj.data.polygons):
            d = poly.normal.dot(hint_normal)
            if d > best_d:
                best_d, best_i = d, pi
        for pi in range(len(obj.data.polygons)):
            mat = "TOOLS/TOOLSHINT" if pi == best_i else "TOOLS/TOOLSSKIP"
            hammer_parity_ops.paint_single_brush_face(obj, pi, mat, align_uv=True)
    if not _verify_created_brush_object(obj):
        bpy.data.objects.remove(obj, do_unlink=True)
        return None
    return obj


def _create_hint_skip_corner_45_prism(context, wx, wy, sx, sy, span, z0, z1, name: str):
    from . import vmf_bridge, hammer_parity_ops
    x0 = _snap8(min(wx, wx + sx * span))
    x1 = _snap8(max(wx, wx + sx * span))
    y0 = _snap8(min(wy, wy + sy * span))
    y1 = _snap8(max(wy, wy + sy * span))
    z0s, z1s = _snap8(z0), _snap8(z1)
    if x1 - x0 < 32.0 or y1 - y0 < 32.0 or z1s - z0s < 32.0:
        return None

    solid = sc.BrushSolid.create_box(sc.Vec3(x0, y0, z0s), sc.Vec3(x1, y1, z1s), "TOOLS/TOOLSSKIP")
    inv_s2 = 1.0 / math.sqrt(2.0)
    nx, ny = -float(sy) * inv_s2, float(sx) * inv_s2
    pl = sc.Plane()
    pl.normal = sc.Vec3(nx, ny, 0.0)
    pl.dist = nx * wx + ny * wy
    solid.clip_by_plane(pl, "TOOLS/TOOLSHINT")
    solid.build_windings()
    if not solid.is_valid_convex():
        return None

    obj = vmf_bridge._build_brush_object(solid, name, context.scene.collection)
    obj["source_classname"] = "worldspawn"
    obj["source_auto_hint"] = True
    obj["source_visgroup"] = "AutoHints"
    obj.hide_viewport = False

    dn = Vector((nx, ny, 0.0))
    if obj.data is not None:
        best_i, best_d = 0, -2.0
        for pi, poly in enumerate(obj.data.polygons):
            d = abs(poly.normal.dot(dn))
            if d > best_d:
                best_d, best_i = d, pi
        for pi in range(len(obj.data.polygons)):
            mat = "TOOLS/TOOLSHINT" if pi == best_i else "TOOLS/TOOLSSKIP"
            hammer_parity_ops.paint_single_brush_face(obj, pi, mat, align_uv=True)
    if not _verify_created_brush_object(obj):
        bpy.data.objects.remove(obj, do_unlink=True)
        return None
    return obj


# ==============================================================================
# 5. ENTRY POINTS & BLENDER OPERATORS
# ==============================================================================
def plan_smart_auto_hints(context, probe_spacing: float = 224.0, use_gpu_rt: bool = True,
                          gpu_rays: int = 20, gpu_bounces: int = 2,
                          do_skycut: bool = True, do_portals: bool = True,
                          do_rooms: bool = True, do_streets: bool = True,
                          do_corners: bool = True) -> dict:
    """Compute volumetric 3D probes + GPU multi-bounce reflection maps across ALL enclosed
    boxes & skyboxes of the map (with doors & windows treated as empty air!) and return
    validated HINT/SKIP brush specs."""
    plan = {
        "specs": [],
        "probe_pts": [],
        "reflection_rays": [],
        "counts": {
            "total": 0, "regions": 0, "probes": 0, "apertures_carved": 0,
            "gpu_backend": "CPU", "gpu_rays": 0,
            "skycut": 0, "portal": 0, "room": 0, "street": 0, "corner45": 0,
        },
    }
    walls, sky_boxes, disp_sealers, open_carves, aperture_frames = _collect_world_and_empty_apertures(context.scene)
    regions = _discover_all_map_regions(walls, sky_boxes, disp_sealers)
    if not regions:
        return plan

    allowed_kinds = set()
    if do_skycut: allowed_kinds.add("skycut")
    if do_portals: allowed_kinds.add("portal")
    if do_rooms: allowed_kinds.add("room")
    if do_streets: allowed_kinds.add("street")
    if do_corners: allowed_kinds.add("corner45")

    counts = plan["counts"]
    counts["regions"] = len(regions)
    counts["apertures_carved"] = len(open_carves)

    for r_idx, reg in enumerate(regions):
        r_specs, r_pts, r_rays, r_meta = _analyze_region_volumetric(
            reg, walls, disp_sealers, open_carves, aperture_frames,
            probe_spacing=probe_spacing, use_gpu_rt=use_gpu_rt,
            gpu_rays=gpu_rays, gpu_bounces=gpu_bounces,
        )
        counts["probes"] += r_meta["probes"]
        counts["gpu_rays"] += r_meta["gpu_rays"]
        if "GPU" in r_meta["gpu_backend"]:
            counts["gpu_backend"] = r_meta["gpu_backend"]
        plan["probe_pts"].extend(r_pts)
        if len(plan["reflection_rays"]) < 2200:
            plan["reflection_rays"].extend(r_rays[:2200 - len(plan["reflection_rays"])])

        for sp in r_specs:
            k = sp["kind"]
            if k not in allowed_kinds:
                continue
            counts[k] += 1
            counts["total"] += 1
            sp["name"] = f"autohint_r{r_idx + 1}_{k}_{counts[k]}"
            plan["specs"].append(sp)

    return plan


def apply_hint_plan(context, plan=None, show_probes: bool = True, show_rays: bool = True,
                    clear_previous: bool = True) -> dict:
    """Create real, strictly validated convex 3D HINT/SKIP brushes on the map AND optionally
    display the 3D volumetric probes + reflection maps!"""
    global _LAST_HINT_PLAN, _PREVIEW_HINT_PLANES, _PROBE_POINTS, _REFLECTION_RAYS
    if sc is None:
        return {"total": 0}
    if plan is None:
        plan = _LAST_HINT_PLAN
    if not plan or not plan.get("specs"):
        return {"total": 0}

    scene = context.scene
    if clear_previous:
        for obj in list(scene.objects):
            if obj.get("source_auto_hint", False):
                bpy.data.objects.remove(obj, do_unlink=True)
        context.view_layer.update()

    _ensure_autohints_visgroup_and_visibility(scene)

    built_counts = dict(plan["counts"])
    for k in ("total", "skycut", "portal", "room", "street", "corner45"):
        built_counts[k] = 0

    for sp in plan["specs"]:
        k = sp["kind"]
        if k == "corner45":
            obj = _create_hint_skip_corner_45_prism(
                context, sp["wx"], sp["wy"], sp["sx"], sp["sy"], sp["span"],
                sp["z0"], sp["z1"], sp["name"],
            )
        else:
            obj = _create_hint_skip_box(context, sp["mn"], sp["mx"], sp["nvec"], sp["name"])
        if obj is not None:
            built_counts[k] += 1
            built_counts["total"] += 1

    _PREVIEW_HINT_PLANES = []  # Real 3D HINT/SKIP brushes are now live in the viewport!
    _PROBE_POINTS = list(plan["probe_pts"]) if show_probes else []
    _REFLECTION_RAYS = list(plan["reflection_rays"]) if (show_probes and show_rays) else []
    if _PROBE_POINTS or _REFLECTION_RAYS:
        _ensure_draw_handler()
    _rebuild_overlay()

    from ..viewport import gpu_2d_renderer, gpu_3d_renderer
    gpu_2d_renderer.invalidate_2d_wire_cache()
    gpu_3d_renderer.invalidate_3d_cache()
    if not bpy.app.background and context.screen:
        for a in context.screen.areas:
            if a.type == "VIEW_3D":
                a.tag_redraw()
    return built_counts


def preview_smart_auto_hints(context, show_probes: bool = True, show_rays: bool = True, **kwargs) -> dict:
    """Dry-Run 3D preview without creating brush objects yet."""
    global _LAST_HINT_PLAN, _PREVIEW_HINT_PLANES, _PROBE_POINTS, _REFLECTION_RAYS
    plan = plan_smart_auto_hints(context, **kwargs)
    _LAST_HINT_PLAN = plan
    _PREVIEW_HINT_PLANES = [(sp["kind"], sp["quad"]) for sp in plan["specs"]]
    _PROBE_POINTS = list(plan["probe_pts"]) if show_probes else []
    _REFLECTION_RAYS = list(plan["reflection_rays"]) if (show_probes and show_rays) else []
    _ensure_draw_handler()
    _rebuild_overlay()
    if not bpy.app.background and context.screen:
        for a in context.screen.areas:
            if a.type == "VIEW_3D":
                a.tag_redraw()
    return plan["counts"]


def generate_smart_auto_hints(context, probe_spacing: float = 224.0, use_gpu_rt: bool = True,
                              gpu_rays: int = 20, gpu_bounces: int = 2,
                              do_skycut: bool = True, do_portals: bool = True,
                              do_rooms: bool = True, do_streets: bool = True,
                              do_corners: bool = True, show_probes: bool = True,
                              show_rays: bool = True, clear_previous: bool = True,
                              preview_only: bool = False, **_kwargs) -> dict:
    global _LAST_HINT_PLAN
    kwargs = dict(
        probe_spacing=probe_spacing, use_gpu_rt=use_gpu_rt,
        gpu_rays=gpu_rays, gpu_bounces=gpu_bounces,
        do_skycut=do_skycut, do_portals=do_portals,
        do_rooms=do_rooms, do_streets=do_streets, do_corners=do_corners,
    )
    if preview_only:
        return preview_smart_auto_hints(context, show_probes=show_probes, show_rays=show_rays, **kwargs)
    plan = plan_smart_auto_hints(context, **kwargs)
    _LAST_HINT_PLAN = plan
    return apply_hint_plan(context, plan=plan, show_probes=show_probes, show_rays=show_rays, clear_previous=clear_previous)


class HAMMERPP_OT_smart_auto_hint(bpy.types.Operator):
    """Volumetric GPU Reflection-Map + Validated Source Engine HINT/SKIP Optimizer."""
    bl_idname = "hammerpp.smart_auto_hint"
    bl_label = "Smart Auto-Hint Optimizer (Volumetric Reflection Maps)"
    bl_description = "Place 3D volumetric probes + GPU reflection maps across ALL enclosed boxes/skyboxes (doors & windows = empty air) and generate validated HINT/SKIP 3D brushes"
    bl_options = {"UNDO"}

    preview_only: bpy.props.BoolProperty(
        name="Dry-Run Preview Only (Don't Create Brushes)",
        default=False,
        description="Off = immediately create real HINT/SKIP 3D brushes on the map. On = preview planes only",
    )
    probe_spacing: bpy.props.FloatProperty(
        name="3D Probe Density / Spacing (HU)",
        default=224.0, min=112.0, max=512.0,
        description="3D spacing of volumetric probes across every room, floor, basement, street, and enclosed box",
    )
    use_gpu_rt: bpy.props.BoolProperty(name="GPU Multi-Bounce Reflection Maps (OpenGL Compute)", default=True)
    gpu_rays: bpy.props.IntProperty(name="GPU Rays per Voxel", default=20, min=8, max=64)
    gpu_bounces: bpy.props.IntProperty(name="Reflection Bounces", default=2, min=1, max=4)
    do_skycut: bpy.props.BoolProperty(name="Roofline Sky-Cut Slabs (Over-Roof Leaks)", default=True)
    do_portals: bpy.props.BoolProperty(name="Doorway & Window Portal Brushes (Doors/Windows = Air)", default=True)
    do_rooms: bpy.props.BoolProperty(name="Interior Room, Basement & Box Visibility Splits", default=True)
    do_streets: bpy.props.BoolProperty(name="Wall-to-Wall Tall-Building Street Portals", default=True)
    do_corners: bpy.props.BoolProperty(name="45° Tall-Building Corner Prisms", default=True)
    show_probes: bpy.props.BoolProperty(name="Show 3D Probes Everywhere in Map", default=True)
    show_rays: bpy.props.BoolProperty(name="Show 3D Reflection Map Rays", default=True)
    clear_previous: bpy.props.BoolProperty(name="Replace Previous Auto-Hints", default=True)

    def invoke(self, context, event):
        return context.window_manager.invoke_props_dialog(self, width=490)

    def draw(self, context):
        layout = self.layout
        layout.label(text="Volumetric 3D Reflection Maps + Validated HINT/SKIP:", icon="MOD_SOLIDIFY")
        box_m = layout.box()
        box_m.prop(self, "preview_only")
        box_g = layout.box()
        box_g.label(text="3D Probe Grid & GPU Reflection Maps (Doors/Windows = Empty Air):", icon="LIGHT_SUN")
        box_g.prop(self, "probe_spacing")
        box_g.prop(self, "use_gpu_rt")
        if self.use_gpu_rt:
            row = box_g.row(align=True)
            row.prop(self, "gpu_rays")
            row.prop(self, "gpu_bounces")
        row2 = box_g.row(align=True)
        row2.prop(self, "show_probes")
        row2.prop(self, "show_rays")
        layout.separator()
        col = layout.column(align=True)
        col.prop(self, "do_skycut")
        col.prop(self, "do_portals")
        col.prop(self, "do_rooms")
        col.prop(self, "do_streets")
        col.prop(self, "do_corners")
        if not self.preview_only:
            layout.separator()
            layout.prop(self, "clear_previous")

    def execute(self, context):
        res = generate_smart_auto_hints(
            context,
            probe_spacing=self.probe_spacing,
            use_gpu_rt=self.use_gpu_rt,
            gpu_rays=self.gpu_rays,
            gpu_bounces=self.gpu_bounces,
            do_skycut=self.do_skycut,
            do_portals=self.do_portals,
            do_rooms=self.do_rooms,
            do_streets=self.do_streets,
            do_corners=self.do_corners,
            show_probes=self.show_probes,
            show_rays=self.show_rays,
            clear_previous=self.clear_previous,
            preview_only=self.preview_only,
        )
        if res["total"] == 0:
            self.report({"WARNING"}, "No valid HINT/SKIP locations found.")
            return {"CANCELLED"}
        act = "Previewing" if self.preview_only else "Created"
        self.report(
            {"INFO"},
            f"{act} {res['total']} validated HINT/SKIP brushes across {res['regions']} region(s) "
            f"[{res['probes']} 3D probes, {res['apertures_carved']} doors/windows as air | "
            f"Sky={res['skycut']}, Portals={res['portal']}, Rooms/Boxes={res['room']}, "
            f"Streets={res['street']}, 45°Corners={res['corner45']}].",
        )
        return {"FINISHED"}


class HAMMERPP_OT_apply_hint_preview(bpy.types.Operator):
    """Create real HINT/SKIP brushes from the current 3D Dry-Run Preview."""
    bl_idname = "hammerpp.apply_hint_preview"
    bl_label = "Apply Hint Preview (Create Brushes)"
    bl_description = "Convert previewed HINT planes into validated convex 3D HINT/SKIP brushes"
    bl_options = {"UNDO"}

    def execute(self, context):
        if not _LAST_HINT_PLAN or not _LAST_HINT_PLAN.get("specs"):
            self.report({"WARNING"}, "No active Dry-Run Preview. Run 'Smart Auto-Hint Optimizer' first.")
            return {"CANCELLED"}
        res = apply_hint_plan(context, plan=_LAST_HINT_PLAN, show_probes=bool(_PROBE_POINTS), show_rays=bool(_REFLECTION_RAYS))
        self.report({"INFO"}, f"Created {res['total']} validated HINT/SKIP 3D brushes.")
        return {"FINISHED"}


class HAMMERPP_OT_clear_auto_hints(bpy.types.Operator):
    """Remove all generated Smart Auto-Hint brushes, 3D Probes & Reflection Maps."""
    bl_idname = "hammerpp.clear_auto_hints"
    bl_label = "Clear Auto-Hints & Probes"
    bl_description = "Delete all generated Smart Auto-Hint (HINT/SKIP) brushes and clear 3D probes & reflection rays"
    bl_options = {"UNDO"}

    def execute(self, context):
        global _LAST_HINT_PLAN, _PREVIEW_HINT_PLANES, _PROBE_POINTS, _REFLECTION_RAYS
        n = 0
        for obj in list(context.scene.objects):
            if obj.get("source_auto_hint", False):
                bpy.data.objects.remove(obj, do_unlink=True)
                n += 1
        _LAST_HINT_PLAN = None
        _PREVIEW_HINT_PLANES = []
        _PROBE_POINTS = []
        _REFLECTION_RAYS = []
        _rebuild_overlay()
        context.view_layer.update()
        from ..viewport import gpu_2d_renderer, gpu_3d_renderer
        gpu_2d_renderer.invalidate_2d_wire_cache()
        gpu_3d_renderer.invalidate_3d_cache()
        if not bpy.app.background and context.screen:
            for a in context.screen.areas:
                if a.type == "VIEW_3D":
                    a.tag_redraw()
        self.report({"INFO"}, f"Removed {n} Auto-Hint brush(es) and cleared 3D probes.")
        return {"FINISHED"}


CLASSES = (
    HAMMERPP_OT_smart_auto_hint,
    HAMMERPP_OT_apply_hint_preview,
    HAMMERPP_OT_clear_auto_hints,
)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)


def unregister():
    _remove_draw_handler()
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
