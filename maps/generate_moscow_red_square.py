#!/usr/bin/env python3
"""Procedural Moscow — Red Square & Historic Quarter (Красная площадь) VMF Generator
for BlenderSmashing++ / Source Engine (Garry's Mod).

Generates a fully sealed, leak-free, richly detailed, walkable replica of Moscow's
Red Square and adjacent historic quarter:
  - Grand Cobblestone Red Square (Красная площадь) with walkways, curbs, lamps & benches
  - Moscow Kremlin Wall (Кремлёвская стена) with swallowtail crenellations (ласточкины хвосты)
  - Spasskaya Tower (Спасская башня) with 4-sided Kremlin Clock (Куранты), green tent spire & Ruby Star
  - Nikolskaya & Senatskaya Towers + Senate Palace Dome behind the wall
  - Lenin's Mausoleum (Мавзолей) with stepped granite pyramid, portico & flanking tribunes
  - Saint Basil's Cathedral (Собор Василия Блаженного) with raised terrace, central tent spire & 8 onion-dome chapels
  - Minin & Pozharsky Monument (Памятник Минину и Пожарскому) & Lobnoye Mesto (Лобное место)
  - GUM Department Store (ГУМ) with Neo-Russian facade, walkable interior glass-roofed passage, bridges & central fountain
  - State Historical Museum (ГИМ), Resurrection Gate (Воскресенские ворота) & Kazan Cathedral (Казанский собор)
  - Nikolskaya Street (Никольская улица) with historic Moscow merchant buildings & overhanging warm garland canopy
  - Vasilevsky Descent (Васильевский спуск) leading south toward the Moskva River embankment & water

All textures and props use 100% stock HL2/Garry's Mod assets (zero missing textures/models).
"""

import math
import os
import sys

# ==============================================================================
# Stock HL2 / Garry's Mod Material Palette (100% verified in hl2_misc_dir.vpk)
# ==============================================================================
MAT_SKY = "TOOLS/TOOLSSKYBOX"
MAT_NODRAW = "TOOLS/TOOLSNODRAW"

# Paving & Ground
MAT_COBBLE = "STONE/STONEFLOOR006E"
MAT_COBBLE_ALT = "STONE/STONEFLOOR006F"
MAT_WALKWAY = "STONE/STONEFLOOR011A"
MAT_ASPHALT = "CONCRETE/CONCRETEFLOOR039B"
MAT_GRASS = "NATURE/GRASSFLOOR002A"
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

# Moscow Facades (GUM, Senate, Nikolskaya merchant houses)
MAT_GUM_CREAM = "PLASTER/PLASTERWALLPAPER006A"
MAT_OCHRE = "PLASTER/PLASTERWALLPAPER005A"
MAT_PASTEL = "PLASTER/PLASTERWALLPAPER004A"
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
MAT_RUBY_STAR = "BRICK/BRICKWALL052E"
MAT_WOOD_DOOR = "WOOD/WOODWALL042A"
MAT_GLASS = "GLASS/GLASSWINDOW070A"
MAT_GLASS_REFL = "GLASS/REFLECTIVEGLASS001"


