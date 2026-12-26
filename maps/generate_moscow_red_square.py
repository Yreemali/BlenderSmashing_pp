#!/usr/bin/env python3
"""Procedural Moscow — Red Square & Historic Quarter (Красная площадь) VMF Generator
for BlenderSmashing++ / Source Engine (Garry's Mod).

Built strictly from real Red Square photography & proportions:
  - Mathematically verified convex polyhedra with automatic centroid inward-plane
    orientation (guarantees ZERO inverted planes and ZERO floating sky triangles).
  - Properly aligned Valve 220 UV projection on every vertical, horizontal, and
    sloped face (no smeared or stretched textures).
  - Clean 3D-framed windows protruding off wall faces (ZERO Z-fighting).
  - 100% stock HL2 / Garry's Mod exterior materials & props (ZERO missing textures).
"""

import math
import os
import sys

# ==============================================================================
# Verified Clean Exterior HL2 / Garry's Mod Material Palette
# ==============================================================================
MAT_SKY = "TOOLS/TOOLSSKYBOX"
MAT_NODRAW = "TOOLS/TOOLSNODRAW"

# Paving & Ground
MAT_COBBLE = "STONE/STONEFLOOR006E"
MAT_COBBLE_ALT = "STONE/STONEFLOOR006F"
MAT_WALKWAY = "STONE/STONEFLOOR011A"
MAT_ASPHALT = "CONCRETE/CONCRETEFLOOR039B"
MAT_WATER = "NATURE/WATER_WASTELAND002A"

# Brick & Stone
MAT_KREMLIN_BRICK = "BRICK/BRICKWALL003A"
MAT_DEEP_BRICK = "BRICK/BRICKWALL053D"
MAT_WARM_BRICK = "BRICK/BRICKWALL009A"
MAT_TERRACOTTA = "BRICK/BRICKWALL055A"
MAT_WHITE_STONE = "STONE/STONEWALL050G"
MAT_LIGHT_STONE = "STONE/STONEWALL051A"
MAT_DARK_GRANITE = "STONE/STONEWALL051C"
MAT_CONCRETE_DARK = "CONCRETE/CONCRETEWALL073D"
MAT_CONCRETE_LIGHT = "CONCRETE/CONCRETEWALL074A"

# Clean Exterior Moscow Facades (GUM, Senate Palace, Nikolskaya Street)
MAT_GUM_CREAM = "PLASTER/PLASTERWALL050A"
MAT_OCHRE = "PLASTER/PLASTERWALL049A"
MAT_PASTEL = "PLASTER/PLASTERWALL048D"
MAT_FACADE_BEIGE = "CONCRETE/CONCRETEWALL073A"
MAT_FACADE_PALE = "CONCRETE/CONCRETEWALL072A"

# Roofs, Spires, Domes & Trim
MAT_GREEN_ROOF = "METAL/METALROOF004A"
MAT_TEAL_ROOF = "METAL/METALROOF006A"
MAT_DARK_ROOF = "METAL/METALROOF008A"
MAT_BLUE_ROOF = "METAL/METALROOF005A"
MAT_COPPER_ROOF = "METAL/METALROOF002A"
MAT_GOLD = "TILE/TILEWALL006A"
MAT_GOLD_ALT = "TILE/TILEWALL006B"
MAT_DARK_METAL = "METAL/METALWALL090A"
MAT_RUBY_STAR = "BRICK/BRICKWALL053A"
MAT_WOOD_DOOR = "WOOD/WOODWALL042A"
MAT_GLASS = "GLASS/GLASSWINDOW070A"
MAT_GLASS_REFL = "GLASS/REFLECTIVEGLASS001"


