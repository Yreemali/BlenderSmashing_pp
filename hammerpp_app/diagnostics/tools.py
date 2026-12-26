import os
import subprocess
import tempfile
import bpy
from ..tools import vmf_bridge
from ..viewport import grid2d

try:
    import _source_core as sc
except ImportError:
    sc = None

_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
_COMPILER_DIR = os.path.join(_ROOT, "build", "source_core")


class HAMMERPP_OT_check_problems(bpy.types.Operator):
    bl_idname = "hammerpp.check_problems"
    bl_label = "Check for Problems (Alt+P)"

    def execute(self, context):
        if sc is None:
            self.report({"ERROR"}, "_source_core not available")
            return {"CANCELLED"}
        tmp = os.path.join(tempfile.gettempdir(), "hammerpp_check.vmf")
        doc = vmf_bridge.export_scene_to_vmf(context, tmp)
        problems = sc.check_vmf_for_problems(doc)
        if not problems:
            self.report({"INFO"}, "Check for Problems: No errors were found.")
        else:
            summary = "; ".join(p.description for p in problems[:5])
            self.report({"WARNING"}, f"Found {len(problems)} problem(s): {summary}")
        return {"FINISHED"}


class HAMMERPP_OT_load_pointfile(bpy.types.Operator):
    bl_idname = "hammerpp.load_pointfile"
    bl_label = "Load Pointfile (.lin)"
    filepath: bpy.props.StringProperty(subtype="FILE_PATH", default="")

    def execute(self, context):
        if sc is None:
            return {"CANCELLED"}
        path = self.filepath
        if not path and context.scene.hammerpp.current_vmf_path:
            path = os.path.splitext(context.scene.hammerpp.current_vmf_path)[0] + ".lin"
        if not path or not os.path.exists(path):
            self.report({"WARNING"}, f"Pointfile not found: {path}")
            return {"CANCELLED"}
        pts = sc.load_pointfile(path)
        grid2d.set_pointfile_points([(p.x, p.y, p.z) for p in pts])
        for area in context.screen.areas:
            area.tag_redraw()
        self.report({"INFO"}, f"Loaded pointfile ({len(pts)} points)")
        return {"FINISHED"}


class HAMMERPP_OT_unload_pointfile(bpy.types.Operator):
    bl_idname = "hammerpp.unload_pointfile"
    bl_label = "Unload Pointfile"

    def execute(self, context):
        grid2d.clear_pointfile_points()
        for area in context.screen.areas:
            area.tag_redraw()
        return {"FINISHED"}


class HAMMERPP_OT_copy_compile_log(bpy.types.Operator):
    bl_idname = "hammerpp.copy_compile_log"
    bl_label = "Copy to Clipboard"
    bl_description = "Copy full Valve-format compile log to clipboard (compatible with Interlopers Compile Log Checker)"

    def execute(self, context):
        log_txt = context.scene.hammerpp.last_compile_log or ""
        context.window_manager.clipboard = log_txt
        self.report({"INFO"}, f"Copied compile log ({len(log_txt.splitlines())} lines) to clipboard.")
        return {"FINISHED"}


class HAMMERPP_OT_show_compile_log(bpy.types.Operator):
    bl_idname = "hammerpp.show_compile_log"
    bl_label = "Compile Process Window"
    bl_description = "Display vbsp / vvis / vrad Valve-standard compile output log"

    def invoke(self, context, event):
        return context.window_manager.invoke_props_dialog(self, width=680)

    def draw(self, context):
        layout = self.layout
        st = context.scene.hammerpp
        row = layout.row()
        row.label(text=st.compile_status or "Compile Output", icon="CONSOLE")
        row.operator("hammerpp.copy_compile_log", text="Copy to Clipboard", icon="COPYDOWN")
        box = layout.box()
        col = box.column(align=True)
        lines = (st.last_compile_log or "(No compile log yet)").splitlines()
        for ln in lines[-30:]:
            col.label(text=ln[:120])

    def execute(self, context):
        return {"FINISHED"}


def _find_gmod_maps_dir() -> str:
    """Locate Garry's Mod `garrysmod/maps` directory across Linux & Windows Steam libraries."""
    candidates = [
        os.path.expanduser("~/.local/share/Steam/steamapps/common/GarrysMod/garrysmod/maps"),
        os.path.expanduser("~/.steam/steam/steamapps/common/GarrysMod/garrysmod/maps"),
        os.path.expanduser("~/.steam/root/steamapps/common/GarrysMod/garrysmod/maps"),
        "C:/Program Files (x86)/Steam/steamapps/common/GarrysMod/garrysmod/maps",
        "C:/Program Files/Steam/steamapps/common/GarrysMod/garrysmod/maps",
    ]
    # Also parse Steam libraryfolders.vdf for custom Steam library drives
    vdf_paths = [
        os.path.expanduser("~/.local/share/Steam/steamapps/libraryfolders.vdf"),
        os.path.expanduser("~/.steam/steam/steamapps/libraryfolders.vdf"),
        "C:/Program Files (x86)/Steam/steamapps/libraryfolders.vdf",
    ]
    for vp in vdf_paths:
        if os.path.isfile(vp):
            try:
                import re
                with open(vp, "r", encoding="utf-8", errors="ignore") as f:
                    for m in re.finditer(r'"path"\s+"([^"]+)"', f.read()):
                        lib = m.group(1).replace("\\\\", "/")
                        candidates.append(os.path.join(lib, "steamapps", "common", "GarrysMod", "garrysmod", "maps"))
            except Exception:
                pass
    for c in candidates:
        if os.path.isdir(c):
            return c
    return ""