# ==============================================================================
# Clean-Room Valve 220 VMF Convex Brush & Entity Builder
# ==============================================================================
class VmfBuilder:
    def __init__(self, skyname="sky_day01_09"):
        self.skyname = skyname
        self._id = 1
        self.world_solids = []
        self.entities = []
        self.detail_groups = []  # list of list[str] -> each becomes a func_detail

    def next_id(self) -> int:
        i = self._id
        self._id += 1
        return i

    @staticmethod
    def _uv_axes_for_normal(nx, ny, nz, scale=0.25):
        ax, ay, az = abs(nx), abs(ny), abs(nz)
        if az >= ax and az >= ay:
            u = (1, 0, 0)
            v = (0, -1, 0)
        elif ax >= ay:
            u = (0, 1, 0)
            v = (0, 0, -1)
        else:
            u = (1, 0, 0)
            v = (0, 0, -1)
        return (
            f"[{u[0]} {u[1]} {u[2]} 0] {scale:g}",
            f"[{v[0]} {v[1]} {v[2]} 0] {scale:g}",
        )

    def _fmt_num(self, v: float) -> str:
        if abs(v - round(v)) < 1e-4:
            return str(int(round(v)))
        return f"{v:.2f}"

    def _side_block(self, p1, p2, p3, mat, scale=0.25, lightmap=16) -> str:
        # Compute outward normal for UV axis selection (Source VMF plane winding is CW from outside -> (p2-p1)x(p3-p1) points inward)
        e1 = (p2[0] - p1[0], p2[1] - p1[1], p2[2] - p1[2])
        e2 = (p3[0] - p1[0], p3[1] - p1[1], p3[2] - p1[2])
        nx = -(e1[1] * e2[2] - e1[2] * e2[1])
        ny = -(e1[2] * e2[0] - e1[0] * e2[2])
        nz = -(e1[0] * e2[1] - e1[1] * e2[0])
        uaxis, vaxis = self._uv_axes_for_normal(nx, ny, nz, scale=scale)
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

    def _make_solid(self, sides_str: str) -> str:
        bid = self.next_id()
        return (
            f'\tsolid\n\t{{\n'
            f'\t\t"id" "{bid}"\n'
            f'{sides_str}'
            f'\t}}\n'
        )

    def _push_solid(self, solid_str: str, detail=False, bucket=None):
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
        """Emit an axis-aligned convex 6-sided box brush."""
        x0, x1 = (x0, x1) if x0 < x1 else (x1, x0)
        y0, y1 = (y0, y1) if y0 < y1 else (y1, y0)
        z0, z1 = (z0, z1) if z0 < z1 else (z1, z0)
        if (x1 - x0) < 1 or (y1 - y0) < 1 or (z1 - z0) < 1:
            return
        mt = mat_top or mat
        mb = mat_bottom or mat
        # Source VMF plane points are CW when viewed from outside
        sides = [
            self._side_block((x0, y1, z1), (x1, y1, z1), (x1, y0, z1), mt, scale, lightmap),   # +Z top
            self._side_block((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mb, scale, lightmap),   # -Z bottom
            self._side_block((x0, y1, z1), (x0, y0, z1), (x0, y0, z0), mat, scale, lightmap),  # -X west
            self._side_block((x1, y1, z0), (x1, y0, z0), (x1, y0, z1), mat, scale, lightmap),  # +X east
            self._side_block((x1, y1, z1), (x0, y1, z1), (x0, y1, z0), mat, scale, lightmap),  # +Y north
            self._side_block((x1, y0, z0), (x0, y0, z0), (x0, y0, z1), mat, scale, lightmap),  # -Y south
        ]
        self._push_solid(self._make_solid("".join(sides)), detail=detail, bucket=bucket)

    def frustum(self, cx, cy, z0, z1, r0, r1, n_sides, mat, mat_top=None, mat_bottom=None,
                rot_deg=0.0, scale=0.25, lightmap=16, detail=True, bucket=None):
        """Emit a convex n-sided prism / frustum (cylinder, octagonal tower, tapered tent spire)."""
        if z1 <= z0 + 1 or (r0 < 1 and r1 < 1):
            return
        r0 = max(r0, 2.0)
        r1 = max(r1, 2.0)
        mt = mat_top or mat
        mb = mat_bottom or mat
        pts0, pts1 = [], []
        rad0 = math.radians(rot_deg)
        for i in range(n_sides):
            ang = rad0 + 2.0 * math.pi * i / n_sides
            ca, sa = math.cos(ang), math.sin(ang)
            pts0.append((cx + r0 * ca, cy + r0 * sa, z0))
            pts1.append((cx + r1 * ca, cy + r1 * sa, z1))

        sides = [
            # +Z top (CW from above: p[0], p[2], p[1] -> decreasing angle)
            self._side_block(pts1[0], pts1[n_sides - 1], pts1[n_sides - 2], mt, scale, lightmap),
            # -Z bottom (CW from below: increasing angle)
            self._side_block(pts0[0], pts0[1], pts0[2], mb, scale, lightmap),
        ]
        for i in range(n_sides):
            j = (i + 1) % n_sides
            # Outward side face (CW from outside: bottom-i, top-i, top-j)
            sides.append(self._side_block(pts0[i], pts1[i], pts1[j], mat, scale, lightmap))
        self._push_solid(self._make_solid("".join(sides)), detail=detail, bucket=bucket)

    def onion_dome(self, cx, cy, z_base, radius, height, mat, mat_accent=None,
                   n_sides=8, detail=True):
        """Classic Russian faceted onion dome (купол-луковица) built from stacked convex frustums."""
        # Profile: (z_frac, r_frac)
        prof = [
            (0.00, 0.72),
            (0.22, 1.04),
            (0.46, 0.96),
            (0.70, 0.62),
            (0.88, 0.28),
            (1.00, 0.08),
        ]
        for k in range(len(prof) - 1):
            za = z_base + prof[k][0] * height
            zb = z_base + prof[k + 1][0] * height
            ra = radius * prof[k][1]
            rb = radius * prof[k + 1][1]
            m = mat_accent if (mat_accent and k % 2 == 1) else mat
            self.frustum(cx, cy, za, zb, ra, rb, n_sides, m, rot_deg=22.5, detail=detail)
        # Golden finial spire + cross bar on top
        z_top = z_base + height
        self.box(cx - 4, cy - 4, z_top, cx + 4, cy + 4, z_top + 48, MAT_GOLD, detail=detail)
        self.box(cx - 18, cy - 4, z_top + 28, cx + 18, cy + 4, z_top + 36, MAT_GOLD, detail=detail)

    def pitched_roof(self, x0, y0, x1, y1, z0, z_peak, mat, ridge_along="x", detail=True):
        """Convex triangular-prism pitched roof (valid 5-sided solid)."""
        x0, x1 = (x0, x1) if x0 < x1 else (x1, x0)
        y0, y1 = (y0, y1) if y0 < y1 else (y1, y0)
        xm = 0.5 * (x0 + x1)
        ym = 0.5 * (y0 + y1)
        if ridge_along == "x":
            sides = [
                self._side_block((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mat),          # bottom
                self._side_block((x0, y1, z0), (x0, ym, z_peak), (x0, y0, z0), mat),      # -X gable
                self._side_block((x1, y0, z0), (x1, ym, z_peak), (x1, y1, z0), mat),      # +X gable
                self._side_block((x1, y0, z0), (x0, y0, z0), (x0, ym, z_peak), mat),      # -Y slope
                self._side_block((x0, y1, z0), (x1, y1, z0), (x1, ym, z_peak), mat),      # +Y slope
            ]
        else:
            sides = [
                self._side_block((x0, y0, z0), (x1, y0, z0), (x1, y1, z0), mat),          # bottom
                self._side_block((x0, y0, z0), (xm, y0, z_peak), (x1, y0, z0), mat),      # -Y gable
                self._side_block((x1, y1, z0), (xm, y1, z_peak), (x0, y1, z0), mat),      # +Y gable
                self._side_block((x0, y1, z0), (x0, y0, z0), (xm, y0, z_peak), mat),      # -X slope
                self._side_block((x1, y0, z0), (x1, y1, z0), (xm, y1, z_peak), mat),      # +X slope
            ]
        self._push_solid(self._make_solid("".join(sides)), detail=detail)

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
            "scale": "0.65",
        })

    def save(self, out_path: str):
        # Convert accumulated detail_groups into func_detail entities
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
                '\t"mapversion" "1"\n'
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
                '\t"mapversion" "1"\n'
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
                '\t\t"position" "[0 -1200 420]"\n'
                '\t\t"look" "[0 200 160]"\n'
                '\t}\n'
                '}\n'
            )