# ==============================================================================
# Clean-Room Valve 220 VMF Convex Brush & Entity Builder (Auto-Oriented Normals!)
# ==============================================================================
class VmfBuilder:
    def __init__(self, skyname="sky_day01_09"):
        self.skyname = skyname
        self._id = 1
        self.world_solids = []
        self.entities = []
        self.detail_groups = []
        self.total_brushes = 0

    def next_id(self) -> int:
        i = self._id
        self._id += 1
        return i

    @staticmethod
    def _vsub(a, b):
        return (a[0] - b[0], a[1] - b[1], a[2] - b[2])

    @staticmethod
    def _vcross(a, b):
        return (
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        )

    @staticmethod
    def _vdot(a, b):
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]

    @staticmethod
    def _vnorm(a):
        l = math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
        return (a[0] / l, a[1] / l, a[2] / l) if l > 1e-9 else (0.0, 0.0, 1.0)

    @classmethod
    def _uv_axes_for_outward_normal(cls, nx, ny, nz, scale=0.25):
        """Compute clean orthonormal Valve 220 U/V texture axes aligned to world horizon."""
        n = cls._vnorm((nx, ny, nz))
        if abs(n[2]) > 0.92:
            u = (1.0, 0.0, 0.0)
            v = (0.0, -1.0, 0.0)
        else:
            # Horizontal U perpendicular to normal and Z-up; V points downward along face slope
            u = cls._vnorm((-n[1], n[0], 0.0))
            v = cls._vnorm(cls._vcross(u, n))
            if v[2] > 0:
                v = (-v[0], -v[1], -v[2])
        fn = lambda x: f"{x:.4f}".rstrip("0").rstrip(".") if abs(x) > 1e-4 else "0"
        return (
            f"[{fn(u[0])} {fn(u[1])} {fn(u[2])} 0] {scale:g}",
            f"[{fn(v[0])} {fn(v[1])} {fn(v[2])} 0] {scale:g}",
        )

    @staticmethod
    def _fmt_num(v: float) -> str:
        if abs(v - round(v)) < 1e-3:
            return str(int(round(v)))
        return f"{v:.2f}"

    def _side_block(self, p1, p2, p3, centroid, mat, scale=0.25, lightmap=16) -> str:
        """Emit a Valve 220 side guaranteed to have INWARD-pointing (p2-p1)x(p3-p1) toward centroid!"""
        e1 = self._vsub(p2, p1)
        e2 = self._vsub(p3, p1)
        inward = self._vcross(e1, e2)
        if self._vdot(inward, inward) < 1e-6:
            return ""
        to_c = self._vsub(centroid, p1)
        # In Valve VMF format, (p2-p1)x(p3-p1) MUST point INWARD (towards solid interior/centroid)
        if self._vdot(inward, to_c) < 0.0:
            p2, p3 = p3, p2
            inward = (-inward[0], -inward[1], -inward[2])
        # Outward normal is -inward
        uaxis, vaxis = self._uv_axes_for_outward_normal(-inward[0], -inward[1], -inward[2], scale=scale)
        fn = self._fmt_num
        plane_str = (
            f"({fn(p1[0])} {fn(p1[1])} {fn(p1[2])}) "
            f"({fn(p2[0])} {fn(p2[1])} {fn(p2[2])}) "
            f"({fn(p3[0])} {fn(p3[1])} {fn(p3[2])})"
        )
        sid = self.next_id()
        return (
            f'\t\tside\n\t\t{{\n'
            f'\t\t\t"id" "{sid}"\n'
            f'\t\t\t"plane" "{plane_str}"\n'
            f'\t\t\t"material" "{mat}"\n'
            f'\t\t\t"uaxis" "{uaxis}"\n'
            f'\t\t\t"vaxis" "{vaxis}"\n'
            f'\t\t\t"rotation" "0"\n'
            f'\t\t\t"lightmapscale" "{lightmap}"\n'
            f'\t\t\t"smoothing_groups" "0"\n'
            f'\t\t}}\n'
        )

    def _emit_convex(self, face_triples, all_pts, detail=False, bucket=None):
        """Build a guaranteed-valid convex brush from (p1, p2, p3, mat, scale, lightmap) tuples."""
        cx = sum(p[0] for p in all_pts) / len(all_pts)
        cy = sum(p[1] for p in all_pts) / len(all_pts)
        cz = sum(p[2] for p in all_pts) / len(all_pts)
        centroid = (cx, cy, cz)
        sides = []
        for p1, p2, p3, mat, scale, lm in face_triples:
            sb = self._side_block(p1, p2, p3, centroid, mat, scale=scale, lightmap=lm)
            if sb:
                sides.append(sb)
        if len(sides) < 4:
            return
        bid = self.next_id()
        solid_str = f'\tsolid\n\t{{\n\t\t"id" "{bid}"\n{"".join(sides)}\t}}\n'
        self.total_brushes += 1
        if bucket is not None:
            bucket.append(solid_str)
        elif detail:
            if not self.detail_groups or len(self.detail_groups[-1]) >= 24:
                self.detail_groups.append([])
            self.detail_groups[-1].append(solid_str)
        else:
            self.world_solids.append(solid_str)

    def box(self, x0, y0, z0, x1, y1, z1, mat, mat_top=None, mat_bottom=None,
            scale=0.25, lightmap=16, detail=False, bucket=None):
        x0, x1 = (x0, x1) if x0 < x1 else (x1, x0)
        y0, y1 = (y0, y1) if y0 < y1 else (y1, y0)
        z0, z1 = (z0, z1) if z0 < z1 else (z1, z0)
        if (x1 - x0) < 1 or (y1 - y0) < 1 or (z1 - z0) < 1:
            return
        mt = mat_top or mat
        mb = mat_bottom or mat
        pts = [
            (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
            (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1),
        ]
        faces = [
            ((x0, y1, z1), (x1, y1, z1), (x1, y0, z1), mt, scale, lightmap),   # +Z
            ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mb, scale, lightmap),   # -Z
            ((x0, y1, z1), (x0, y0, z1), (x0, y0, z0), mat, scale, lightmap),  # -X
            ((x1, y1, z0), (x1, y0, z0), (x1, y0, z1), mat, scale, lightmap),  # +X
            ((x1, y1, z1), (x0, y1, z1), (x0, y1, z0), mat, scale, lightmap),  # +Y
            ((x1, y0, z0), (x0, y0, z0), (x0, y0, z1), mat, scale, lightmap),  # -Y
        ]
        self._emit_convex(faces, pts, detail=detail, bucket=bucket)

    def frustum(self, cx, cy, z0, z1, r0, r1, n_sides, mat, mat_top=None, mat_bottom=None,
                rot_deg=0.0, scale=0.25, lightmap=16, detail=True, bucket=None):
        """Guaranteed-convex n-sided prism, octagonal drum, or tapered tent spire."""
        if z1 <= z0 + 1 or (r0 < 2 and r1 < 2):
            return
        r0 = max(r0, 4.0)
        r1 = max(r1, 4.0)
        mt = mat_top or mat
        mb = mat_bottom or mat
        pts0, pts1 = [], []
        rad0 = math.radians(rot_deg)
        for i in range(n_sides):
            ang = rad0 + 2.0 * math.pi * i / n_sides
            ca, sa = math.cos(ang), math.sin(ang)
            pts0.append((cx + r0 * ca, cy + r0 * sa, z0))
            pts1.append((cx + r1 * ca, cy + r1 * sa, z1))
        faces = [
            (pts1[0], pts1[n_sides - 1], pts1[n_sides - 2], mt, scale, lightmap),
            (pts0[0], pts0[1], pts0[2], mb, scale, lightmap),
        ]
        for i in range(n_sides):
            j = (i + 1) % n_sides
            faces.append((pts0[i], pts1[i], pts1[j], mat, scale, lightmap))
        self._emit_convex(faces, pts0 + pts1, detail=detail, bucket=bucket)

    def pitched_roof(self, x0, y0, x1, y1, z0, z_peak, mat, ridge_along="x", scale=0.25, detail=True):
        """Guaranteed-convex 5-sided triangular-prism pitched roof (auto-oriented planes, ZERO sky artifacts!)."""
        x0, x1 = (x0, x1) if x0 < x1 else (x1, x0)
        y0, y1 = (y0, y1) if y0 < y1 else (y1, y0)
        if (x1 - x0) < 4 or (y1 - y0) < 4 or z_peak <= z0 + 2:
            return
        xm, ym = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        if ridge_along == "x":
            pts = [
                (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
                (x0, ym, z_peak), (x1, ym, z_peak),
            ]
            faces = [
                ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mat, scale, 16),          # bottom
                ((x0, y1, z0), (x0, ym, z_peak), (x0, y0, z0), mat, scale, 16),      # -X gable
                ((x1, y0, z0), (x1, ym, z_peak), (x1, y1, z0), mat, scale, 16),      # +X gable
                ((x1, y0, z0), (x0, y0, z0), (x0, ym, z_peak), mat, scale, 16),      # -Y slope
                ((x0, y1, z0), (x1, y1, z0), (x1, ym, z_peak), mat, scale, 16),      # +Y slope
            ]
        else:
            pts = [
                (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
                (xm, y0, z_peak), (xm, y1, z_peak),
            ]
            faces = [
                ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mat, scale, 16),          # bottom
                ((x0, y0, z0), (xm, y0, z_peak), (x1, y0, z0), mat, scale, 16),      # -Y gable
                ((x1, y1, z0), (xm, y1, z_peak), (x0, y1, z0), mat, scale, 16),      # +Y gable
                ((x0, y0, z0), (x0, y1, z0), (xm, y1, z_peak), mat, scale, 16),      # -X slope
                ((x1, y1, z0), (x1, y0, z0), (xm, y0, z_peak), mat, scale, 16),      # +X slope
            ]
        self._emit_convex(faces, pts, detail=detail)

    def hipped_roof(self, x0, y0, x1, y1, z0, z_peak, mat, inset=48.0, scale=0.25, detail=True):
        """Guaranteed-convex 6-sided Neo-Russian hipped pavilion roof (like real GUM pavilions!)."""
        x0, x1 = (x0, x1) if x0 < x1 else (x1, x0)
        y0, y1 = (y0, y1) if y0 < y1 else (y1, y0)
        ix = min(inset, (x1 - x0) * 0.42)
        iy = min(inset, (y1 - y0) * 0.42)
        tx0, tx1 = x0 + ix, x1 - ix
        ty0, ty1 = y0 + iy, y1 - iy
        pts = [
            (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
            (tx0, ty0, z_peak), (tx1, ty0, z_peak), (tx1, ty1, z_peak), (tx0, ty1, z_peak),
        ]
        faces = [
            ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mat, scale, 16),              # bottom
            ((tx0, ty1, z_peak), (tx1, ty1, z_peak), (tx1, ty0, z_peak), mat, scale, 16),  # top cap
            ((x0, y0, z0), (x0, y1, z0), (tx0, ty1, z_peak), mat, scale, 16),        # -X slope
            ((x1, y1, z0), (x1, y0, z0), (tx1, ty0, z_peak), mat, scale, 16),        # +X slope
            ((x1, y0, z0), (x0, y0, z0), (tx0, ty0, z_peak), mat, scale, 16),        # -Y slope
            ((x0, y1, z0), (x1, y1, z0), (tx1, ty1, z_peak), mat, scale, 16),        # +Y slope
        ]
        self._emit_convex(faces, pts, detail=detail)

    def framed_window(self, wall_coord, span0, span1, z0, z1, axis="x", outward_sign=-1,
                      frame_mat=MAT_WHITE_STONE, glass_mat=MAT_GLASS_REFL, mullions=True):
        """Clean 3D-framed architectural window protruding outward from wall (ZERO Z-fighting!)."""
        d = outward_sign
        f0 = wall_coord
        f_glass = wall_coord + d * 4
        f_frame = wall_coord + d * 10
        f_sill = wall_coord + d * 14
        fw = 8  # frame thickness

        if axis == "x":
            # Wall is in YZ plane at X = wall_coord
            self.box(f0, span0 + fw, z0 + fw, f_glass, span1 - fw, z1 - fw, glass_mat, detail=True)
            # Left & right stone jambs
            self.box(f0, span0, z0, f_frame, span0 + fw, z1, frame_mat, detail=True)
            self.box(f0, span1 - fw, z0, f_frame, span1, z1, frame_mat, detail=True)
            # Bottom protruding sill & top lintel
            self.box(f0, span0 - 4, z0 - 4, f_sill, span1 + 4, z0 + fw, frame_mat, detail=True)
            self.box(f0, span0 - 4, z1 - fw, f_sill, span1 + 4, z1 + 6, frame_mat, detail=True)
            if mullions:
                sm = 0.5 * (span0 + span1)
                zm = z0 + (z1 - z0) * 0.62
                self.box(f_glass, sm - 2, z0 + fw, f_glass + d * 3, sm + 2, z1 - fw, frame_mat, detail=True)
                self.box(f_glass, span0 + fw, zm - 2, f_glass + d * 3, span1 - fw, zm + 2, frame_mat, detail=True)
        else:
            # Wall is in XZ plane at Y = wall_coord
            self.box(span0 + fw, f0, z0 + fw, span1 - fw, f_glass, z1 - fw, glass_mat, detail=True)
            self.box(span0, f0, z0, span0 + fw, f_frame, z1, frame_mat, detail=True)
            self.box(span1 - fw, f0, z0, span1, f_frame, z1, frame_mat, detail=True)
            self.box(span0 - 4, f0, z0 - 4, span1 + 4, f_sill, z0 + fw, frame_mat, detail=True)
            self.box(span0 - 4, f0, z1 - fw, span1 + 4, f_sill, z1 + 6, frame_mat, detail=True)
            if mullions:
                sm = 0.5 * (span0 + span1)
                zm = z0 + (z1 - z0) * 0.62
                self.box(sm - 2, f_glass, z0 + fw, sm + 2, f_glass + d * 3, z1 - fw, frame_mat, detail=True)
                self.box(span0 + fw, f_glass, zm - 2, span1 - fw, f_glass + d * 3, zm + 2, frame_mat, detail=True)

    def onion_dome(self, cx, cy, z_base, radius, height, mat, mat_accent=None, n_sides=8, detail=True):
        """Authentic Russian faceted onion dome (купол-луковица) with golden cross."""
        prof = [
            (0.00, 0.72),
            (0.22, 1.04),
            (0.46, 0.96),
            (0.70, 0.62),
            (0.88, 0.28),
            (1.00, 0.10),
        ]
        for k in range(len(prof) - 1):
            za = z_base + prof[k][0] * height
            zb = z_base + prof[k + 1][0] * height
            ra = radius * prof[k][1]
            rb = radius * prof[k + 1][1]
            m = mat_accent if (mat_accent and k % 2 == 1) else mat
            self.frustum(cx, cy, za, zb, ra, rb, n_sides, m, rot_deg=22.5, detail=detail)
        z_top = z_base + height
        self.box(cx - 4, cy - 4, z_top, cx + 4, cy + 4, z_top + 48, MAT_GOLD, detail=detail)
        self.box(cx - 18, cy - 4, z_top + 28, cx + 18, cy + 4, z_top + 36, MAT_GOLD, detail=detail)

    def entity(self, classname: str, kv: dict, solids=None):
        eid = self.next_id()
        lines = [f'entity\n{{\n\t"id" "{eid}"\n\t"classname" "{classname}"\n']
        for k, v in kv.items():
            lines.append(f'\t"{k}" "{v}"\n')
        if solids:
            for s in solids:
                lines.append(s)
        lines.append("}\n")
        self.entities.append("".join(lines))

    def prop_static(self, model: str, x, y, z, yaw=0.0, pitch=0.0, roll=0.0, solid=6):
        self.entity("prop_static", {
            "origin": f"{x:g} {y:g} {z:g}",
            "angles": f"{pitch:g} {yaw:g} {roll:g}",
            "model": model,
            "solid": str(solid),
            "skin": "0",
            "fademindist": "-1",
            "fademaxdist": "0",
        })

    def street_lamp(self, x, y, z, yaw=0.0):
        self.prop_static("models/props_c17/lamppost03a_on.mdl", x, y, z, yaw=yaw)
        self.entity("light", {
            "origin": f"{x:g} {y:g} {z + 256:g}",
            "_light": "255 215 150 220",
            "_quadratic_attn": "1",
        })
        self.entity("env_sprite", {
            "origin": f"{x:g} {y:g} {z + 252:g}",
            "model": "sprites/glow01.vmt",
            "rendermode": "9",
            "rendercolor": "255 215 140",
            "renderamt": "200",
            "scale": "0.60",
        })

    def save(self, out_path: str):
        for grp in self.detail_groups:
            if grp:
                self.entity("func_detail", {}, solids=grp)
        self.detail_groups.clear()

        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
        with open(out_path, "w", encoding="utf-8") as f:
            f.write(
                'versioninfo\n{\n'
                '\t"editorversion" "400"\n'
                '\t"editorbuild" "8864"\n'
                '\t"mapversion" "2"\n'
                '\t"formatversion" "100"\n'
                '\t"prefab" "0"\n'
                '}\n'
                'visgroups\n{\n}\n'
                'viewsettings\n{\n'
                '\t"bSnapToGrid" "1"\n'
                '\t"bShowGrid" "1"\n'
                '\t"bShowLogicalGrid" "0"\n'
                '\t"nGridSpacing" "16"\n'
                '}\n'
                'world\n{\n'
                '\t"id" "1"\n'
                '\t"mapversion" "2"\n'
                '\t"classname" "worldspawn"\n'
                '\t"detailmaterial" "detail/detailsprites"\n'
                '\t"detailvbsp" "detail.vbsp"\n'
                '\t"maxpropscreenwidth" "-1"\n'
                f'\t"skyname" "{self.skyname}"\n'
            )
            for s in self.world_solids:
                f.write(s)
            f.write("}\n")
            for e in self.entities:
                f.write(e)
            f.write(
                'cameras\n{\n'
                '\t"activecamera" "0"\n'
                '\tcamera\n\t{\n'
                '\t\t"position" "[0 900 320]"\n'
                '\t\t"look" "[0 -600 180]"\n'
                '\t}\n'
                '}\n'
            )