def _find_gmod_root() -> str:
    """Locate Garry's Mod root directory across Linux & Windows Steam libraries."""
    maps_dir = _find_gmod_maps_dir()
    if maps_dir:
        return os.path.abspath(os.path.join(maps_dir, "..", ".."))
    return ""


def _find_gmod_official_compilers():
    """Return dict(vbsp, vvis, vrad, game_dir, wine, wineprefix) if GMod 64-bit compilers are installed."""
    gmod_root = _find_gmod_root()
    if not gmod_root:
        return None
    bin_candidates = [
        os.path.join(gmod_root, "bin", "win64"),
        os.path.join(gmod_root, "bin"),
    ]
    found_bin = ""
    for bdir in bin_candidates:
        if all(os.path.isfile(os.path.join(bdir, exe)) for exe in ("vbsp.exe", "vvis.exe", "vrad.exe")):
            found_bin = bdir
            break
    if not found_bin:
        return None

    info = {
        "vbsp": os.path.join(found_bin, "vbsp.exe"),
        "vvis": os.path.join(found_bin, "vvis.exe"),
        "vrad": os.path.join(found_bin, "vrad.exe"),
        "game_dir": os.path.join(gmod_root, "garrysmod"),
        "wine": None,
        "wineprefix": None,
    }
    if os.name != "nt":
        # Find Proton's wine64 / wine binary and GMod compatdata prefix
        steam_common = os.path.abspath(os.path.join(gmod_root, ".."))
        proton_dirs = []
        if os.path.isdir(steam_common):
            for entry in sorted(os.listdir(steam_common), reverse=True):
                if entry.startswith("Proton"):
                    proton_dirs.append(os.path.join(steam_common, entry))
        for pdir in proton_dirs:
            for wrel in ("files/bin/wine64", "files/bin/wine", "dist/bin/wine64", "dist/bin/wine"):
                wbin = os.path.join(pdir, wrel)
                if os.path.isfile(wbin) and os.access(wbin, os.X_OK):
                    info["wine"] = wbin
                    break
            if info["wine"]:
                break
        if not info["wine"]:
            import shutil
            info["wine"] = shutil.which("wine64") or shutil.which("wine")
        if not info["wine"]:
            return None
        steamapps = os.path.abspath(os.path.join(gmod_root, "..", ".."))
        pfx = os.path.join(steamapps, "compatdata", "4000", "pfx")
        if os.path.isdir(pfx):
            info["wineprefix"] = pfx
    return info