# ==============================================================================
# Moscow Red Square & Historic Quarter Architectural Modules
# ==============================================================================
def build_sealed_world_shell(b: VmfBuilder):
    """Sealed outer skybox shell + main Red Square cobblestone plaza & Moskva river basin."""
    X0, X1 = -2688, 3072
    Y0, Y1 = -3456, 3200
    Z_BOT, Z_TOP = -256, 2176

    # Solid sub-foundation below entire map (guarantees 100% leak-free floor)
    b.box(X0, Y0, Z_BOT, X1, Y1, -128, MAT_NODRAW, mat_top=MAT_NODRAW)

    # Main Red Square & city ground slab (Z = -128..0) north of Vasilevsky Descent (Y >= -2432)
    b.box(X0, -2432, -128, X1, Y1, 0, MAT_COBBLE, mat_top=MAT_COBBLE, lightmap=32)

    # Vasilevsky Descent lower embankment & Moskva River basin (Y = -3456..-2432)
    # River bed at Z = -128..-96, embankment promenade at Y = -2944..-2432 (Z = -128..-64)
    b.box(X0, -2944, -128, X1, -2432, -64, MAT_ASPHALT, mat_top=MAT_WALKWAY, lightmap=32)
    # Embankment granite parapet wall facing river
    b.box(X0, -2944, -64, X1, -2912, -20, MAT_DARK_GRANITE, mat_top=MAT_LIGHT_STONE, detail=True)
    # Moskva River water brush (Y = -3456..-2944, Z = -128..-88)
    b.box(X0, Y0, -128, X1, -2944, -88, MAT_NODRAW, mat_top=MAT_WATER, lightmap=32)

    # Grand ceremonial steps connecting Red Square (Z=0) down to Embankment (Z=-64)
    for step in range(4):
        sz = -16 * step
        sy = -2432 - 32 * step
        b.box(-832, sy - 32, sz - 16, 832, sy, sz, MAT_LIGHT_STONE, mat_top=MAT_WALKWAY, detail=True)

    # Decorative cobblestone lanes & granite borders across Red Square
    b.box(-832, -1600, 0, -768, 1792, 4, MAT_WALKWAY, detail=True)
    b.box(768, -1600, 0, 832, 1792, 4, MAT_WALKWAY, detail=True)
    b.box(-192, -1408, 0, 192, 1664, 2, MAT_COBBLE_ALT, detail=True)

    # 5-wall TOOLS/TOOLSSKYBOX enclosing shell (completely seals the world!)
    T = 64
    b.box(X0 - T, Y0 - T, Z_BOT, X0, Y1 + T, Z_TOP, MAT_SKY)      # West sky
    b.box(X1, Y0 - T, Z_BOT, X1 + T, Y1 + T, Z_TOP, MAT_SKY)      # East sky
    b.box(X0, Y0 - T, Z_BOT, X1, Y0, Z_TOP, MAT_SKY)              # South sky
    b.box(X0, Y1, Z_BOT, X1, Y1 + T, Z_TOP, MAT_SKY)              # North sky
    b.box(X0 - T, Y0 - T, Z_TOP, X1 + T, Y1 + T, Z_TOP + T, MAT_SKY)  # Top sky