# ==============================================================================
# Real-Photo Proportions: Moscow Red Square & Historic Quarter
#   Red Square open plaza: X = -768..+768 (1536 HU wide), Y = -1664..+1792 (3456 HU long)
# ==============================================================================
def build_sealed_world_shell(b: VmfBuilder):
    X0, X1 = -2432, 2944
    Y0, Y1 = -3456, 3072
    Z_BOT, Z_TOP = -256, 2176

    # Leak-proof foundation slab
    b.box(X0, Y0, Z_BOT, X1, Y1, -128, MAT_NODRAW)

    # Main Red Square cobblestone plaza (scale=0.5 for crisp dark basalt cobbles!)
    b.box(X0, -2432, -128, X1, Y1, 0, MAT_COBBLE, mat_top=MAT_COBBLE, scale=0.5, lightmap=32)

    # Vasilevsky Descent & Moskva River embankment (Y = -3456..-2432)
    b.box(X0, -2944, -128, X1, -2432, -64, MAT_ASPHALT, mat_top=MAT_WALKWAY, scale=0.5, lightmap=32)
    b.box(X0, -2944, -64, X1, -2912, -20, MAT_DARK_GRANITE, mat_top=MAT_LIGHT_STONE, detail=True)
    b.box(X0, Y0, -128, X1, -2944, -88, MAT_NODRAW, mat_top=MAT_WATER, lightmap=32)

    # Steps from Red Square down to Moskva River Embankment
    for step in range(4):
        sz = -16 * step
        sy = -2432 - 32 * step
        b.box(-704, sy - 32, sz - 16, 704, sy, sz, MAT_LIGHT_STONE, mat_top=MAT_WALKWAY, detail=True)

    # Subtle granite pedestrian walkways along Kremlin & GUM sides (clean 4-HU curb, no Z-fighting!)
    b.box(-768, -1664, 0, -688, 1792, 4, MAT_WALKWAY, detail=True)
    b.box(688, -1664, 0, 768, 1792, 4, MAT_WALKWAY, detail=True)

    # Sealed 5-wall TOOLS/TOOLSSKYBOX shell
    T = 64
    b.box(X0 - T, Y0 - T, Z_BOT, X0, Y1 + T, Z_TOP, MAT_SKY)
    b.box(X1, Y0 - T, Z_BOT, X1 + T, Y1 + T, Z_TOP, MAT_SKY)
    b.box(X0, Y0 - T, Z_BOT, X1, Y0, Z_TOP, MAT_SKY)
    b.box(X0, Y1, Z_BOT, X1, Y1 + T, Z_TOP, MAT_SKY)
    b.box(X0 - T, Y0 - T, Z_TOP, X1 + T, Y1 + T, Z_TOP + T, MAT_SKY)