def _merge_pakfile_bytes(target_bsp: str, donor_pak: bytes) -> str:
    """Merge uncompressed ZIP_STORED LUMP_PAKFILE bytes into target_bsp while preserving newly compiled cubemaps."""
    if not donor_pak or not os.path.isfile(target_bsp):
        return ""
    import io
    import struct
    import zipfile

    with open(target_bsp, "rb") as f:
        tb = bytearray(f.read())
    if len(tb) < 1036 or tb[:4] != b"VBSP":
        return ""
    lumps = []
    old_ofs35 = 0
    for i in range(64):
        ofs, length, ver, fcc = struct.unpack_from("<iii4s", tb, 8 + i * 16)
        if i == 35:
            old_ofs35 = ofs
        data = bytes(tb[ofs:ofs + length]) if length > 0 else b""
        lumps.append([data, ver, fcc])

    target_pak = lumps[40][0]
    buf = io.BytesIO()
    seen = set()
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_STORED) as zout:
        if target_pak:
            try:
                with zipfile.ZipFile(io.BytesIO(target_pak), "r") as zt:
                    for info in zt.infolist():
                        seen.add(info.filename.lower())
                        zout.writestr(info.filename, zt.read(info.filename))
            except Exception:
                pass
        with zipfile.ZipFile(io.BytesIO(donor_pak), "r") as zd:
            for info in zd.infolist():
                if info.filename.lower() not in seen:
                    seen.add(info.filename.lower())
                    zout.writestr(info.filename, zd.read(info.filename))
    lumps[40][0] = buf.getvalue()

    ident, version = struct.unpack_from("<4si", tb, 0)
    map_rev = struct.unpack_from("<i", tb, 8 + 64 * 16)[0]
    header = bytearray(8 + 64 * 16 + 4)
    struct.pack_into("<4si", header, 0, ident, version)
    struct.pack_into("<i", header, 8 + 64 * 16, map_rev)
    body = bytearray()
    cur_ofs = len(header)
    for i in range(64):
        data, ver, fcc = lumps[i]
        if data:
            pad = (4 - (cur_ofs % 4)) % 4
            if pad:
                body.extend(b"\x00" * pad)
                cur_ofs += pad
            if i == 35 and old_ofs35 > 0 and len(data) >= 4:
                # LUMP_GAME_LUMP stores ABSOLUTE file offsets (dgamelump_t::fileofs)! Relocate by delta.
                delta = cur_ofs - old_ofs35
                if delta != 0:
                    gl = bytearray(data)
                    cnt = struct.unpack_from("<i", gl, 0)[0]
                    for k in range(cnt):
                        if 4 + (k + 1) * 16 <= len(gl):
                            old_fo = struct.unpack_from("<i", gl, 4 + k * 16 + 8)[0]
                            struct.pack_into("<i", gl, 4 + k * 16 + 8, old_fo + delta)
                    data = bytes(gl)
            struct.pack_into("<iii4s", header, 8 + i * 16, cur_ofs, len(data), ver, fcc)
            body.extend(data)
            cur_ofs += len(data)
        else:
            struct.pack_into("<iii4s", header, 8 + i * 16, 0, 0, ver, fcc)
    with open(target_bsp, "wb") as f:
        f.write(header)
        f.write(body)
    return f"Preserved {len(seen)} packed asset(s) ({len(lumps[40][0]) / 1048576.0:.1f} MB) in LUMP_PAKFILE"


def _extract_pakfile_bytes(bsp_path: str) -> bytes:
    """Read raw LUMP_PAKFILE (lump 40) from an existing .bsp if present and > 1 KB."""
    if not bsp_path or not os.path.isfile(bsp_path):
        return b""
    import struct
    try:
        with open(bsp_path, "rb") as f:
            hdr = f.read(1036)
            if len(hdr) < 1036 or hdr[:4] != b"VBSP":
                return b""
            ofs, length, _, _ = struct.unpack_from("<iii4s", hdr, 8 + 40 * 16)
            if length <= 1024 or ofs <= 0:
                return b""
            f.seek(ofs)
            return f.read(length)
    except Exception:
        return b""


def _launch_bsp_in_gmod(bsp_path: str, map_name: str, windowed: bool = True,
                        vis_debug: bool = False, extra_args: str = "-dev -console -novid"):
    """Copy compiled .bsp (and .prt if present) to Garry's Mod maps/ and launch directly into the map."""
    import shutil
    gmod_maps = _find_gmod_maps_dir()
    if not gmod_maps:
        return False, "Garry's Mod `garrysmod/maps` folder not found in Steam libraries."
    dst_bsp = os.path.join(gmod_maps, f"{map_name}.bsp")
    shutil.copy2(bsp_path, dst_bsp)
    prt_src = os.path.splitext(bsp_path)[0] + ".prt"
    if os.path.isfile(prt_src):
        try:
            shutil.copy2(prt_src, os.path.join(gmod_maps, f"{map_name}.prt"))
        except Exception:
            pass

    args = [a for a in (extra_args or "").split() if a]
    if windowed:
        if "-windowed" not in args and "-sw" not in args:
            args.extend(["-windowed", "-noborder"])
    if vis_debug:
        args.extend(["+sv_cheats", "1", "+mat_leafvis", "1"])
    args.extend(["+map", map_name])

    if os.name == "nt":
        steam_exe = shutil.which("steam") or "C:/Program Files (x86)/Steam/steam.exe"
        cmd = [steam_exe, "-applaunch", "4000", *args]
    else:
        steam_exe = shutil.which("steam") or "/usr/bin/steam"
        cmd = [steam_exe, "-applaunch", "4000", *args]

    subprocess.Popen(cmd, start_new_session=True)
    return True, f"Copied {dst_bsp} & launched Garry's Mod: {' '.join(cmd)}"


def _expand_valve_macros(param_str: str, macros: dict) -> list:
    """Expand standard Valve Hammer Expert compile macros ($file, $path, $gamedir, $bspdir, etc.)."""
    import shlex
    out = param_str or ""
    # Replace longest keys first so $gamedir doesn't collide with $game
    for k in sorted(macros.keys(), key=len, reverse=True):
        out = out.replace(k, macros[k])
    try:
        return shlex.split(out, posix=(os.name != "nt"))
    except Exception:
        return [a for a in out.split() if a]


