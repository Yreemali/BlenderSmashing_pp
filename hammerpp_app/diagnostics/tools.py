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


class HAMMERPP_OT_show_compile_log(bpy.types.Operator):
    bl_idname = "hammerpp.show_compile_log"
    bl_label = "Compile Process Window"
    bl_description = "Display vbsp / vvis / vrad compile output log"

    def invoke(self, context, event):
        return context.window_manager.invoke_props_dialog(self, width=640)

    def draw(self, context):
        layout = self.layout
        st = context.scene.hammerpp
        layout.label(text=st.compile_status or "Compile Output", icon="CONSOLE")
        box = layout.box()
        col = box.column(align=True)
        lines = (st.last_compile_log or "(No compile log yet)").splitlines()
        for ln in lines[-28:]:
            col.label(text=ln)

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


class HAMMERPP_OT_run_map(bpy.types.Operator):
    bl_idname = "hammerpp.run_map"
    bl_label = "Run Map (F9)"
    bl_description = "Compile map with vbsp, vvis, vrad and optionally launch directly in Garry's Mod (F9)"

    compiler_backend: bpy.props.EnumProperty(
        name="Compiler Backend",
        items=[
            ("AUTO", "Auto (GMod Official 64-bit if installed)", "Uses official Garry's Mod 64-bit vbsp/vvis/vrad (full shadows, 3D skybox, static props, physics) when installed; falls back to native C++20 compilers"),
            ("GMOD_OFFICIAL", "Garry's Mod Official 64-bit (Proton/Wine)", "Full Source Engine vbsp.exe + vvis.exe + vrad.exe (authentic lighting, shadows, 3D skybox, prop_static)"),
            ("NATIVE_SOURCE_CORE", "Native Linux Built-in (source_core)", "Fast built-in clean-room C++20 vbsp/vvis/vrad"),
        ],
        default="AUTO",
    )
    preset: bpy.props.EnumProperty(
        name="Compile Preset",
        items=[
            ("DEFAULT", "Default (Full LDR + Prop Lighting)", "Normal VBSP + VVIS + VRAD (-ldr -staticproplighting -textureshadows)"),
            ("FAST", "Fast (Quick Test)", "Fast VVIS (-fast) + Fast VRAD (-ldr -fast)"),
            ("FINAL_LDR", "Final LDR (Production)", "Full compile with -ldr -final -staticproplighting -textureshadows"),
            ("FINAL_HDR", "Final HDR (Expert)", "Full compile with -both -final -staticproplighting -textureshadows"),
            ("ONLY_ENTS", "Entities Only", "Re-embed updated entities without rebuilding BSP/VIS/RAD"),
        ],
        default="DEFAULT",
    )
    run_vbsp: bpy.props.BoolProperty(name="Run VBSP", default=True)
    smart_hint: bpy.props.BoolProperty(
        name="Smart Auto-Hint Visleaf Optimizer (-smarthint)",
        description="Analyze walls/rooflines in C++20 vbsp to inject optimal visleaf split planes & .prt portals",
        default=True,
    )
    smart_optimize_compile: bpy.props.BoolProperty(
        name="Smart Map Optimize at Compile Time (Non-Destructive)",
        description="Apply Auto-func_detail, Global NODRAW, Adaptive Lightmaps, Prop Fade & Cleaner ONLY to the compiled copy (editor map stays untouched)",
        default=False,
    )
    run_vvis: bpy.props.BoolProperty(name="Run VVIS", default=True)
    run_vrad: bpy.props.BoolProperty(name="Run VRAD", default=True)
    extra_args: bpy.props.StringProperty(
        name="Extra Expert Args",
        default="",
        description="Optional extra flags passed to compilers (e.g. -final -staticproplighting)",
    )
    auto_pack: bpy.props.BoolProperty(name="Auto-Pack Custom Assets into BSP (LUMP 40)", default=True)
    run_game: bpy.props.BoolProperty(name="Launch Map in Garry's Mod after compile", default=True)
    gmod_windowed: bpy.props.BoolProperty(name="Windowed Borderless (-windowed -noborder)", default=True)
    gmod_vis_debug: bpy.props.BoolProperty(
        name="Visleaf Debug Overlay in GMod (+mat_leafvis 1)",
        description="Automatically enables sv_cheats 1 and mat_leafvis 1 in Garry's Mod to inspect hint/visleaf cuts live",
        default=False,
    )
    gmod_args: bpy.props.StringProperty(name="GMod Launch Args", default="-dev -console -novid")
    show_log_when_done: bpy.props.BoolProperty(name="Show Compile Log Window", default=True)

    def invoke(self, context, event):
        return context.window_manager.invoke_props_dialog(self, width=460)

    def draw(self, context):
        layout = self.layout
        layout.prop(self, "compiler_backend")
        layout.prop(self, "preset")
        col = layout.column(align=True)
        col.prop(self, "run_vbsp")
        col.prop(self, "smart_hint")
        col.prop(self, "smart_optimize_compile")
        col.prop(self, "run_vvis")
        col.prop(self, "run_vrad")
        layout.prop(self, "extra_args")
        layout.prop(self, "auto_pack")
        layout.separator()
        box = layout.box()
        box.prop(self, "run_game")
        if self.run_game:
            box.prop(self, "gmod_windowed")
            box.prop(self, "gmod_vis_debug")
            box.prop(self, "gmod_args")
        layout.prop(self, "show_log_when_done")

    def execute(self, context):
        st = context.scene.hammerpp
        vmf_path = st.current_vmf_path
        if not vmf_path:
            vmf_path = os.path.join(tempfile.gettempdir(), "hammerpp_untitled.vmf")
        if self.smart_optimize_compile:
            from ..tools import smart_optimizer
            opt_vmf = os.path.splitext(vmf_path)[0] + "_optimized.vmf"
            smart_optimizer.export_optimized_vmf_non_destructive(context, opt_vmf)
            vmf_path = opt_vmf
        else:
            # Always export current scene edits (including newly placed hints/brushes) before compiling!
            vmf_bridge.export_scene_to_vmf(context, vmf_path)

        # Capture any pre-existing LUMP_PAKFILE from sibling .bsp before compiling overwrites it
        existing_bsp = os.path.splitext(vmf_path)[0] + ".bsp"
        donor_pak_bytes = _extract_pakfile_bytes(existing_bsp) if self.auto_pack else b""

        gmod_comp = None
        if self.compiler_backend == "GMOD_OFFICIAL":
            gmod_comp = _find_gmod_official_compilers()
        elif self.compiler_backend == "AUTO" and not bpy.app.background:
            gmod_comp = _find_gmod_official_compilers()

        exe_ext = ".exe" if os.name == "nt" else ""
        extra = [a for a in self.extra_args.split() if a]
        steps = []
        proc_env = None

        if gmod_comp is not None:
            proc_env = os.environ.copy()
            if gmod_comp["wineprefix"]:
                proc_env["WINEPREFIX"] = gmod_comp["wineprefix"]
            proc_env["WINEDEBUG"] = "-all"

            def _win_path(p: str) -> str:
                if os.name == "nt":
                    return p
                ap = os.path.abspath(p)
                return f"Z:{ap}" if ap.startswith("/") else ap

            def _gmod_cmd(tool_key: str, flags: list, target_path: str) -> list:
                base = [gmod_comp["wine"], gmod_comp[tool_key]] if gmod_comp["wine"] else [gmod_comp[tool_key]]
                return [*base, *flags, "-game", _win_path(gmod_comp["game_dir"]), _win_path(target_path)]

            bsp_target = os.path.splitext(vmf_path)[0] + ".bsp"
            if self.preset == "ONLY_ENTS":
                steps.append(("vbsp", _gmod_cmd("vbsp", ["-onlyents", *extra], vmf_path)))
            else:
                if self.run_vbsp:
                    steps.append(("vbsp", _gmod_cmd("vbsp", [*extra], vmf_path)))
                if self.run_vvis:
                    vis_flags = ["-fast"] if self.preset == "FAST" else []
                    steps.append(("vvis", _gmod_cmd("vvis", [*vis_flags, *extra], bsp_target)))
                if self.run_vrad:
                    if self.preset == "FAST":
                        rad_flags = ["-ldr", "-fast"]
                    elif self.preset == "FINAL_LDR":
                        rad_flags = ["-ldr", "-final", "-staticproplighting", "-textureshadows"]
                    elif self.preset == "FINAL_HDR":
                        rad_flags = ["-both", "-final", "-staticproplighting", "-textureshadows"]
                    else:
                        rad_flags = ["-ldr", "-staticproplighting", "-textureshadows"]
                    steps.append(("vrad", _gmod_cmd("vrad", [*rad_flags, *extra], bsp_target)))
        else:
            if self.preset == "ONLY_ENTS":
                steps.append(("vbsp", [os.path.join(_COMPILER_DIR, f"vbsp{exe_ext}"), "-onlyents", *extra, vmf_path]))
            else:
                if self.run_vbsp:
                    bsp_flags = ["-smarthint"] if self.smart_hint else []
                    steps.append(("vbsp", [os.path.join(_COMPILER_DIR, f"vbsp{exe_ext}"), *bsp_flags, *extra, vmf_path]))
                if self.run_vvis:
                    vis_flags = ["-fast"] if self.preset == "FAST" else []
                    steps.append(("vvis", [os.path.join(_COMPILER_DIR, f"vvis{exe_ext}"), *vis_flags, *extra, vmf_path]))
                if self.run_vrad:
                    rad_flags = (
                        ["-fast"] if self.preset == "FAST"
                        else (["-both", "-final", "-staticproplighting", "-textureshadows"] if self.preset == "FINAL_HDR" else [])
                    )
                    steps.append(("vrad", [os.path.join(_COMPILER_DIR, f"vrad{exe_ext}"), *rad_flags, *extra, vmf_path]))

        if bpy.app.background:
            logs = []
            leaked = False
            for name, cmd in steps:
                proc = subprocess.run(cmd, capture_output=True, text=True)
                logs.append(f"=== {name.upper()} (rc={proc.returncode}) ===\n{proc.stdout}{proc.stderr}")
                if "**** leaked ****" in proc.stdout:
                    leaked = True
                if proc.returncode != 0:
                    st.last_compile_log = "\n".join(logs)
                    st.compile_status = f"Compile FAILED in {name}"
                    self.report({"ERROR"}, f"{name} failed (rc={proc.returncode})")
                    return {"CANCELLED"}
            st.last_compile_log = "\n".join(logs)
            if leaked:
                st.compile_status = "Compile finished with LEAK!"
                lin_path = os.path.splitext(vmf_path)[0] + ".lin"
                if os.path.exists(lin_path) and sc is not None:
                    pts = sc.load_pointfile(lin_path)
                    grid2d.set_pointfile_points([(p.x, p.y, p.z) for p in pts])
                self.report({"WARNING"}, "Map compiled with LEAK! Pointfile auto-loaded.")
            else:
                st.compile_status = f"Compile OK: {os.path.basename(vmf_path).replace('.vmf', '.bsp')}"
                self.report({"INFO"}, f"Compile succeeded: {os.path.splitext(vmf_path)[0]}.bsp")
            return {"FINISHED"}

        # Non-blocking async compile in GUI mode with live status bar + popup log window
        st.compile_status = "Compiling: starting..."
        st.last_compile_log = f"Compiling {vmf_path}...\n"
        show_popup = self.show_log_when_done
        launch_game = self.run_game
        gmod_windowed = self.gmod_windowed
        gmod_vis_debug = self.gmod_vis_debug
        gmod_args = self.gmod_args
        do_autopack = self.auto_pack
        state_box = {"idx": 0, "proc": None, "logs": [], "leaked": False}

        def _redraw_all():
            for win in bpy.context.window_manager.windows:
                for area in win.screen.areas:
                    area.tag_redraw()

        def _compile_poll():
            scene_st = bpy.context.scene.hammerpp
            if state_box["proc"] is None:
                if state_box["idx"] >= len(steps):
                    scene_st.last_compile_log = "\n".join(state_box["logs"])
                    if state_box["leaked"]:
                        scene_st.compile_status = "Compile LEAK! (Pointfile loaded)"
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
                                        state_box["logs"].append(f"=== PAKFILE PRESERVATION ===\n{merge_msg}")
                                except Exception as exc:
                                    state_box["logs"].append(f"Pakfile merge failed: {exc}")
                            try:
                                from ..tools import bsp_autopacker
                                pack_msg = bsp_autopacker.auto_pack_bsp(vmf_path, bsp_path)
                                state_box["logs"].append(f"=== AUTO-PACKER ===\n{pack_msg}")
                                scene_st.last_compile_log = "\n".join(state_box["logs"])
                            except Exception as exc:
                                state_box["logs"].append(f"Auto-Pack failed: {exc}")
                                scene_st.last_compile_log = "\n".join(state_box["logs"])
                        scene_st.compile_status = f"Compile OK: {map_name}.bsp"
                        if launch_game and os.path.isfile(bsp_path):
                            try:
                                ok, msg = _launch_bsp_in_gmod(
                                    bsp_path, map_name,
                                    windowed=gmod_windowed,
                                    vis_debug=gmod_vis_debug,
                                    extra_args=gmod_args,
                                )
                                state_box["logs"].append(f"=== GARRY'S MOD IN-GAME PREVIEW ===\n{msg}")
                                scene_st.last_compile_log = "\n".join(state_box["logs"])
                                if ok:
                                    scene_st.compile_status = f"Launched in Garry's Mod: {map_name}"
                                else:
                                    scene_st.compile_status = f"Compile OK (GMod not found): {map_name}.bsp"
                            except Exception as exc:
                                state_box["logs"].append(f"Launch game failed: {exc}")
                                scene_st.last_compile_log = "\n".join(state_box["logs"])
                    _redraw_all()
                    if show_popup:
                        try:
                            win = bpy.context.window_manager.windows[0]
                            with bpy.context.temp_override(window=win):
                                bpy.ops.hammerpp.show_compile_log("INVOKE_DEFAULT")
                        except Exception:
                            pass
                    return None
                name, cmd = steps[state_box["idx"]]
                scene_st.compile_status = f"Compiling: {name.upper()}..."
                _redraw_all()
                state_box["proc"] = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=proc_env)
                return 0.1

            proc = state_box["proc"]
            rc = proc.poll()
            if rc is None:
                return 0.1

            out, err = proc.communicate()
            name = steps[state_box["idx"]][0]
            log_chunk = f"=== {name.upper()} (rc={rc}) ===\n{out}{err}"
            print(log_chunk)
            state_box["logs"].append(log_chunk)
            scene_st.last_compile_log = "\n".join(state_box["logs"])
            if "**** leaked ****" in out:
                state_box["leaked"] = True
            state_box["proc"] = None
            if rc != 0:
                scene_st.compile_status = f"Compile FAILED in {name.upper()} (rc={rc})"
                _redraw_all()
                if show_popup:
                    try:
                        win = bpy.context.window_manager.windows[0]
                        with bpy.context.temp_override(window=win):
                            bpy.ops.hammerpp.show_compile_log("INVOKE_DEFAULT")
                    except Exception:
                        pass
                return None
            state_box["idx"] += 1
            return 0.05

        bpy.app.timers.register(_compile_poll, first_interval=0.05)
        self.report({"INFO"}, "Compiling map in background (see status bar / Compile Process Window)...")
        return {"FINISHED"}


class HAMMERPP_OT_compile_and_play_gmod(bpy.types.Operator):
    """1-Click Fast Compile + Auto-Copy BSP + Launch directly into Garry's Mod (Ctrl+F9)."""
    bl_idname = "hammerpp.compile_and_play_gmod"
    bl_label = "Compile & Play in Garry's Mod (Ctrl+F9)"
    bl_description = "Quickly compile the current map (vbsp -smarthint + vvis -fast + vrad -fast), copy .bsp to Garry's Mod maps/, and launch directly into the map"

    def execute(self, context):
        return bpy.ops.hammerpp.run_map(
            "EXEC_DEFAULT",
            preset="FAST",
            run_vbsp=True,
            smart_hint=True,
            run_vvis=True,
            run_vrad=True,
            auto_pack=True,
            run_game=True,
            gmod_windowed=True,
            gmod_vis_debug=False,
            show_log_when_done=False,
        )


CLASSES = (
    HAMMERPP_OT_check_problems,
    HAMMERPP_OT_load_pointfile,
    HAMMERPP_OT_unload_pointfile,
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