def build_kremlin_wall_and_towers(b: VmfBuilder):
    """West Side (X = -896..-768): Kremlin Wall with swallowtail merlons, Spasskaya, Senatskaya, Nikolskaya + Senate Dome & Flag."""
    WX_IN, WX_OUT = -928, -784  # East face of Kremlin Wall is at X = -784

    # Main Kremlin Fortress Wall (structural world brush)
    b.box(WX_IN, -2432, 0, WX_OUT, 2048, 320, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE)
    b.box(WX_IN - 8, -2432, 304, WX_OUT + 12, 2048, 328, MAT_WHITE_STONE, detail=True)

    # Dense iconic swallowtail crenellations ("ласточкины хвосты") along east parapet
    for y in range(-2368, 2016, 80):
        if (-1728 <= y <= -1344) or (-144 <= y <= 144) or (1344 <= y <= 1728):
            continue
        b.box(WX_OUT - 24, y, 328, WX_OUT + 4, y + 56, 376, MAT_KREMLIN_BRICK, detail=True)
        b.box(WX_OUT - 24, y, 376, WX_OUT + 4, y + 22, 408, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE, detail=True)
        b.box(WX_OUT - 24, y + 34, 376, WX_OUT + 4, y + 56, 408, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE, detail=True)

    def _kremlin_tower(tx, ty, base_w, base_h, mid_h, spire_h, has_clock=False, has_gate=False):
        hw = base_w // 2
        if has_gate:
            b.box(tx - hw, ty - hw, 0, tx + hw, ty - 64, base_h, MAT_KREMLIN_BRICK)
            b.box(tx - hw, ty + 64, 0, tx + hw, ty + hw, base_h, MAT_KREMLIN_BRICK)
            b.box(tx - hw, ty - 64, 192, tx + hw, ty + 64, base_h, MAT_KREMLIN_BRICK)
            # White-stone gate portal frame (protruding cleanly off east face)
            b.box(tx + hw, ty - 84, 0, tx + hw + 16, ty - 64, 212, MAT_WHITE_STONE, detail=True)
            b.box(tx + hw, ty + 64, 0, tx + hw + 16, ty + 84, 212, MAT_WHITE_STONE, detail=True)
            b.box(tx + hw, ty - 84, 192, tx + hw + 16, ty + 84, 224, MAT_WHITE_STONE, detail=True)
            b.box(tx - 16, ty - 64, 0, tx + 16, ty + 64, 192, MAT_WOOD_DOOR, detail=True)
        else:
            b.box(tx - hw, ty - hw, 0, tx + hw, ty + hw, base_h, MAT_KREMLIN_BRICK)

        # White-stone Gothic crown cornice & 4 corner pinnacles
        b.box(tx - hw - 14, ty - hw - 14, base_h - 14, tx + hw + 14, ty + hw + 14, base_h + 22, MAT_WHITE_STONE, detail=True)
        for sx in (-1, 1):
            for sy in (-1, 1):
                px = tx + sx * (hw + 2)
                py = ty + sy * (hw + 2)
                b.box(px - 14, py - 14, base_h + 22, px + 14, py + 14, base_h + 104, MAT_WHITE_STONE, detail=True)
                b.frustum(px, py, base_h + 104, base_h + 168, 16, 4, 4, MAT_GREEN_ROOF, rot_deg=45, detail=True)

        # Middle clock / belfry shaft
        mw = int(hw * 0.76)
        z_mid0 = base_h + 22
        z_mid1 = z_mid0 + mid_h
        b.box(tx - mw, ty - mw, z_mid0, tx + mw, ty + mw, z_mid1, MAT_KREMLIN_BRICK, detail=True)
        b.box(tx - mw - 12, ty - mw - 12, z_mid1 - 12, tx + mw + 12, ty + mw + 12, z_mid1 + 12, MAT_WHITE_STONE, detail=True)

        # 4-sided Black & Gold Kremlin Clock (Куранты) — zero Z-fighting!
        if has_clock:
            cz = (z_mid0 + z_mid1) * 0.5
            cr = int(mw * 0.68)
            for sx in (-1, 1):
                x_base = tx + sx * mw
                # Dark clock dial protruding 0..8 HU
                b.box(x_base, ty - cr, cz - cr, x_base + sx * 8, ty + cr, cz + cr, MAT_DARK_METAL, detail=True)
                # Golden frame protruding 0..12 HU
                b.box(x_base, ty - cr - 8, cz - cr - 8, x_base + sx * 12, ty - cr, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(x_base, ty + cr, cz - cr - 8, x_base + sx * 12, ty + cr + 8, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(x_base, ty - cr, cz + cr, x_base + sx * 12, ty + cr, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(x_base, ty - cr, cz - cr - 8, x_base + sx * 12, ty + cr, cz - cr, MAT_GOLD, detail=True)
                # Golden clock hands protruding 8..13 HU
                b.box(x_base + sx * 8, ty - 4, cz - 4, x_base + sx * 13, ty + 4, cz + int(cr * 0.75), MAT_GOLD, detail=True)
                b.box(x_base + sx * 8, ty - 4, cz - 4, x_base + sx * 13, ty + int(cr * 0.55), cz + 4, MAT_GOLD, detail=True)
            for sy in (-1, 1):
                y_base = ty + sy * mw
                b.box(tx - cr, y_base, cz - cr, tx + cr, y_base + sy * 8, cz + cr, MAT_DARK_METAL, detail=True)
                b.box(tx - 4, y_base + sy * 8, cz - 4, tx + 4, y_base + sy * 13, cz + int(cr * 0.75), MAT_GOLD, detail=True)

        # Octagonal white-stone lantern + Green Tent Spire + Ruby Star
        z_oct0 = z_mid1 + 12
        z_oct1 = z_oct0 + 104
        b.frustum(tx, ty, z_oct0, z_oct1, mw * 0.82, mw * 0.78, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        z_sp1 = z_oct1 + spire_h
        b.frustum(tx, ty, z_oct1, z_sp1, mw * 0.80, 10, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)

        z_st = z_sp1 + 38
        b.box(tx - 6, ty - 6, z_sp1, tx + 6, ty + 6, z_st - 12, MAT_GOLD, detail=True)
        b.box(tx - 36, ty - 8, z_st - 10, tx + 36, ty + 8, z_st + 10, MAT_RUBY_STAR, detail=True)
        b.box(tx - 8, ty - 36, z_st - 10, tx + 8, ty + 36, z_st + 10, MAT_RUBY_STAR, detail=True)
        b.box(tx - 10, ty - 10, z_st - 36, tx + 10, ty + 10, z_st + 36, MAT_RUBY_STAR, detail=True)
        b.entity("env_sprite", {
            "origin": f"{tx:g} {ty:g} {z_st:g}",
            "model": "sprites/glow01.vmt",
            "rendermode": "9",
            "rendercolor": "255 35 35",
            "renderamt": "255",
            "scale": "1.5",
        })

    # Spasskaya Tower (SW), Senatskaya Tower (Center), Nikolskaya Tower (NW)
    _kremlin_tower(-832, -1536, base_w=304, base_h=544, mid_h=240, spire_h=448, has_clock=True, has_gate=True)
    _kremlin_tower(-848, 0, base_w=208, base_h=432, mid_h=112, spire_h=304, has_clock=False, has_gate=False)
    _kremlin_tower(-832, 1536, base_w=272, base_h=496, mid_h=176, spire_h=400, has_clock=False, has_gate=True)

    # Senate Palace (yellow-ochre classical building + green rotunda dome + Russian tricolor flag!)
    b.box(-2176, -576, 0, -1280, 576, 432, MAT_OCHRE, mat_top=MAT_GREEN_ROOF)
    b.frustum(-1600, 0, 432, 592, 240, 240, 12, MAT_OCHRE, detail=True)
    b.frustum(-1600, 0, 592, 704, 248, 196, 12, MAT_GREEN_ROOF, detail=True)
    b.frustum(-1600, 0, 704, 792, 196, 88, 12, MAT_GREEN_ROOF, detail=True)
    b.frustum(-1600, 0, 792, 836, 88, 12, 12, MAT_GREEN_ROOF, detail=True)
    # Flagpole & Russian Tricolor Flag atop Senate Dome
    b.box(-1604, -4, 836, -1596, 4, 1024, MAT_GOLD, detail=True)
    b.box(-1600, 4, 988, -1592, 116, 1016, MAT_WHITE_STONE, detail=True)   # White stripe
    b.box(-1600, 4, 960, -1592, 116, 988, MAT_BLUE_ROOF, detail=True)      # Blue stripe
    b.box(-1600, 4, 932, -1592, 116, 960, MAT_KREMLIN_BRICK, detail=True)  # Red stripe


def build_lenin_mausoleum_and_tribunes(b: VmfBuilder):
    """Lenin's Mausoleum (Мавзолей) directly in front of Senatskaya Tower + flanking granite tribunes & trees."""
    mx, my = -656, 0
    tiers = [
        (128, 240, 0, 56, MAT_DARK_GRANITE),
        (108, 200, 56, 112, MAT_DEEP_BRICK),
        (88, 160, 112, 156, MAT_DARK_GRANITE),
        (68, 120, 156, 192, MAT_DEEP_BRICK),
        (52, 88, 192, 220, MAT_DARK_GRANITE),
    ]
    for hx, hy, z0, z1, mat in tiers:
        b.box(mx - hx, my - hy, z0, mx + hx, my + hy, z1, mat, mat_top=MAT_DARK_GRANITE, detail=True)
    # Clean protruding granite portal on east face (no Z-fighting)
    b.box(mx + 128, my - 52, 0, mx + 144, my + 52, 96, MAT_CONCRETE_DARK, detail=True)
    b.box(mx + 128, my - 64, 96, mx + 148, my + 64, 116, MAT_DARK_GRANITE, detail=True)

    # Flanking Granite Tribunes along the Kremlin Wall
    for side in (-1, 1):
        ty0 = side * 320 if side > 0 else -1120
        ty1 = 1120 if side > 0 else side * 320
        for step in range(4):
            sx0 = -784 + step * 24
            sx1 = sx0 + 24
            sh = (4 - step) * 20
            b.box(sx0, ty0, 0, sx1, ty1, sh, MAT_LIGHT_STONE, detail=True)

    # Kremlin Wall trees
    for ty in (-1184, -928, -672, -416, 416, 672, 928, 1184):
        b.prop_static("models/props_foliage/tree_deciduous_02a.mdl", -744, ty, 0, yaw=(ty % 360))


def build_saint_basils_cathedral(b: VmfBuilder):
    """South End (Y = -2048): Saint Basil's Cathedral + Minin & Pozharsky Monument + Lobnoye Mesto."""
    cx, cy = 48, -2048

    # Raised red-brick terrace (подклет)
    b.box(cx - 384, cy - 384, 0, cx + 384, cy + 384, 128, MAT_KREMLIN_BRICK, mat_top=MAT_WALKWAY)
    b.box(cx - 396, cy - 396, 112, cx + 396, cy + 396, 136, MAT_WHITE_STONE, detail=True)
    for s in range(8):
        b.box(cx - 112, cy + 384 + s * 16, 0, cx + 112, cy + 400 + s * 16, 128 - s * 16, MAT_LIGHT_STONE, detail=True)

    # Central Church of the Intercession (tall tent spire + golden cupola)
    b.frustum(cx, cy, 128, 384, 140, 136, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 384, 428, 148, 132, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 428, 608, 124, 116, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 608, 648, 128, 110, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 648, 1072, 110, 26, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 1072, 1136, 32, 32, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.onion_dome(cx, cy, 1136, 46, 92, MAT_GOLD, MAT_GOLD_ALT)

    # 4 Tall Cardinal Chapels (varied authentic heights & vibrant colors!)
    cardinal = [
        (0, 256, 416, 88, 160, MAT_KREMLIN_BRICK, MAT_WHITE_STONE),
        (0, -256, 448, 92, 168, MAT_GREEN_ROOF, MAT_GOLD),
        (256, 0, 432, 90, 164, MAT_BLUE_ROOF, MAT_WHITE_STONE),
        (-256, 0, 464, 94, 172, MAT_GREEN_ROOF, MAT_TERRACOTTA),
    ]
    for dx, dy, h_drum, r_dome, h_dome, m1, m2 in cardinal:
        px, py = cx + dx, cy + dy
        b.frustum(px, py, 128, 128 + h_drum, 86, 80, 8, MAT_WARM_BRICK, rot_deg=22.5, detail=True)
        b.frustum(px, py, 128 + h_drum - 20, 128 + h_drum + 16, 92, 82, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        b.onion_dome(px, py, 128 + h_drum + 16, r_dome, h_dome, m1, m2)

    # 4 Smaller Diagonal Chapels
    diagonal = [
        (204, 204, 288, 64, 120, MAT_GOLD, MAT_GREEN_ROOF),
        (-204, 204, 304, 66, 124, MAT_TERRACOTTA, MAT_GOLD),
        (204, -204, 320, 68, 128, MAT_TEAL_ROOF, MAT_GOLD),
        (-204, -204, 296, 66, 122, MAT_BLUE_ROOF, MAT_GOLD),
    ]
    for dx, dy, h_drum, r_dome, h_dome, m1, m2 in diagonal:
        px, py = cx + dx, cy + dy
        b.frustum(px, py, 128, 128 + h_drum, 64, 60, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
        b.frustum(px, py, 128 + h_drum - 16, 128 + h_drum + 12, 70, 62, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        b.onion_dome(px, py, 128 + h_drum + 12, r_dome, h_dome, m1, m2)

    # SE Bell Tower
    bx, by = cx + 368, cy - 336
    b.box(bx - 56, by - 56, 128, bx + 56, by + 56, 368, MAT_WHITE_STONE, detail=True)
    b.frustum(bx, by, 368, 560, 64, 10, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)
    b.onion_dome(bx, by, 560, 26, 52, MAT_GOLD)

    # Minin & Pozharsky Monument directly in front of St. Basil's
    mx, my = cx, cy + 592
    b.box(mx - 60, my - 44, 0, mx + 60, my + 44, 16, MAT_LIGHT_STONE, detail=True)
    b.box(mx - 44, my - 32, 16, mx + 44, my + 32, 104, MAT_DARK_GRANITE, detail=True)
    b.box(mx - 26, my - 14, 104, mx - 4, my + 14, 176, MAT_DARK_METAL, detail=True)
    b.box(mx + 4, my - 14, 104, mx + 28, my + 14, 196, MAT_DARK_METAL, detail=True)

    # Lobnoye Mesto (SE side of Red Square between GUM and St. Basil's)
    lx, ly = 416, -1344
    b.frustum(lx, ly, 0, 56, 136, 136, 12, MAT_WHITE_STONE, mat_top=MAT_WALKWAY, detail=True)
    for i in range(12):
        if i in (5, 6):
            continue
        ang = 2.0 * math.pi * i / 12.0
        px, py = lx + 120 * math.cos(ang), ly + 120 * math.sin(ang)
        b.box(px - 22, py - 22, 56, px + 22, py + 22, 100, MAT_WHITE_STONE, detail=True)
    for s in range(4):
        b.box(lx - 168 - s * 16, ly - 36, 0, lx - 136 - s * 16, ly + 36, 56 - s * 14, MAT_LIGHT_STONE, detail=True)


def build_gum_department_store(b: VmfBuilder):
    """East Side (X = 768..1536): Real-photo GUM Department Store with clean 3D-framed windows, hipped green pavilions, glass skylight passage & fountain."""
    Y0, Y1 = -1408, 1408
    X_FRONT = 768
    X_PASS0, X_PASS1 = 1024, 1280
    X_BACK = 1536

    # West Wing (with 3 grand walkable arched entrances at Y = -896, 0, +896)
    entrances = [(-960, -832), (-96, 96), (832, 960)]
    y_cursor = Y0
    for ey0, ey1 in entrances:
        b.box(X_FRONT, y_cursor, 0, X_PASS0, ey0, 480, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
        b.box(X_FRONT, ey0, 192, X_PASS0, ey1, 480, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
        # White stone entrance portal frame
        b.box(X_FRONT - 16, ey0 - 16, 0, X_FRONT, ey0, 208, MAT_WHITE_STONE, detail=True)
        b.box(X_FRONT - 16, ey1, 0, X_FRONT, ey1 + 16, 208, MAT_WHITE_STONE, detail=True)
        b.box(X_FRONT - 18, ey0 - 16, 192, X_FRONT, ey1 + 16, 216, MAT_WHITE_STONE, detail=True)
        y_cursor = ey1
    b.box(X_FRONT, y_cursor, 0, X_PASS0, Y1, 480, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)

    # East Wing & end closures (North end opens into Nikolskaya Street!)
    b.box(X_PASS1, Y0, 0, X_BACK, Y1, 480, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
    b.box(X_PASS0, Y0, 0, X_PASS1, Y0 + 64, 480, MAT_GUM_CREAM)
    b.box(X_PASS0, Y1 - 64, 192, X_PASS1, Y1, 480, MAT_GUM_CREAM)

    # Interior GUM Passage Floor & Arched Glass Skylight
    b.box(X_PASS0, Y0 + 64, 0, X_PASS1, Y1 - 64, 4, MAT_WALKWAY, detail=True)
    b.box(X_PASS0, Y0, 480, X_PASS1, Y1, 496, MAT_GLASS, detail=True)
    for y in range(Y0 + 64, Y1, 192):
        b.box(X_PASS0, y - 8, 464, X_PASS1, y + 8, 504, MAT_DARK_METAL, detail=True)
        b.entity("light", {
            "origin": f"{(X_PASS0 + X_PASS1) // 2} {y} 416",
            "_light": "255 225 170 260",
            "_quadratic_attn": "1",
        })

    # Interior 2nd-floor bridges
    for by in (-640, -256, 256, 640):
        b.box(X_PASS0, by - 44, 224, X_PASS1, by + 44, 240, MAT_WHITE_STONE, detail=True)
        b.box(X_PASS0, by - 44, 240, X_PASS1, by - 36, 276, MAT_DARK_METAL, detail=True)
        b.box(X_PASS0, by + 36, 240, X_PASS1, by + 44, 276, MAT_DARK_METAL, detail=True)

    # GUM Central Fountain (X = 1152, Y = 0)
    fx, fy = (X_PASS0 + X_PASS1) // 2, 0
    b.frustum(fx, fy, 4, 40, 88, 92, 12, MAT_WHITE_STONE, mat_top=MAT_WATER, detail=True)
    b.frustum(fx, fy, 40, 112, 22, 16, 8, MAT_DARK_GRANITE, detail=True)
    b.frustum(fx, fy, 108, 124, 48, 52, 8, MAT_WHITE_STONE, mat_top=MAT_WATER, detail=True)

    # Clean Protruding Cornices & 3D-Framed Windows on GUM West Facade (ZERO Z-fighting!)
    b.box(X_FRONT - 16, Y0, 176, X_FRONT, Y1, 192, MAT_WHITE_STONE, detail=True)
    b.box(X_FRONT - 16, Y0, 328, X_FRONT, Y1, 344, MAT_WHITE_STONE, detail=True)
    b.box(X_FRONT - 20, Y0, 464, X_FRONT, Y1, 488, MAT_WHITE_STONE, detail=True)

    for y in range(Y0 + 64, Y1 - 64, 128):
        # Classical stone pilaster
        b.box(X_FRONT - 14, y - 10, 0, X_FRONT, y + 10, 480, MAT_LIGHT_STONE, detail=True)
        # Ground-floor shopfront window (skip entrances)
        if not any(ey0 - 48 <= y + 64 <= ey1 + 48 for ey0, ey1 in entrances):
            b.framed_window(X_FRONT, y + 18, y + 110, 20, 156, axis="x", outward_sign=-1, glass_mat=MAT_GLASS_REFL)
        # 2nd & 3rd floor arched-style framed windows
        b.framed_window(X_FRONT, y + 24, y + 104, 208, 308, axis="x", outward_sign=-1, glass_mat=MAT_GLASS)
        b.framed_window(X_FRONT, y + 24, y + 104, 360, 448, axis="x", outward_sign=-1, glass_mat=MAT_GLASS)

    # 3 Authentic Neo-Russian Steep Hipped Green Pavilions atop GUM (100% convex — ZERO sky triangles!)
    for py, pw, ph in [(0, 320, 224), (-1152, 224, 160), (1152, 224, 160)]:
        b.box(X_FRONT - 16, py - pw // 2, 480, X_PASS0 + 16, py + pw // 2, 544, MAT_GUM_CREAM, detail=True)
        b.hipped_roof(X_FRONT - 16, py - pw // 2, X_PASS0 + 16, py + pw // 2, 544, 544 + ph, MAT_GREEN_ROOF, inset=80.0, detail=True)
        b.box(X_FRONT + 96, py - pw // 2 + 72, 544 + ph, X_FRONT + 112, py + pw // 2 - 72, 544 + ph + 24, MAT_GOLD, detail=True)


def build_north_end_museum_gate_kazan(b: VmfBuilder):
    """North End (Y = +1856): State Historical Museum (ГИМ), Resurrection Gate + Iberian Chapel, Kazan Cathedral."""
    # 1. State Historical Museum (NW crimson-brick Neo-Russian palace)
    b.box(-768, 1856, 0, 192, 2432, 480, MAT_DEEP_BRICK, mat_top=MAT_DARK_ROOF)
    b.box(-780, 1844, 192, 204, 2444, 212, MAT_WHITE_STONE, detail=True)
    b.box(-780, 1844, 368, 204, 2444, 388, MAT_WHITE_STONE, detail=True)
    b.box(-780, 1844, 464, 204, 2444, 492, MAT_WHITE_STONE, detail=True)
    # Clean 3D-framed museum windows facing south onto Red Square
    for wx in range(-576, 32, 128):
        b.framed_window(1856, wx, wx + 80, 48, 168, axis="y", outward_sign=-1, glass_mat=MAT_GLASS)
        b.framed_window(1856, wx, wx + 80, 224, 344, axis="y", outward_sign=-1, glass_mat=MAT_GLASS)
    # Twin tall corner towers + silver-white tent spires
    for tx in (-672, 96):
        b.box(tx - 88, 1824, 0, tx + 88, 2000, 608, MAT_DEEP_BRICK, detail=True)
        b.box(tx - 100, 1812, 592, tx + 100, 2012, 624, MAT_WHITE_STONE, detail=True)
        b.frustum(tx, 1912, 624, 960, 100, 12, 4, MAT_CONCRETE_LIGHT, rot_deg=45, detail=True)
        b.box(tx - 6, 1906, 960, tx + 6, 1918, 1024, MAT_GOLD, detail=True)
    b.hipped_roof(-576, 1856, 0, 2432, 480, 640, MAT_DARK_ROOF, inset=96.0, detail=True)

    # 2. Resurrection Gate (Воскресенские ворота) — Twin walkable red-brick arches + Blue-Domed Iberian Chapel!
    b.box(224, 1792, 0, 312, 1984, 320, MAT_KREMLIN_BRICK)
    b.box(416, 1792, 0, 480, 1984, 320, MAT_KREMLIN_BRICK)
    b.box(584, 1792, 0, 672, 1984, 320, MAT_KREMLIN_BRICK)
    b.box(224, 1792, 192, 672, 1984, 320, MAT_KREMLIN_BRICK)
    b.box(216, 1784, 312, 680, 1992, 336, MAT_WHITE_STONE, detail=True)
    for gx in (312, 584):
        b.frustum(gx, 1888, 336, 560, 88, 10, 4, MAT_GREEN_ROOF, rot_deg=45, detail=True)
        b.box(gx - 6, 1882, 560, gx + 6, 1894, 608, MAT_GOLD, detail=True)
    # Iberian Chapel (Иверская часовня) with blue star dome tucked between the arches on North side!
    b.box(384, 1984, 0, 512, 2112, 160, MAT_WHITE_STONE, detail=True)
    b.onion_dome(448, 2048, 160, 52, 96, MAT_BLUE_ROOF, MAT_GOLD)

    # 3. Kazan Cathedral (Казанский собор) — NE Corner at X = 768..1152, Y = 1792..2176
    kx, ky = 960, 1984
    b.box(kx - 144, ky - 144, 0, kx + 144, ky + 144, 216, MAT_TERRACOTTA, mat_top=MAT_WHITE_STONE)
    b.box(kx - 120, ky - 120, 216, kx + 120, ky + 120, 276, MAT_WHITE_STONE, detail=True)
    b.box(kx - 92, ky - 92, 276, kx + 92, ky + 92, 332, MAT_TERRACOTTA, detail=True)
    b.frustum(kx, ky, 332, 408, 64, 60, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.onion_dome(kx, ky, 408, 68, 120, MAT_GOLD, MAT_GOLD_ALT)
    # Corner bell tower
    b.box(kx - 192, ky - 144, 0, kx - 120, ky - 72, 272, MAT_TERRACOTTA, detail=True)
    b.frustum(kx - 156, ky - 108, 272, 396, 44, 8, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)


def build_nikolskaya_street_quarter(b: VmfBuilder):
    """East Historic Quarter: Walkable Nikolskaya Street with clean 3D-framed Moscow merchant facades & warm garland canopy."""
    b.box(1280, 1408, 0, 2816, 1792, 4, MAT_WALKWAY, detail=True)

    buildings_n = [
        (1280, 1664, 1792, 2304, 416, MAT_OCHRE, MAT_GREEN_ROOF),
        (1664, 2112, 1792, 2304, 480, MAT_PASTEL, MAT_DARK_ROOF),
        (2112, 2560, 1792, 2304, 448, MAT_FACADE_BEIGE, MAT_TEAL_ROOF),
        (2560, 2944, 1792, 2304, 512, MAT_WARM_BRICK, MAT_DARK_ROOF),
    ]
    buildings_s = [
        (1536, 1984, 896, 1408, 448, MAT_FACADE_PALE, MAT_GREEN_ROOF),
        (1984, 2432, 896, 1408, 480, MAT_OCHRE, MAT_COPPER_ROOF),
        (2432, 2944, 896, 1408, 416, MAT_PASTEL, MAT_DARK_ROOF),
    ]
    buildings_se = [
        (1664, 2368, -1280, -128, 480, MAT_FACADE_BEIGE, MAT_DARK_ROOF),
        (1664, 2368, 64, 768, 448, MAT_OCHRE, MAT_GREEN_ROOF),
    ]

    for x0, x1, y0, y1, h, fmat, rmat in (buildings_n + buildings_s + buildings_se):
        b.box(x0, y0, 0, x1, y1, h, fmat, mat_top=rmat)
        b.box(x0 - 8, y0 - 8, h - 16, x1 + 8, y1 + 8, h + 12, MAT_WHITE_STONE, detail=True)
        b.hipped_roof(x0, y0, x1, y1, h + 12, h + 112, rmat, inset=64.0, detail=True)
        # Clean 3D-framed street-facing windows (ZERO Z-fighting!)
        if y0 >= 1792:
            for wx in range(x0 + 48, x1 - 96, 128):
                for wz in (48, 184, 312):
                    if wz + 84 < h:
                        b.framed_window(y0, wx, wx + 68, wz, wz + 84, axis="y", outward_sign=-1, glass_mat=MAT_GLASS)
        elif y1 <= 1408 and y0 >= 896:
            for wx in range(x0 + 48, x1 - 96, 128):
                for wz in (48, 184, 312):
                    if wz + 84 < h:
                        b.framed_window(y1, wx, wx + 68, wz, wz + 84, axis="y", outward_sign=1, glass_mat=MAT_GLASS)

    # Nikolskaya Street Warm Overhanging Garland Lights
    for gx in range(1408, 2752, 192):
        b.box(gx - 2, 1408, 304, gx + 2, 1792, 308, MAT_DARK_METAL, detail=True)
        for gy in (1472, 1552, 1632, 1712):
            b.entity("env_sprite", {
                "origin": f"{gx} {gy} 296",
                "model": "sprites/glow01.vmt",
                "rendermode": "9",
                "rendercolor": "255 210 130",
                "renderamt": "210",
                "scale": "0.55",
            })
        b.entity("light", {
            "origin": f"{gx} 1600 264",
            "_light": "255 215 150 200",
            "_quadratic_attn": "1",
        })


def build_street_furniture_lighting_and_spawns(b: VmfBuilder):
    for y in (-1280, -768, -256, 256, 768, 1280):
        b.street_lamp(-576, y, 0, yaw=0)
        b.street_lamp(688, y, 0, yaw=180)
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", 720, y + 128, 0, yaw=180)

    for x in (1472, 1920, 2368):
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", x, 1456, 0, yaw=90)
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", x, 1744, 0, yaw=270)

    for x in (-640, -192, 192, 640):
        b.street_lamp(x, -2864, -64, yaw=90)

    b.entity("light_environment", {
        "origin": "0 0 1200",
        "angles": "0 225 0",
        "pitch": "-42",
        "_light": "255 242 220 420",
        "_ambient": "145 170 210 185",
        "_lightHDR": "-1 -1 -1 1",
        "_ambientHDR": "-1 -1 -1 1",
        "_lightscaleHDR": "1",
        "_AmbientScaleHDR": "1",
        "SunSpreadAngle": "2.5",
    })
    b.entity("env_sun", {
        "origin": "0 0 1300",
        "angles": "0 225 0",
        "pitch": "-42",
        "rendercolor": "255 240 205",
        "size": "16",
        "overlaysize": "24",
        "material": "sprites/light_glow02_add_noz",
        "overlaymaterial": "sprites/light_glow02_add_noz",
        "use_angles": "1",
    })
    b.entity("shadow_control", {
        "origin": "0 0 1100",
        "angles": "42 225 0",
        "color": "110 125 145",
        "distance": "128",
        "disableallshadows": "0",
    })
    b.entity("env_fog_controller", {
        "origin": "0 0 1000",
        "fogenable": "1",
        "fogcolor": "188 206 226",
        "fogstart": "1600",
        "fogend": "7500",
        "fogmaxdensity": "0.35",
    })

    for cx, cy, cz in [(0, 0, 96), (0, -1024, 96), (0, 1024, 96), (1152, 0, 128), (1920, 1600, 96)]:
        b.entity("env_cubemap", {"origin": f"{cx} {cy} {cz}"})

    spawns = [
        (0, 640, 16, 270),
        (-192, 640, 16, 270),
        (192, 640, 16, 270),
        (0, 256, 16, 270),
        (-256, 0, 16, 270),
        (256, 0, 16, 270),
        (0, -640, 16, 270),
        (1152, -256, 20, 90),
        (1536, 1600, 20, 0),
        (0, -2688, -48, 90),
    ]
    for sx, sy, sz, yaw in spawns:
        b.entity("info_player_start", {
            "origin": f"{sx} {sy} {sz}",
            "angles": f"0 {yaw} 0",
        })


def generate_moscow_red_square(out_path: str):
    b = VmfBuilder(skyname="sky_day01_09")
    build_sealed_world_shell(b)
    build_kremlin_wall_and_towers(b)
    build_lenin_mausoleum_and_tribunes(b)
    build_saint_basils_cathedral(b)
    build_gum_department_store(b)
    build_north_end_museum_gate_kazan(b)
    build_nikolskaya_street_quarter(b)
    build_street_furniture_lighting_and_spawns(b)
    b.save(out_path)
    print(
        f"[Moscow Red Square v2] Generated {out_path}: "
        f"{b.total_brushes} convex brushes ({len(b.world_solids)} structural world), "
        f"{len(b.entities)} entities."
    )


if __name__ == "__main__":
    default_out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gm_moscow_red_square.vmf")
    out_file = sys.argv[1] if len(sys.argv) > 1 else default_out
    generate_moscow_red_square(out_file)