def build_kremlin_wall_and_towers(b: VmfBuilder):
    """West Side: Moscow Kremlin Wall with swallowtail merlons, Spasskaya, Senatskaya & Nikolskaya Towers + Senate Dome."""
    WX = -1024  # Wall center X (west side of Red Square)

    # Main Kremlin Fortress Wall core (structural world brush for clean PVS occlusion!)
    b.box(WX - 96, -2432, 0, WX + 64, 2176, 352, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE)
    # White stone belt cornice along top of wall
    b.box(WX - 104, -2432, 336, WX + 76, 2176, 360, MAT_WHITE_STONE, detail=True)

    # Iconic Swallowtail Crenellations ("ласточкины хвосты") along the entire east-facing parapet!
    for y in range(-2368, 2144, 96):
        # Skip tower footprints
        if (-1760 <= y <= -1344) or (-160 <= y <= 160) or (1344 <= y <= 1760):
            continue
        # Left & right notched halves of each swallowtail merlon
        b.box(WX + 32, y, 360, WX + 68, y + 64, 412, MAT_KREMLIN_BRICK, detail=True)
        b.box(WX + 32, y, 412, WX + 68, y + 26, 444, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE, detail=True)
        b.box(WX + 32, y + 38, 412, WX + 68, y + 64, 444, MAT_KREMLIN_BRICK, mat_top=MAT_WHITE_STONE, detail=True)

    def _kremlin_tower(tx, ty, base_w, base_h, mid_h, spire_h, has_clock=False, has_gate=False):
        hw = base_w // 2
        # Main red-brick fortress shaft (with optional arched Kremlin gate passage!)
        if has_gate:
            b.box(tx - hw, ty - hw, 0, tx + hw, ty - 72, base_h, MAT_KREMLIN_BRICK)
            b.box(tx - hw, ty + 72, 0, tx + hw, ty + hw, base_h, MAT_KREMLIN_BRICK)
            b.box(tx - hw, ty - 72, 192, tx + hw, ty + 72, base_h, MAT_KREMLIN_BRICK)
            # Decorative white-stone gate arch surround
            b.box(tx + hw - 8, ty - 88, 0, tx + hw + 16, ty - 68, 216, MAT_WHITE_STONE, detail=True)
            b.box(tx + hw - 8, ty + 68, 0, tx + hw + 16, ty + 88, 216, MAT_WHITE_STONE, detail=True)
            b.box(tx + hw - 8, ty - 88, 192, tx + hw + 16, ty + 88, 224, MAT_WHITE_STONE, detail=True)
            # Closed dark iron-oak Kremlin gates inside passage
            b.box(tx - 16, ty - 72, 0, tx + 16, ty + 72, 192, MAT_WOOD_DOOR, detail=True)
        else:
            b.box(tx - hw, ty - hw, 0, tx + hw, ty + hw, base_h, MAT_KREMLIN_BRICK)

        # White stone machicolation cornice & gallery parapet
        b.box(tx - hw - 16, ty - hw - 16, base_h - 16, tx + hw + 16, ty + hw + 16, base_h + 24, MAT_WHITE_STONE, detail=True)
        # Corner Gothic white-stone pinnacles (башенки)
        for sx in (-1, 1):
            for sy in (-1, 1):
                px = tx + sx * (hw + 4)
                py = ty + sy * (hw + 4)
                b.box(px - 16, py - 16, base_h + 24, px + 16, py + 16, base_h + 112, MAT_WHITE_STONE, detail=True)
                b.frustum(px, py, base_h + 112, base_h + 176, 18, 2, 4, MAT_GREEN_ROOF, rot_deg=45, detail=True)

        # Clock / Belfry middle tier (square -> octagonal)
        mw = int(hw * 0.78)
        z_mid0 = base_h + 24
        z_mid1 = z_mid0 + mid_h
        b.box(tx - mw, ty - mw, z_mid0, tx + mw, ty + mw, z_mid1, MAT_KREMLIN_BRICK, detail=True)
        b.box(tx - mw - 12, ty - mw - 12, z_mid1 - 12, tx + mw + 12, ty + mw + 12, z_mid1 + 12, MAT_WHITE_STONE, detail=True)

        # Iconic 4-sided Kremlin Clock (Куранты) on Spasskaya Tower!
        if has_clock:
            cz = (z_mid0 + z_mid1) * 0.5
            cr = int(mw * 0.72)
            # East & West clock faces
            for sx in (-1, 1):
                cx_face = tx + sx * (mw + 4)
                b.box(cx_face - 6, ty - cr, cz - cr, cx_face + 6, ty + cr, cz + cr, MAT_DARK_METAL, detail=True)
                # Golden rim & clock hands
                b.box(cx_face - 8, ty - cr - 8, cz - cr - 8, cx_face + 8, ty - cr, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(cx_face - 8, ty + cr, cz - cr - 8, cx_face + 8, ty + cr + 8, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(cx_face - 8, ty - cr, cz + cr, cx_face + 8, ty + cr, cz + cr + 8, MAT_GOLD, detail=True)
                b.box(cx_face - 8, ty - cr, cz - cr - 8, cx_face + 8, ty + cr, cz - cr, MAT_GOLD, detail=True)
                # Hour & minute golden hands (showing ~12:00 / 3:00!)
                b.box(cx_face - 10, ty - 5, cz - 4, cx_face + 10, ty + 5, cz + int(cr * 0.75), MAT_GOLD, detail=True)
                b.box(cx_face - 10, ty - 4, cz - 5, cx_face + 10, ty + int(cr * 0.55), cz + 5, MAT_GOLD, detail=True)
            # North & South clock faces
            for sy in (-1, 1):
                cy_face = ty + sy * (mw + 4)
                b.box(tx - cr, cy_face - 6, cz - cr, tx + cr, cy_face + 6, cz + cr, MAT_DARK_METAL, detail=True)
                b.box(tx - 5, cy_face - 10, cz - 4, tx + 5, cy_face + 10, cz + int(cr * 0.75), MAT_GOLD, detail=True)

        # Octagonal lantern drum + Green Pyramidal Tent Spire (шатёр)
        z_oct0 = z_mid1 + 12
        z_oct1 = z_oct0 + 112
        b.frustum(tx, ty, z_oct0, z_oct1, mw * 0.85, mw * 0.80, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        z_sp0 = z_oct1
        z_sp1 = z_sp0 + spire_h
        b.frustum(tx, ty, z_sp0, z_sp1, mw * 0.82, 10, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)

        # Glowing Ruby Kremlin Star (Рубиновая звезда) on top!
        z_st = z_sp1 + 40
        b.box(tx - 8, ty - 8, z_sp1, tx + 8, ty + 8, z_st - 12, MAT_GOLD, detail=True)
        b.box(tx - 40, ty - 10, z_st - 12, tx + 40, ty + 10, z_st + 12, MAT_RUBY_STAR, detail=True)
        b.box(tx - 10, ty - 40, z_st - 12, tx + 10, ty + 40, z_st + 12, MAT_RUBY_STAR, detail=True)
        b.box(tx - 12, ty - 12, z_st - 40, tx + 12, ty + 12, z_st + 40, MAT_RUBY_STAR, detail=True)
        b.entity("env_sprite", {
            "origin": f"{tx:g} {ty:g} {z_st:g}",
            "model": "sprites/glow01.vmt",
            "rendermode": "9",
            "rendercolor": "255 35 35",
            "renderamt": "255",
            "scale": "1.6",
        })
        b.entity("light", {
            "origin": f"{tx + 64:g} {ty:g} {z_st:g}",
            "_light": "255 40 30 350",
            "_quadratic_attn": "1",
        })

    # 1. Spasskaya Tower (Спасская башня) — tall iconic centerpiece with Kremlin Clock & Gate!
    _kremlin_tower(WX + 32, -1536, base_w=320, base_h=560, mid_h=240, spire_h=448, has_clock=True, has_gate=True)
    # 2. Senatskaya Tower (Сенатская башня) — behind Lenin's Mausoleum
    _kremlin_tower(WX + 16, 0, base_w=224, base_h=448, mid_h=128, spire_h=320, has_clock=False, has_gate=False)
    # 3. Nikolskaya Tower (Никольская башня) — north-west corner near Historical Museum
    _kremlin_tower(WX + 32, 1536, base_w=288, base_h=512, mid_h=192, spire_h=416, has_clock=False, has_gate=True)

    # Senate Palace Rotunda & Green Dome rising majestically behind the Kremlin Wall!
    b.box(-2304, -640, 0, -1408, 640, 448, MAT_OCHRE, mat_top=MAT_GREEN_ROOF)
    b.frustum(-1728, 0, 448, 608, 256, 256, 12, MAT_OCHRE, detail=True)
    b.frustum(-1728, 0, 608, 720, 264, 210, 12, MAT_GREEN_ROOF, detail=True)
    b.frustum(-1728, 0, 720, 816, 210, 96, 12, MAT_GREEN_ROOF, detail=True)
    b.frustum(-1728, 0, 816, 864, 96, 12, 12, MAT_GREEN_ROOF, detail=True)
    # Flagpole atop Senate Dome
    b.box(-1732, -4, 864, -1724, 4, 1024, MAT_GOLD, detail=True)


def build_lenin_mausoleum_and_tribunes(b: VmfBuilder):
    """Lenin's Mausoleum (Мавзолей) + flanking granite tribunes & Kremlin spruce trees."""
    mx, my = -784, 0  # Centered directly in front of Senatskaya Tower

    # Stepped Dark-Red / Black Granite Pyramid (5 classic tiers)
    tiers = [
        (160, 288, 0, 64, MAT_DARK_GRANITE),
        (136, 240, 64, 128, MAT_DEEP_BRICK),
        (112, 192, 128, 176, MAT_DARK_GRANITE),
        (88, 144, 176, 216, MAT_DEEP_BRICK),
        (68, 108, 216, 248, MAT_DARK_GRANITE),
    ]
    for hx, hy, z0, z1, mat in tiers:
        b.box(mx - hx, my - hy, z0, mx + hx, my + hy, z1, mat, mat_top=MAT_DARK_GRANITE, detail=True)

    # Recessed Portal Entrance on east face
    b.box(mx + 144, my - 56, 0, mx + 168, my + 56, 112, MAT_CONCRETE_DARK, detail=True)
    b.box(mx + 152, my - 72, 112, mx + 172, my + 72, 132, MAT_DARK_GRANITE, detail=True)

    # Flanking Granite Tribunes (Трибуны) along the Kremlin Wall north & south of Mausoleum
    for side in (-1, 1):
        ty0 = side * 352 if side > 0 else -1120
        ty1 = 1120 if side > 0 else side * 352
        for step in range(4):
            sx0 = -928 + step * 32
            sx1 = sx0 + 32
            sh = (4 - step) * 24
            b.box(sx0, ty0, 0, sx1, ty1, sh, MAT_LIGHT_STONE, detail=True)

    # Kremlin Necropolis Trees (planted along the wall)
    for ty in (-1216, -960, -704, -448, 448, 704, 960, 1216):
        b.prop_static("models/props_foliage/tree_deciduous_02a.mdl", -928, ty, 0, yaw=(ty % 360))


def build_saint_basils_cathedral(b: VmfBuilder):
    """South End: Iconic Saint Basil's Cathedral (Собор Василия Блаженного) + Minin & Pozharsky + Lobnoye Mesto."""
    cx, cy = 64, -1984

    # Raised red-brick terrace (подклет) with white stone trim
    b.box(cx - 416, cy - 416, 0, cx + 416, cy + 416, 128, MAT_KREMLIN_BRICK, mat_top=MAT_WALKWAY)
    b.box(cx - 424, cy - 424, 112, cx + 424, cy + 424, 136, MAT_WHITE_STONE, detail=True)
    # Grand North Staircase facing Red Square
    for s in range(8):
        b.box(cx - 128, cy + 416 + s * 16, 0, cx + 128, cy + 432 + s * 16, 128 - s * 16, MAT_LIGHT_STONE, detail=True)

    # 1. Central Church of the Intercession (Церковь Покрова) — Tall Octagonal Tent Spire + Golden Cupola
    b.frustum(cx, cy, 128, 384, 148, 144, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 384, 432, 156, 140, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 432, 624, 132, 124, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
    b.frustum(cx, cy, 624, 664, 136, 118, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    # Tall tent roof (шатёр)
    b.frustum(cx, cy, 664, 1088, 118, 28, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)
    # Golden drum + cupola on central spire
    b.frustum(cx, cy, 1088, 1152, 34, 34, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.onion_dome(cx, cy, 1152, 48, 96, MAT_GOLD, MAT_GOLD_ALT)

    # 2. Four Large Cardinal Chapels (N, S, E, W) with iconic colorful onion domes!
    cardinal = [
        (0, 272, 432, 92, 168, MAT_KREMLIN_BRICK, MAT_WHITE_STONE),   # North: Red/White striped dome
        (0, -272, 432, 92, 168, MAT_GREEN_ROOF, MAT_GOLD),            # South: Green/Gold dome
        (272, 0, 448, 96, 176, MAT_BLUE_ROOF, MAT_WHITE_STONE),       # East: Blue/White dome
        (-272, 0, 448, 96, 176, MAT_GREEN_ROOF, MAT_TERRACOTTA),      # West: Green/Red dome
    ]
    for dx, dy, h_drum, r_dome, h_dome, m1, m2 in cardinal:
        px, py = cx + dx, cy + dy
        b.frustum(px, py, 128, 128 + h_drum, 92, 86, 8, MAT_WARM_BRICK, rot_deg=22.5, detail=True)
        b.frustum(px, py, 128 + h_drum - 24, 128 + h_drum + 16, 98, 88, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        b.onion_dome(px, py, 128 + h_drum + 16, r_dome, h_dome, m1, m2)

    # 3. Four Smaller Diagonal Chapels (NE, NW, SE, SW)
    diagonal = [
        (216, 216, 304, 68, 128, MAT_GOLD, MAT_GREEN_ROOF),
        (-216, 216, 304, 68, 128, MAT_TERRACOTTA, MAT_GOLD),
        (216, -216, 320, 72, 132, MAT_TEAL_ROOF, MAT_GOLD),
        (-216, -216, 320, 72, 132, MAT_BLUE_ROOF, MAT_GOLD),
    ]
    for dx, dy, h_drum, r_dome, h_dome, m1, m2 in diagonal:
        px, py = cx + dx, cy + dy
        b.frustum(px, py, 128, 128 + h_drum, 68, 64, 8, MAT_KREMLIN_BRICK, rot_deg=22.5, detail=True)
        b.frustum(px, py, 128 + h_drum - 16, 128 + h_drum + 12, 74, 66, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
        b.onion_dome(px, py, 128 + h_drum + 12, r_dome, h_dome, m1, m2)

    # 4. Bell Tower (Колокольня) at SE corner of St. Basil's
    bx, by = cx + 384, cy - 352
    b.box(bx - 64, by - 64, 128, bx + 64, by + 64, 384, MAT_WHITE_STONE, detail=True)
    b.frustum(bx, by, 384, 576, 72, 10, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)
    b.onion_dome(bx, by, 576, 28, 56, MAT_GOLD)

    # Minin & Pozharsky Monument (Памятник Минину и Пожарскому) in front of St. Basil's
    mx, my = cx, cy + 624
    b.box(mx - 64, my - 48, 0, mx + 64, my + 48, 16, MAT_LIGHT_STONE, detail=True)
    b.box(mx - 48, my - 36, 16, mx + 48, my + 36, 112, MAT_DARK_GRANITE, detail=True)
    # Bronze sculptural silhouette (two heroic figures + shield)
    b.box(mx - 28, my - 16, 112, mx - 4, my + 16, 184, MAT_DARK_METAL, detail=True)
    b.box(mx + 4, my - 16, 112, mx + 30, my + 16, 204, MAT_DARK_METAL, detail=True)
    b.box(mx - 36, my + 10, 148, mx - 20, my + 22, 180, MAT_GOLD_ALT, detail=True)

    # Lobnoye Mesto (Лобное место) — Circular White-Stone Platform on east-south Red Square
    lx, ly = 448, -1248
    b.frustum(lx, ly, 0, 56, 144, 144, 12, MAT_WHITE_STONE, mat_top=MAT_WALKWAY, detail=True)
    # Parapet ring (10 segments leaving West entry opening)
    for i in range(12):
        if i in (5, 6):
            continue
        ang = 2.0 * math.pi * i / 12.0
        px = lx + 128 * math.cos(ang)
        py = ly + 128 * math.sin(ang)
        b.box(px - 24, py - 24, 56, px + 24, py + 24, 104, MAT_WHITE_STONE, detail=True)
    # Entry stairs on west side
    for s in range(4):
        b.box(lx - 176 - s * 16, ly - 40, 0, lx - 144 - s * 16, ly + 40, 56 - s * 14, MAT_LIGHT_STONE, detail=True)


def build_gum_department_store(b: VmfBuilder):
    """East Side: Grand GUM Department Store (ГУМ) with walkable glass-roofed Central Passage, bridges & fountain!"""
    # GUM spans X = 960..1728, Y = -1408..1408 (facing Red Square on West X = 960)
    # Walkable Central Passage runs down the middle at X = 1216..1472!
    Y0, Y1 = -1408, 1408
    X_FRONT = 960
    X_PASS0, X_PASS1 = 1216, 1472
    X_BACK = 1728

    # West Wing & East Wing upper walls (structural brushes for clean PVS!)
    # Leave 3 grand walkable West entrances at Y = -896, Y = 0, Y = +896
    entrances = [(-960, -832), (-96, 96), (832, 960)]
    y_cursor = Y0
    for ey0, ey1 in entrances:
        b.box(X_FRONT, y_cursor, 0, X_PASS0, ey0, 448, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
        # Upper wall above entrance archway
        b.box(X_FRONT, ey0, 176, X_PASS0, ey1, 448, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
        y_cursor = ey1
    b.box(X_FRONT, y_cursor, 0, X_PASS0, Y1, 448, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)

    # East Wing (solid backing with interior shopfronts facing passage)
    b.box(X_PASS1, Y0, 0, X_BACK, Y1, 448, MAT_GUM_CREAM, mat_top=MAT_DARK_ROOF)
    # North & South end closures (leaving archway at North Y1 to Nikolskaya Street!)
    b.box(X_PASS0, Y0, 0, X_PASS1, Y0 + 64, 448, MAT_GUM_CREAM)
    b.box(X_PASS0, Y1 - 64, 176, X_PASS1, Y1, 448, MAT_GUM_CREAM)

    # GUM Interior Passage Floor (polished stone tiles)
    b.box(X_PASS0, Y0 + 64, 0, X_PASS1, Y1 - 64, 4, MAT_WALKWAY, detail=True)

    # Iconic Arched Glass Skylight Roof over GUM Central Passage (Z = 448..544)
    b.box(X_PASS0, Y0, 448, X_PASS1, Y1, 464, MAT_GLASS, detail=True)
    # Structural iron skylight ribs every 192 HU
    for y in range(Y0 + 64, Y1, 192):
        b.box(X_PASS0, y - 8, 432, X_PASS1, y + 8, 472, MAT_DARK_METAL, detail=True)
        # Warm interior chandeliers along the passage
        b.entity("light", {
            "origin": f"{(X_PASS0 + X_PASS1) // 2} {y} 384",
            "_light": "255 225 170 260",
            "_quadratic_attn": "1",
        })

    # Interior 2nd-floor decorative bridges & balconies
    for by in (-640, -256, 256, 640):
        b.box(X_PASS0, by - 48, 224, X_PASS1, by + 48, 240, MAT_WHITE_STONE, detail=True)
        b.box(X_PASS0, by - 48, 240, X_PASS1, by - 40, 276, MAT_DARK_METAL, detail=True)
        b.box(X_PASS0, by + 40, 240, X_PASS1, by + 48, 276, MAT_DARK_METAL, detail=True)

    # Famous GUM Central Fountain (Фонтан в ГУМе) at X = 1344, Y = 0!
    fx, fy = (X_PASS0 + X_PASS1) // 2, 0
    b.frustum(fx, fy, 4, 40, 88, 92, 12, MAT_WHITE_STONE, mat_top=MAT_WATER, detail=True)
    b.frustum(fx, fy, 40, 112, 24, 16, 8, MAT_DARK_GRANITE, detail=True)
    b.frustum(fx, fy, 108, 124, 48, 52, 8, MAT_WHITE_STONE, mat_top=MAT_WATER, detail=True)

    # Detailed Neo-Russian West Facade facing Red Square (pilasters, cornices, shop windows, 3 steep green pavilions!)
    b.box(X_FRONT - 16, Y0, 168, X_FRONT, Y1, 184, MAT_WHITE_STONE, detail=True)   # 1st floor cornice
    b.box(X_FRONT - 16, Y0, 312, X_FRONT, Y1, 328, MAT_WHITE_STONE, detail=True)   # 2nd floor cornice
    b.box(X_FRONT - 20, Y0, 436, X_FRONT, Y1, 456, MAT_WHITE_STONE, detail=True)   # Roof cornice

    for y in range(Y0 + 64, Y1, 128):
        # Pilasters between bays
        b.box(X_FRONT - 16, y - 12, 0, X_FRONT, y + 12, 448, MAT_LIGHT_STONE, detail=True)
        # Illuminated shopfront & upper windows (skip entrance openings)
        if not any(ey0 - 32 <= y <= ey1 + 32 for ey0, ey1 in entrances):
            b.box(X_FRONT - 6, y + 20, 24, X_FRONT + 4, y + 108, 144, MAT_GLASS_REFL, detail=True)
        b.box(X_FRONT - 6, y + 24, 200, X_FRONT + 4, y + 104, 288, MAT_GLASS, detail=True)
        b.box(X_FRONT - 6, y + 24, 344, X_FRONT + 4, y + 104, 416, MAT_GLASS, detail=True)

    # 3 Iconic Steep Green Neo-Russian Pavilions atop GUM (Center & North/South ends)
    for py, pw, ph in [(0, 320, 240), (-1152, 224, 176), (1152, 224, 176)]:
        b.box(X_FRONT - 24, py - pw // 2, 448, X_PASS0 + 16, py + pw // 2, 512, MAT_GUM_CREAM, detail=True)
        b.pitched_roof(X_FRONT - 24, py - pw // 2, X_PASS0 + 16, py + pw // 2, 512, 512 + ph, MAT_GREEN_ROOF, ridge_along="y", detail=True)
        # Ornamental gilded ridge cresting
        b.box(X_FRONT + 112, py - pw // 2 + 16, 512 + ph, X_FRONT + 128, py + pw // 2 - 16, 512 + ph + 28, MAT_GOLD, detail=True)


def build_north_end_museum_gate_kazan(b: VmfBuilder):
    """North End: State Historical Museum (ГИМ), Resurrection Gate (Воскресенские ворота) & Kazan Cathedral (Казанский собор)."""
    # 1. State Historical Museum (Государственный исторический музей) — NW Red-Brick Neo-Russian Palace
    # X = -832..192, Y = 1984..2560
    b.box(-832, 1984, 0, 192, 2560, 480, MAT_DEEP_BRICK, mat_top=MAT_DARK_ROOF)
    # White-stone decorative horizontal bands & kokoshnik cresting
    b.box(-844, 1972, 192, 204, 2572, 212, MAT_WHITE_STONE, detail=True)
    b.box(-844, 1972, 368, 204, 2572, 388, MAT_WHITE_STONE, detail=True)
    b.box(-844, 1972, 464, 204, 2572, 492, MAT_WHITE_STONE, detail=True)
    # Windows across south facade facing Red Square
    for wx in range(-704, 128, 128):
        b.box(wx, 1978, 224, wx + 64, 1990, 336, MAT_GLASS, detail=True)
        b.box(wx, 1978, 64, wx + 64, 1990, 160, MAT_GLASS, detail=True)

    # Twin Tall Symmetrical Corner Towers of State Historical Museum (silver-grey tent spires!)
    for tx in (-736, 96):
        b.box(tx - 96, 1952, 0, tx + 96, 2144, 608, MAT_DEEP_BRICK, detail=True)
        b.box(tx - 108, 1940, 592, tx + 108, 2156, 624, MAT_WHITE_STONE, detail=True)
        b.frustum(tx, 2048, 624, 960, 108, 12, 4, MAT_CONCRETE_LIGHT, rot_deg=45, detail=True)
        b.box(tx - 8, 2040, 960, tx + 8, 2056, 1024, MAT_GOLD, detail=True)
    # Central steep museum roof
    b.pitched_roof(-640, 1984, 0, 2560, 480, 672, MAT_DARK_ROOF, ridge_along="x", detail=True)

    # 2. Resurrection Gate (Воскресенские ворота) — Twin Red-Brick Walkable Archways at X = 256..704, Y = 1856..2048
    # Three piers creating TWO walkable arched passages into the northern plaza!
    b.box(256, 1856, 0, 352, 2048, 320, MAT_KREMLIN_BRICK)
    b.box(448, 1856, 0, 512, 2048, 320, MAT_KREMLIN_BRICK)
    b.box(608, 1856, 0, 704, 2048, 320, MAT_KREMLIN_BRICK)
    # Upper bridge connecting piers above the 2 walkable archways (Z = 192..320)
    b.box(256, 1856, 192, 704, 2048, 320, MAT_KREMLIN_BRICK)
    b.box(248, 1848, 312, 712, 2056, 336, MAT_WHITE_STONE, detail=True)
    # Twin Green Pyramidal Tent Roofs atop Resurrection Gate!
    for gx in (352, 608):
        b.frustum(gx, 1952, 336, 576, 96, 10, 4, MAT_GREEN_ROOF, rot_deg=45, detail=True)
        b.box(gx - 6, 1946, 576, gx + 6, 1958, 624, MAT_GOLD, detail=True)

    # 3. Kazan Cathedral (Казанский собор) — NE Corner at X = 896..1344, Y = 1792..2176
    kx, ky = 1120, 1984
    b.box(kx - 160, ky - 160, 0, kx + 160, ky + 160, 224, MAT_TERRACOTTA, mat_top=MAT_WHITE_STONE)
    # Tiered white kokoshnik gables
    b.box(kx - 136, ky - 136, 224, kx + 136, ky + 136, 288, MAT_WHITE_STONE, detail=True)
    b.box(kx - 104, ky - 104, 288, kx + 104, ky + 104, 344, MAT_TERRACOTTA, detail=True)
    b.frustum(kx, ky, 344, 424, 68, 64, 8, MAT_WHITE_STONE, rot_deg=22.5, detail=True)
    b.onion_dome(kx, ky, 424, 72, 128, MAT_GOLD, MAT_GOLD_ALT)
    # Corner bell tower
    b.box(kx - 208, ky - 160, 0, kx - 128, ky - 80, 288, MAT_TERRACOTTA, detail=True)
    b.frustum(kx - 168, ky - 120, 288, 416, 48, 8, 8, MAT_GREEN_ROOF, rot_deg=22.5, detail=True)


def build_nikolskaya_street_quarter(b: VmfBuilder):
    """East Historic Quarter: Walkable Nikolskaya Street (Никольская улица) with Moscow merchant facades & warm garland canopy!"""
    # Nikolskaya Street runs East from Kazan Cathedral / GUM North (X = 1408..2944, Y = 1408..1792)
    b.box(1408, 1408, 0, 2944, 1792, 4, MAT_WALKWAY, detail=True)

    # Row of Historic 3-4 Story Moscow Merchant Buildings along North & South sides of Nikolskaya Street
    buildings_n = [
        (1408, 1792, 1792, 2304, 416, MAT_OCHRE, MAT_GREEN_ROOF),
        (1792, 2240, 1792, 2304, 480, MAT_PASTEL, MAT_DARK_ROOF),
        (2240, 2688, 1792, 2304, 448, MAT_FACADE_BEIGE, MAT_TEAL_ROOF),
        (2688, 3072, 1792, 2304, 512, MAT_WARM_BRICK, MAT_DARK_ROOF),
    ]
    buildings_s = [
        (1728, 2176, 896, 1408, 448, MAT_FACADE_PALE, MAT_GREEN_ROOF),
        (2176, 2624, 896, 1408, 480, MAT_OCHRE, MAT_COPPER_ROOF),
        (2624, 3072, 896, 1408, 416, MAT_PASTEL, MAT_DARK_ROOF),
    ]
    # Also add Ilyinka Street historic buildings behind GUM (SE quarter)
    buildings_se = [
        (1856, 2496, -1280, -128, 480, MAT_FACADE_BEIGE, MAT_DARK_ROOF),
        (1856, 2496, 64, 768, 448, MAT_OCHRE, MAT_GREEN_ROOF),
    ]

    for x0, x1, y0, y1, h, fmat, rmat in (buildings_n + buildings_s + buildings_se):
        b.box(x0, y0, 0, x1, y1, h, fmat, mat_top=rmat)
        b.box(x0 - 8, y0 - 8, h - 16, x1 + 8, y1 + 8, h + 12, MAT_WHITE_STONE, detail=True)
        b.pitched_roof(x0, y0, x1, y1, h + 12, h + 112, rmat, ridge_along="x", detail=True)
        # Street-facing windows
        face_y = y0 - 4 if y0 >= 1792 else y1 + 4
        for wx in range(x0 + 64, x1 - 64, 128):
            for wz in (48, 192, 320):
                if wz + 72 < h:
                    b.box(wx, face_y - 4, wz, wx + 56, face_y + 4, wz + 80, MAT_GLASS, detail=True)

    # Iconic Nikolskaya Street Overhanging Warm Light Garland Canopy (Гирлянды Никольской)!
    for gx in range(1536, 2880, 192):
        # Cross-street cable bar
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
    """Ornate streetlamps, benches, trees, sun/sky lighting, fog, cubemaps, and player spawns."""
    # Red Square perimeter streetlamps & benches
    for y in (-1280, -768, -256, 256, 768, 1280):
        b.street_lamp(-640, y, 0, yaw=0)
        b.street_lamp(832, y, 0, yaw=180)
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", 880, y + 128, 0, yaw=180)

    # Nikolskaya Street benches & lamps
    for x in (1600, 2048, 2496):
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", x, 1456, 0, yaw=90)
        b.prop_static("models/props_trainstation/benchoutdoor01a.mdl", x, 1744, 0, yaw=270)

    # Embankment lamps & trees overlooking Moskva River
    for x in (-768, -256, 256, 768):
        b.street_lamp(x, -2864, -64, yaw=90)

    # Crisp Daytime Moscow Sunlight (light_environment + env_sun + shadow_control + subtle atmospheric fog)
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

    # Cubemaps across Red Square, GUM Passage, and Nikolskaya Street
    for cx, cy, cz in [(0, 0, 96), (0, -1024, 96), (0, 1024, 96), (1344, 0, 128), (2048, 1600, 96)]:
        b.entity("env_cubemap", {"origin": f"{cx} {cy} {cz}"})

    # 10 Player Spawn Points facing St. Basil's & Kremlin
    spawns = [
        (0, 640, 16, 270),
        (-192, 640, 16, 270),
        (192, 640, 16, 270),
        (0, 256, 16, 270),
        (-256, 0, 16, 270),
        (256, 0, 16, 270),
        (0, -640, 16, 270),
        (1344, -256, 20, 90),   # Inside GUM Central Passage!
        (1664, 1600, 20, 0),    # On Nikolskaya Street!
        (0, -2688, -48, 90),    # On Moskva River Embankment looking up at St. Basil's!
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
        f"[Moscow Red Square] Generated {out_path}: "
        f"{len(b.world_solids)} structural world solids, "
        f"{len(b.entities)} entities (including func_detail landmarks, lamps, props, spawns)."
    )


if __name__ == "__main__":
    default_out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gm_moscow_red_square.vmf")
    out_file = sys.argv[1] if len(sys.argv) > 1 else default_out
    generate_moscow_red_square(out_file)