def _format_valve_log_header(exe_display: str, params_list: list) -> str:
    """Format standard Valve Hammer compile log header (Interlopers-compatible)."""
    params_str = " ".join(f'"{p}"' if (" " in p and not p.startswith('"')) else p for p in params_list)
    return (
        "\n** Executing...\n"
        f'** Command: "{exe_display}"\n'
        f"** Parameters: {params_str}\n\n"
    )


def _write_valve_compile_log(vmf_path: str, text: str) -> str:
    """Write standard Valve Hammer `<mapname>.log` next to `<mapname>.vmf`."""
    log_path = os.path.splitext(vmf_path)[0] + ".log"
    try:
        with open(log_path, "w", encoding="utf-8", errors="replace") as f:
            f.write(text)
        return log_path
    except Exception:
        return ""


class HAMMERPP_OT_run_map(bpy.types.Operator):
    bl_idname = "hammerpp.run_map"
    bl_label = "Run Map (F9)"
    bl_description = "Valve Hammer standard Run Map dialog (Normal & Expert modes, vbsp/vvis/vrad, Copy File, .log output, and launch in Garry's Mod)"

    # Valve Hammer Normal vs Expert mode toggle
    expert_mode: bpy.props.BoolProperty(
        name="Expert Mode",
        default=False,
        description="Switch between Valve Hammer Normal Mode (BSP/VIS/RAD radio buttons) and Expert Mode (presets & $macro parameters)",
    )
    compiler_backend: bpy.props.EnumProperty(
        name="Compiler",
        items=[
            ("AUTO", "Valve Source SDK / GMod 64-bit (Auto)", "Uses official Garry's Mod 64-bit vbsp/vvis/vrad when installed; falls back to built-in native compilers"),
            ("GMOD_OFFICIAL", "Garry's Mod 64-bit (vbsp/vvis/vrad.exe)", "Official Source Engine 64-bit compilers (via Wine/Proton on Linux)"),
            ("NATIVE_SOURCE_CORE", "Built-in Native (source_core)", "Built-in native Linux C++20 vbsp/vvis/vrad"),
        ],
        default="AUTO",
    )

    # --- Valve Hammer NORMAL MODE controls (exact Valve spec) ---
    run_bsp: bpy.props.EnumProperty(
        name="Run BSP",
        items=[
            ("NO", "No", "Skip VBSP"),
            ("NORMAL", "Normal", "Standard VBSP geometry & BSP tree compile"),
            ("ONLY_ENTS", "Only entities", "Run VBSP with -onlyents (updates entities without rebuilding geometry)"),
        ],
        default="NORMAL",
    )
    run_vis: bpy.props.EnumProperty(
        name="Run VIS",
        items=[
            ("NO", "No", "Skip VVIS"),
            ("NORMAL", "Normal", "Full VVIS portal visibility compile"),
            ("FAST", "Fast", "Fast VVIS (-fast) quick preview visibility"),
        ],
        default="NORMAL",
    )
    run_rad: bpy.props.EnumProperty(
        name="Run RAD",
        items=[
            ("NO", "No", "Skip VRAD"),
            ("NORMAL", "Normal", "Full VRAD radiosity lighting compile"),
            ("FAST", "Fast", "Fast VRAD (-fast) quick preview lighting"),
        ],
        default="NORMAL",
    )
    hdr_compile: bpy.props.BoolProperty(
        name="HDR (-both)",
        default=False,
        description="Valve Hammer HDR checkbox: Off = standard LDR (-ldr), On = compile both LDR and HDR (-both)",
    )

    # --- Valve Hammer EXPERT MODE configurations & per-tool macro parameters ---
    preset: bpy.props.EnumProperty(
        name="Configurations",
        items=[
            ("DEFAULT", "Default", "Standard VBSP + VVIS + VRAD (-ldr)"),
            ("FAST", "Fast", "VBSP + VVIS (-fast) + VRAD (-ldr -fast)"),
            ("FINAL_LDR", "LDR Final Compile", "VBSP + VVIS + VRAD (-ldr -final -staticproplighting -textureshadows)"),
            ("HDR_ONLY", "HDR Only", "VBSP + VVIS + VRAD (-hdr)"),
            ("HDR_FULL", "HDR Full Compile -final (slow!)", "VBSP + VVIS + VRAD (-both -final)"),
            ("FINAL_HDR", "Full Compile -both -final (staticprop lighting)", "VBSP + VVIS + VRAD (-both -final -staticproplighting -textureshadows)"),
            ("ONLY_ENTS", "Only Entities", "VBSP (-onlyents) + Copy File"),
        ],
        default="DEFAULT",
    )
    bsp_params: bpy.props.StringProperty(
        name="VBSP Params",
        default="-game $gamedir $path/$file",
        description="Valve Expert parameters for $bsp_exe (supports $gamedir, $path, $file, $bspdir)",
    )
    vis_params: bpy.props.StringProperty(
        name="VVIS Params",
        default="-game $gamedir $path/$file",
        description="Valve Expert parameters for $vis_exe",
    )
    rad_params: bpy.props.StringProperty(
        name="VRAD Params",
        default="-ldr -staticproplighting -textureshadows -game $gamedir $path/$file",
        description="Valve Expert parameters for $light_exe",
    )

    # --- Common Valve Hammer Run Map options ---
    extra_args: bpy.props.StringProperty(
        name="Additional Compiler Args",
        default="",
        description="Optional extra flags passed to compilers",
    )
    copy_to_maps: bpy.props.BoolProperty(
        name="Copy BSP to Game Maps ($bspdir)",
        default=True,
        description="Standard Valve Hammer `Copy File $path\\$file.bsp $bspdir\\$file.bsp` step",
    )
    auto_pack: bpy.props.BoolProperty(
        name="Preserve / Auto-Pack Custom Assets (LUMP 40)",
        default=True,
    )
    dont_run_game: bpy.props.BoolProperty(
        name="Don't run the game after compiling",
        default=False,
        description="Standard Valve Hammer checkbox: when checked, compiles & copies BSP without launching Garry's Mod",
    )
    gmod_windowed: bpy.props.BoolProperty(name="Windowed Borderless (-windowed -noborder)", default=True)
    gmod_vis_debug: bpy.props.BoolProperty(
        name="Visleaf Debug Overlay (+sv_cheats 1 +mat_leafvis 1)",
        default=False,
    )
    gmod_args: bpy.props.StringProperty(
        name="Additional game parameters",
        default="-dev -console -allowdebug -novid",
    )
    show_log_when_done: bpy.props.BoolProperty(
        name="Wait for keypress when done compiling (Show Log)",
        default=True,
    )

    # Legacy compatibility flags (used by headless scripts / Ctrl+F9)
    run_vbsp: bpy.props.BoolProperty(name="Run VBSP (compat)", default=True, options={"HIDDEN"})
    run_vvis: bpy.props.BoolProperty(name="Run VVIS (compat)", default=True, options={"HIDDEN"})
    run_vrad: bpy.props.BoolProperty(name="Run VRAD (compat)", default=True, options={"HIDDEN"})
    run_game: bpy.props.BoolProperty(name="Run Game (compat)", default=True, options={"HIDDEN"})

    def invoke(self, context, event):
        return context.window_manager.invoke_props_dialog(self, width=500)

    def draw(self, context):
        layout = self.layout
        top = layout.row(align=True)
        top.prop(self, "compiler_backend", text="")
        top.prop(self, "expert_mode", text="Expert..." if not self.expert_mode else "Normal...", toggle=True)
        gmod_ok = _find_gmod_official_compilers() is not None
        active_lbl = (
            "Active: Valve GMod 64-bit (vbsp/vvis/vrad.exe)"
            if (self.compiler_backend in ("AUTO", "GMOD_OFFICIAL") and gmod_ok)
            else "Active: Built-in Native Linux (source_core vbsp/vvis/vrad)"
        )
        layout.label(text=active_lbl, icon="INFO")

        if not self.expert_mode:
            # Official Valve Hammer Normal Mode layout
            box = layout.box()
            row = box.row(align=True)
            row.label(text="Run BSP:")
            row.prop(self, "run_bsp", expand=True)

            row = box.row(align=True)
            row.label(text="Run VIS:")
            row.prop(self, "run_vis", expand=True)

            row = box.row(align=True)
            row.label(text="Run RAD:")
            row.prop(self, "run_rad", expand=True)

            row = box.row()
            row.prop(self, "hdr_compile")
        else:
            # Official Valve Hammer Expert Mode layout
            box = layout.box()
            box.prop(self, "preset")
            box.separator()
            box.label(text="Macros: $gamedir  $bspdir  $path  $file", icon="INFO")
            box.prop(self, "bsp_params")
            box.prop(self, "vis_params")
            box.prop(self, "rad_params")

        layout.prop(self, "extra_args")
        row_c = layout.row(align=True)
        row_c.prop(self, "copy_to_maps")
        row_c.prop(self, "auto_pack")

        gbox = layout.box()
        gbox.prop(self, "dont_run_game")
        if not self.dont_run_game:
            gbox.prop(self, "gmod_args")
            r2 = gbox.row(align=True)
            r2.prop(self, "gmod_windowed")
            r2.prop(self, "gmod_vis_debug")
        layout.prop(self, "show_log_when_done")

    def execute(self, context):
        st = context.scene.hammerpp
        vmf_path = st.current_vmf_path
        if not vmf_path:
            vmf_path = os.path.join(tempfile.gettempdir(), "hammerpp_untitled.vmf")
        # Always export current scene edits before compiling (Valve Hammer auto-saves VMF on F9)
        vmf_bridge.export_scene_to_vmf(context, vmf_path)

        # Capture any pre-existing LUMP_PAKFILE from sibling .bsp before compiling overwrites it
        bsp_target = os.path.splitext(vmf_path)[0] + ".bsp"
        donor_pak_bytes = _extract_pakfile_bytes(bsp_target) if self.auto_pack else b""

        gmod_comp = None
        if self.compiler_backend == "GMOD_OFFICIAL":
            gmod_comp = _find_gmod_official_compilers()
        elif self.compiler_backend == "AUTO" and not bpy.app.background:
            gmod_comp = _find_gmod_official_compilers()

        exe_ext = ".exe" if os.name == "nt" else ""
        extra = [a for a in self.extra_args.split() if a]
        steps = []  # list of (stage_name, display_exe, params_for_log, full_cmd)
        proc_env = None

        def _win_path(p: str) -> str:
            if os.name == "nt":
                return p
            ap = os.path.abspath(p)
            return f"Z:{ap}" if ap.startswith("/") else ap

        # Resolve effective stage modes from Normal vs Expert mode
        if self.expert_mode:
            eff_bsp = "ONLY_ENTS" if self.preset == "ONLY_ENTS" else ("NORMAL" if self.run_vbsp else "NO")
            eff_vis = "NO" if self.preset == "ONLY_ENTS" else ("FAST" if self.preset == "FAST" else ("NORMAL" if self.run_vvis else "NO"))
            eff_rad = "NO" if self.preset == "ONLY_ENTS" else ("FAST" if self.preset == "FAST" else ("NORMAL" if self.run_vrad else "NO"))
        else:
            eff_bsp = self.run_bsp if self.run_vbsp else "NO"
            eff_vis = self.run_vis if self.run_vvis else "NO"
            eff_rad = self.run_rad if self.run_vrad else "NO"
            if eff_bsp == "ONLY_ENTS":
                eff_vis = "NO"
                eff_rad = "NO"

        if gmod_comp is not None:
            proc_env = os.environ.copy()
            if gmod_comp["wineprefix"]:
                proc_env["WINEPREFIX"] = gmod_comp["wineprefix"]
            proc_env["WINEDEBUG"] = "-all"

            vmf_dir = _win_path(os.path.dirname(os.path.abspath(vmf_path)))
            map_stem = os.path.splitext(os.path.basename(vmf_path))[0]
            game_dir_w = _win_path(gmod_comp["game_dir"])
            bsp_dir_w = _win_path(os.path.join(gmod_comp["game_dir"], "maps"))
            macros = {
                "$bsp_exe": gmod_comp["vbsp"],
                "$vis_exe": gmod_comp["vvis"],
                "$light_exe": gmod_comp["vrad"],
                "$gamedir": game_dir_w,
                "$bspdir": bsp_dir_w,
                "$path": vmf_dir,
                "$file": map_stem,
                "$ext": ".vmf",
            }

            def _add_gmod_step(tool_key: str, flags: list, target_path: str, expert_tpl: str = ""):
                base = [gmod_comp["wine"], gmod_comp[tool_key]] if gmod_comp["wine"] else [gmod_comp[tool_key]]
                if self.expert_mode and expert_tpl.strip() and "$file" in expert_tpl:
                    params = [*flags, *_expand_valve_macros(expert_tpl, macros), *extra]
                else:
                    params = [*flags, "-game", game_dir_w, *extra, _win_path(target_path)]
                steps.append((tool_key, gmod_comp[tool_key], params, [*base, *params]))

            if eff_bsp == "ONLY_ENTS":
                _add_gmod_step("vbsp", ["-onlyents"], vmf_path)
            elif eff_bsp == "NORMAL":
                _add_gmod_step("vbsp", [], vmf_path, self.bsp_params if self.expert_mode else "")

            if eff_vis != "NO":
                vis_flags = ["-fast"] if eff_vis == "FAST" else []
                _add_gmod_step("vvis", vis_flags, bsp_target, self.vis_params if self.expert_mode else "")

            if eff_rad != "NO":
                if self.expert_mode:
                    if self.preset == "FAST":
                        rad_flags = ["-ldr", "-fast"]
                    elif self.preset == "FINAL_LDR":
                        rad_flags = ["-ldr", "-final", "-staticproplighting", "-textureshadows"]
                    elif self.preset == "HDR_ONLY":
                        rad_flags = ["-hdr"]
                    elif self.preset == "HDR_FULL":
                        rad_flags = ["-both", "-final"]
                    elif self.preset == "FINAL_HDR":
                        rad_flags = ["-both", "-final", "-staticproplighting", "-textureshadows"]
                    else:
                        rad_flags = []
                    _add_gmod_step("vrad", rad_flags, bsp_target, self.rad_params)
                else:
                    rad_flags = ["-both"] if self.hdr_compile else ["-ldr"]
                    if eff_rad == "FAST":
                        rad_flags.append("-fast")
                    _add_gmod_step("vrad", rad_flags, bsp_target)
        else:
            def _add_native_step(tool_key: str, flags: list, target_path: str):
                exe_p = os.path.join(_COMPILER_DIR, f"{tool_key}{exe_ext}")
                params = [*flags, *extra, target_path]
                steps.append((tool_key, exe_p, params, [exe_p, *params]))

            if eff_bsp == "ONLY_ENTS":
                _add_native_step("vbsp", ["-onlyents"], vmf_path)
            elif eff_bsp == "NORMAL":
                _add_native_step("vbsp", [], vmf_path)
            if eff_vis != "NO":
                _add_native_step("vvis", ["-fast"] if eff_vis == "FAST" else [], vmf_path)
            if eff_rad != "NO":
                rad_flags = ["-fast"] if eff_rad == "FAST" else (["-both"] if self.hdr_compile else [])
                _add_native_step("vrad", rad_flags, vmf_path)

        if bpy.app.background:
            logs = []
            leaked = False
            for name, disp_exe, params, cmd in steps:
                hdr = _format_valve_log_header(disp_exe, params)
                proc = subprocess.run(cmd, capture_output=True, text=True, env=proc_env)
                logs.append(f"{hdr}{proc.stdout}{proc.stderr}")
                if "**** leaked ****" in proc.stdout:
                    leaked = True
                    # Valve Hammer standard: stop immediately on VBSP leak (never run VVIS/VRAD on leaked map!)
                    break
                if proc.returncode != 0:
                    full_log = "\n".join(logs)
                    st.last_compile_log = full_log
                    _write_valve_compile_log(vmf_path, full_log)
                    st.compile_status = f"Compile FAILED in {name}"
                    self.report({"ERROR"}, f"{name} failed (rc={proc.returncode})")
                    return {"CANCELLED"}
            full_log = "\n".join(logs)
            st.last_compile_log = full_log
            _write_valve_compile_log(vmf_path, full_log)
            if leaked:
                st.compile_status = "Compile stopped: **** LEAKED ****"
                lin_path = os.path.splitext(vmf_path)[0] + ".lin"
                if os.path.exists(lin_path) and sc is not None:
                    pts = sc.load_pointfile(lin_path)
                    grid2d.set_pointfile_points([(p.x, p.y, p.z) for p in pts])
                self.report({"WARNING"}, "Map leaked! Stopped before VVIS/VRAD and auto-loaded pointfile.")
            else:
                st.compile_status = f"Compile OK: {os.path.basename(vmf_path).replace('.vmf', '.bsp')}"
                self.report({"INFO"}, f"Compile succeeded: {bsp_target}")
            return {"FINISHED"}

        # Non-blocking async compile in GUI mode with Valve-standard .log output & status bar
        st.compile_status = "Compiling: starting..."
        st.last_compile_log = f"Valve Hammer Compile Process — {vmf_path}\n"
        show_popup = self.show_log_when_done
        launch_game = (not self.dont_run_game) and self.run_game
        do_copy = self.copy_to_maps
        gmod_windowed = self.gmod_windowed
        gmod_vis_debug = self.gmod_vis_debug
        gmod_args = self.gmod_args
        do_autopack = self.auto_pack
        state_box = {"idx": 0, "proc": None, "logs": [], "leaked": False}

        def _redraw_all():
            for win in bpy.context.window_manager.windows:
                for area in win.screen.areas:
                    area.tag_redraw()

        def _finish_compile(scene_st):
            full_log = "\n".join(state_box["logs"])
            log_file = _write_valve_compile_log(vmf_path, full_log)
            if log_file:
                state_box["logs"].append(f"\n** Wrote compile log: {log_file}")
                full_log = "\n".join(state_box["logs"])
            scene_st.last_compile_log = full_log
            _redraw_all()
            if show_popup:
                try:
                    win = bpy.context.window_manager.windows[0]
                    with bpy.context.temp_override(window=win):
                        bpy.ops.hammerpp.show_compile_log("INVOKE_DEFAULT")
                except Exception:
                    pass

        def _compile_poll():
            scene_st = bpy.context.scene.hammerpp
            if state_box["proc"] is None:
                if state_box["idx"] >= len(steps) or state_box["leaked"]:
                    if state_box["leaked"]:
                        scene_st.compile_status = "Compile STOPPED: **** LEAKED **** (Pointfile loaded)"
                        lin_path = os.path.splitext(vmf_path)[0] + ".lin"
                        if os.path.exists(lin_path) and sc is not None:
                            pts = sc.load_pointfile(lin_path)
                            grid2d.set_pointfile_points([(p.x, p.y, p.z) for p in pts])
                    else:
                        bsp_path = os.path.splitext(vmf_path)[0] + ".bsp"
                        map_name = os.path.splitext(os.path.basename(vmf_path))[0]
                        if do_autopack and os.path.isfile(bsp_path):
                            if donor_pak_bytes:
                                try:
                                    merge_msg = _merge_pakfile_bytes(bsp_path, donor_pak_bytes)
                                    if merge_msg:
                                        state_box["logs"].append(f"\n** Pakfile Preservation: {merge_msg}")
                                except Exception as exc:
                                    state_box["logs"].append(f"\nPakfile merge failed: {exc}")
                            try:
                                from ..tools import bsp_autopacker
                                pack_msg = bsp_autopacker.auto_pack_bsp(vmf_path, bsp_path)
                                state_box["logs"].append(f"\n** Auto-Packer: {pack_msg}")
                            except Exception as exc:
                                state_box["logs"].append(f"\nAuto-Pack failed: {exc}")
                        if do_copy and os.path.isfile(bsp_path):
                            import shutil
                            gmod_maps = _find_gmod_maps_dir()
                            if gmod_maps:
                                dst_bsp = os.path.join(gmod_maps, f"{map_name}.bsp")
                                state_box["logs"].append(_format_valve_log_header("Copy File", [bsp_path, dst_bsp]))
                                try:
                                    shutil.copy2(bsp_path, dst_bsp)
                                    prt_src = os.path.splitext(bsp_path)[0] + ".prt"
                                    if os.path.isfile(prt_src):
                                        shutil.copy2(prt_src, os.path.join(gmod_maps, f"{map_name}.prt"))
                                except Exception as exc:
                                    state_box["logs"].append(f"Copy File failed: {exc}")
                        scene_st.compile_status = f"Compile OK: {map_name}.bsp"
                        if launch_game and os.path.isfile(bsp_path):
                            try:
                                ok, msg = _launch_bsp_in_gmod(
                                    bsp_path, map_name,
                                    windowed=gmod_windowed,
                                    vis_debug=gmod_vis_debug,
                                    extra_args=gmod_args,
                                )
                                state_box["logs"].append(_format_valve_log_header("steam.exe", ["-applaunch", "4000", "+map", map_name]) + msg)
                                if ok:
                                    scene_st.compile_status = f"Launched in Garry's Mod: {map_name}"
                                else:
                                    scene_st.compile_status = f"Compile OK (GMod not found): {map_name}.bsp"
                            except Exception as exc:
                                state_box["logs"].append(f"Launch game failed: {exc}")
                    _finish_compile(scene_st)
                    return None
                name, disp_exe, params, cmd = steps[state_box["idx"]]
                scene_st.compile_status = f"Compiling: {name.upper()}..."
                _redraw_all()
                state_box["proc"] = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=proc_env)
                return 0.1

            proc = state_box["proc"]
            rc = proc.poll()
            if rc is None:
                return 0.1

            out, err = proc.communicate()
            name, disp_exe, params, _cmd = steps[state_box["idx"]]
            hdr = _format_valve_log_header(disp_exe, params)
            log_chunk = f"{hdr}{out}{err}"
            print(log_chunk)
            state_box["logs"].append(log_chunk)
            scene_st.last_compile_log = "\n".join(state_box["logs"])
            if "**** leaked ****" in out:
                state_box["leaked"] = True
                state_box["logs"].append("\n** Map LEAKED! Stopping compile before VVIS/VRAD (Valve Hammer standard).")
            state_box["proc"] = None
            if rc != 0:
                scene_st.compile_status = f"Compile FAILED in {name.upper()} (rc={rc})"
                _finish_compile(scene_st)
                return None
            state_box["idx"] += 1
            return 0.05

        bpy.app.timers.register(_compile_poll, first_interval=0.05)
        self.report({"INFO"}, "Compiling map in background (Valve Hammer standard — see Compile Process Window)...")
        return {"FINISHED"}


class HAMMERPP_OT_compile_and_play_gmod(bpy.types.Operator):
    """1-Click Fast Compile + Copy BSP + Launch directly into Garry's Mod (Ctrl+F9)."""
    bl_idname = "hammerpp.compile_and_play_gmod"
    bl_label = "Compile & Play in Garry's Mod (Ctrl+F9)"
    bl_description = "Quickly compile the current map (VBSP Normal + VVIS Fast + VRAD Fast), copy .bsp to $bspdir, and launch directly into Garry's Mod"

    def execute(self, context):
        return bpy.ops.hammerpp.run_map(
            "EXEC_DEFAULT",
            expert_mode=False,
            run_bsp="NORMAL",
            run_vis="FAST",
            run_rad="FAST",
            hdr_compile=False,
            copy_to_maps=True,
            auto_pack=True,
            dont_run_game=False,
            gmod_windowed=True,
            gmod_vis_debug=False,
            show_log_when_done=False,
        )


CLASSES = (
    HAMMERPP_OT_check_problems,
    HAMMERPP_OT_load_pointfile,
    HAMMERPP_OT_unload_pointfile,
    HAMMERPP_OT_copy_compile_log,
    HAMMERPP_OT_show_compile_log,
    HAMMERPP_OT_run_map,
    HAMMERPP_OT_compile_and_play_gmod,
)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)


def unregister():
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
