# -*- coding: utf-8 -*-
"""
SEP sea-map generator -- runs INSIDE the Unreal Editor (UnrealEditor-Cmd -ExecutePythonScript).

Design (per user 2026-11-08): the map is ONLY a spawn platform + a sea surface.
Resource nodes are delivered through the milestone system, NOT placed as actors here.

2026-11-09 v2 -- platform polish:
  * the spawn pad is no longer a single scaled cube; it is built as a small offshore
    outpost: hull block -> main deck -> perimeter lip -> railing posts -> a pier with
    support columns -> a beacon tower with a lit lamp -> a few crates.
  * a custom map-picker icon (512x512 PNG, drawn in pure python) is imported to
    /SEP/UI/T_SeaIcon so USEPGameInstanceModule can point MapIcon at it.

Everything is spawned from /Engine/BasicShapes, so no new static meshes are required
and the whole thing stays cookable inside the mod's own Content folder.

Saves the world to /SEP/Maps/SeaLevel (== Mods/SEP/Content/Maps/SeaLevel.umap).
Sea level is z=0, 1 metre == 100 uu.
"""
import math
import os

# ★11-28 03:39 VOID_MODE 地形版：build_ocean 内部旧海床(平平面/实心盒/散布石头)跳过开关
_OCEAN_SKIP_SEABED = False
import struct
import zlib

import unreal

MAP_SAVE_PATH = "/SEP/Maps/SeaLevel"   # content-asset path, NOT a filesystem path
ICON_DIR = "/SEP/UI"
ICON_NAME = "T_SeaIcon"

UU = 100.0   # 1 metre in unreal units (cm)

# 海图整体上移 1km。所有 spawn 的 Z 统一加这个值；C++ 侧 SEPEnvironment.h 的高度常量
# 必须同步 +100000uu，否则可见海面与碰撞海床会错开。
Z_OFFSET_M = 1000.0


def log(m):
    unreal.log_warning("[gen_sea_map] " + str(m))


# --------------------------------------------------------------------------- #
# asset helpers
# --------------------------------------------------------------------------- #
def _is_material(asset):
    try:
        return isinstance(asset, (unreal.Material, unreal.MaterialInstanceConstant))
    except Exception:
        return False


def _find_named_material(keywords, label):
    """Best-effort lookup of a vanilla material instance by name keyword."""
    try:
        reg = unreal.AssetRegistryHelpers.get_asset_registry()
        ads = reg.get_assets_by_class(unreal.TopLevelAssetPath("/Script/Engine.MaterialInstanceConstant"))
    except Exception as e:
        log("WARN: registry scan failed for %s: %s" % (label, e))
        return None
    for ad in ads or []:
        name = str(ad.asset_name).lower()
        if any(k in name for k in keywords):
            try:
                loaded = unreal.EditorAssetLibrary.load_asset(str(ad.object_path))
            except Exception:
                continue
            if _is_material(loaded):
                log("%s material found: %s" % (label, ad.object_path))
                return loaded
    log("NOTE: no %s material found, using default" % label)
    return None


def find_water_material():
    """Return the first water-like Material/MaterialInstance asset, or None."""
    try:
        reg = unreal.AssetRegistryHelpers.get_asset_registry()
    except Exception as e:
        log("WARN: no asset registry: " + str(e))
        reg = None
    candidates_dirs = [
        "/Game/FactoryGame/Environment/Water",
        "/Game/FactoryGame/Environment",
        "/FactoryGame/Environment/Water",
        "/FactoryGame/Environment",
        "/Game/FactoryGame",
    ]
    for d in candidates_dirs:
        try:
            assets = unreal.EditorAssetLibrary.list_assets(d, recursive=True)
        except Exception:
            continue
        for a in assets:
            low = a.lower()
            if "water" in low or "ocean" in low or "sea" in low:
                loaded = unreal.EditorAssetLibrary.load_asset(a)
                if _is_material(loaded):
                    log("water material found: " + a)
                    return loaded
    if reg is not None:
        for cls in ("/Script/Engine.Material", "/Script/Engine.MaterialInstanceConstant"):
            try:
                ads = reg.get_assets_by_class(unreal.TopLevelAssetPath(cls))
            except Exception as e:
                log("WARN: get_assets_by_class failed for " + cls + ": " + str(e))
                continue
            for ad in ads or []:
                low = ad.asset_name.lower()
                if "water" in low or "ocean" in low or "sea" in low:
                    loaded = unreal.EditorAssetLibrary.load_asset(str(ad.object_path))
                    if _is_material(loaded):
                        log("water material found (registry): " + str(ad.object_path))
                        return loaded
    return None


# --------------------------------------------------------------------------- #
# explicit material assets (2026-11-09)
#   The old keyword scan picked up M_FrackingWater (a particle flipbook material)
#   for the ocean and found nothing usable for the deck, so the platform rendered
#   with engine defaults. Point at the real vanilla assets instead.
# --------------------------------------------------------------------------- #
DECK_MAT_CANDIDATES = [
    "/Game/FactoryGame/Buildable/Building/Foundation/ConcreteSet/MI_Foundation_Concrete",
    "/Game/FactoryGame/Buildable/Building/Foundation/GripMetal/MI_GripMetal_Foundation",
    "/Game/FactoryGame/Buildable/-Shared/Material/MI_Factory_01",
]
PIER_MAT_CANDIDATES = [
    "/Game/FactoryGame/Buildable/Building/Foundation/GripMetal/MI_GripMetal_Foundation",
    "/Game/FactoryGame/Buildable/-Shared/Material/MI_Factory_01",
]
WATER_MAT_CANDIDATES = [
    # ★★2026-11-15 实测海面又是蓝白噪点：本工程 FactoryGame.uproject 未启用 Water 插件，
    #   OceanWater_Inst 等 Water 材质运行时拿不到 WaterInfoTexture -> 采样垃圾 -> 噪点，故
    #   一律不可用。这里只留「不依赖 Water 插件」的简单半透明蓝材质作兜底；真正用的是
    #   create_sep_ocean_material() 自包含材质（main() 优先取它，永不噪点、永不黑屏）。
    "/Game/FactoryGame/World/Environment/Water/Material/MI_Water_Translucent",
    "/Game/FactoryGame/World/Environment/Water/Material/MI_Lake_Blue_01",
]

# ★★2026-11-10 换成原版自己的水面网格。
#   一手（probe_water_gt.log）：
#     WaterPlane              = 24 顶点 / 12 三角形，包围盒 256cm（不是 1m！）
#     WaterPlaneUnderSide_01  = 同尺寸，原版**自带的水面下表面**
#   原版 BP_Water 就是这么搭的：WaterSurface(WaterPlane) + WaterPlaneUnderSide_01。
#   之前我们用 /Engine/BasicShapes/Plane + 自己绕 Pitch 翻 180° 造下表面，
#   是本轮之前的临时替代品，换成原版网格后下表面法线天然朝下，不用翻转。
WATER_SURFACE_MESH = "/Game/FactoryGame/World/Environment/Water/Mesh/WaterPlane"
WATER_UNDERSIDE_MESH = "/Game/FactoryGame/World/Environment/Water/Mesh/WaterPlaneUnderSide_01"
WATER_MESH_SIZE_M = 2.56        # 上面两个网格的实际边长（256cm）


def _load_first_material(sql_paths, label):
    for p in sql_paths:
        try:
            if unreal.EditorAssetLibrary.does_asset_exist(p):
                a = unreal.EditorAssetLibrary.load_asset(p)
                if _is_material(a):
                    log("%s material -> %s" % (label, p))
                    return a
                log("NOTE: %s is not a material: %s" % (label, p))
        except Exception as e:
            log("WARN: %s lookup failed for %s: %r" % (label, p, e))
    log("NOTE: no %s material found, using the mesh default" % label)
    return None


# --------------------------------------------------------------------------- #
# icon (pure-python PNG, then imported as a Texture2D)
# --------------------------------------------------------------------------- #
def _lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def _draw_icon_rows(size=512):
    """Return list of bytearray rows (RGBA) for the map-picker icon."""
    sky_top = (26, 84, 140)
    sky_horizon = (176, 216, 236)
    sea_near = (36, 112, 150)
    sea_far = (8, 30, 50)
    horizon = int(size * 0.586)          # ~300
    sun_cx, sun_cy, sun_r = int(size * 0.26), int(size * 0.20), int(size * 0.16)

    rows = []
    for y in range(size):
        row = bytearray()
        for x in range(size):
            if y < horizon:
                t = y / float(horizon)
                r, g, b = _lerp(sky_top, sky_horizon, t)
                # soft sun glow (additive)
                dx, dy = x - sun_cx, y - sun_cy
                d2 = dx * dx + dy * dy
                if d2 < (sun_r * 2) ** 2:
                    k = max(0.0, 1.0 - (d2 ** 0.5) / (sun_r * 2.0)) ** 2
                    r = min(255, int(r + 150 * k))
                    g = min(255, int(g + 130 * k))
                    b = min(255, int(b + 70 * k))
            else:
                t = (y - horizon) / float(max(1, size - horizon))
                r, g, b = _lerp(sea_near, sea_far, t)
                # wave crests: three sine bands, fading with distance
                for k, base in enumerate((0.09, 0.20, 0.34)):
                    yb = horizon + (size - horizon) * base
                    amp = 3.0 + k * 2.0
                    wob = amp * math.sin(x / float(size) * 6.28318 * (1.5 + k) + k)
                    if abs(y - (yb + wob)) < 1.4 + k * 0.5:
                        a = 0.30 - k * 0.06
                        r = int(r + (255 - r) * a)
                        g = int(g + (255 - g) * a)
                        b = int(b + (255 - b) * a)
            row += bytes(((r & 255), (g & 255), (b & 255), 255))
        rows.append(row)

    def fill_rect(x0, y0, x1, y1, color, alpha=1.0):
        for yy in range(max(0, y0), min(size, y1)):
            row = rows[yy]
            for xx in range(max(0, x0), min(size, x1)):
                i = xx * 4
                if alpha >= 0.999:
                    row[i:i + 3] = bytes(color)
                else:
                    for c in range(3):
                        row[i + c] = int(row[i + c] + (color[c] - row[i + c]) * alpha)

    def fill_circle(cx, cy, radius, color, alpha=1.0):
        r2 = radius * radius
        for yy in range(max(0, cy - radius), min(size, cy + radius + 1)):
            row = rows[yy]
            for xx in range(max(0, cx - radius), min(size, cx + radius + 1)):
                if (xx - cx) ** 2 + (yy - cy) ** 2 <= r2:
                    i = xx * 4
                    if alpha >= 0.999:
                        row[i:i + 3] = bytes(color)
                    else:
                        for c in range(3):
                            row[i + c] = int(row[i + c] + (color[c] - row[i + c]) * alpha)

    hull_top = int(size * 0.645)
    deck_h = int(size * 0.022)
    px0, px1 = int(size * 0.255), int(size * 0.745)

    # pilings under the platform (drawn first, platform covers the tops)
    for cx in (int(size * 0.32), int(size * 0.43), int(size * 0.57), int(size * 0.68)):
        fill_rect(cx - 4, hull_top + deck_h, cx + 4, int(size * 0.90), (18, 28, 38), 0.95)

    # hull: trapezoid (row by row narrowing)
    hull_bottom = int(size * 0.795)
    hull_col = (52, 70, 88)
    hull_line = (78, 100, 120)
    for yy in range(hull_top + deck_h, hull_bottom):
        t = (yy - (hull_top + deck_h)) / float(max(1, hull_bottom - (hull_top + deck_h)))
        half = int((px1 - px0) * 0.5 * (1.0 - 0.28 * t))
        cx = (px0 + px1) // 2
        row = rows[yy]
        plating = ((yy - hull_top) % 16) < 2
        col = hull_line if plating else hull_col
        for xx in range(cx - half, cx + half):
            if 0 <= xx < size:
                row[xx * 4:xx * 4 + 3] = bytes(col)

    # deck slab + lip
    fill_rect(px0 - 6, hull_top - deck_h, px1 + 6, hull_top + 2, (62, 78, 92))
    fill_rect(px0 - 6, hull_top - deck_h, px1 + 6, hull_top - deck_h + 2, (128, 148, 164))

    # factory blocks on the deck (reads as "a factory built on the sea")
    body, roof = (92, 110, 126), (158, 176, 192)
    for bx0, bw, bh in ((int(size * 0.285), int(size * 0.095), int(size * 0.100)),
                        (int(size * 0.585), int(size * 0.100), int(size * 0.082)),
                        (int(size * 0.410), int(size * 0.070), int(size * 0.062))):
        fill_rect(bx0, hull_top - deck_h - bh, bx0 + bw, hull_top - deck_h, body)
        fill_rect(bx0, hull_top - deck_h - bh, bx0 + bw, hull_top - deck_h - bh + 3, roof)
        # window strip
        fill_rect(bx0 + 4, hull_top - deck_h - bh + 10,
                  bx0 + bw - 4, hull_top - deck_h - bh + 14, (198, 216, 228), 0.65)
    # chimney
    fill_rect(int(size * 0.315), hull_top - deck_h - int(size * 0.165),
              int(size * 0.315) + 9, hull_top - deck_h - int(size * 0.100), (120, 138, 154))

    # beacon tower + lamp
    tw_cx = (px0 + px1) // 2
    fill_rect(tw_cx - 5, hull_top - int(size * 0.115), tw_cx + 5, hull_top - deck_h, (78, 96, 112))
    fill_circle(tw_cx, hull_top - int(size * 0.125), 11, (255, 206, 92))
    fill_circle(tw_cx, hull_top - int(size * 0.125), 22, (255, 210, 110), 0.22)

    # railing posts along the deck
    for xx in range(px0, px1 + 1, max(8, (px1 - px0) // 14)):
        fill_rect(xx, hull_top - int(size * 0.045), xx + 3, hull_top - deck_h, (150, 168, 182), 0.9)

    return rows


def _write_png(path, rows):
    height = len(rows)
    width = len(rows[0]) // 4

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    raw = bytearray()
    for row in rows:
        raw.append(0)
        raw.extend(row)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as fh:
        fh.write(png)
    return path


def make_map_icon(png_path):
    """Draw the icon PNG and import it as /SEP/UI/T_SeaIcon. Returns asset path or None."""
    try:
        rows = _draw_icon_rows(512)
        _write_png(png_path, rows)
        log("icon png written: %s (%d bytes)" % (png_path, os.path.getsize(png_path)))
    except Exception as e:
        log("ERROR: could not render icon png: %r" % e)
        return None

    try:
        unreal.EditorAssetLibrary.make_directory(ICON_DIR)
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", png_path)
        task.set_editor_property("destination_path", ICON_DIR)
        task.set_editor_property("destination_name", ICON_NAME)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    except Exception as e:
        log("ERROR: icon import failed: %r" % e)
        return None

    asset_path = "%s/%s" % (ICON_DIR, ICON_NAME)
    if not unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        log("ERROR: icon asset missing after import: " + asset_path)
        return None
    try:
        tex = unreal.EditorAssetLibrary.load_asset(asset_path)
        if tex is not None:
            tex.set_editor_property("srgb", True)
            tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
            unreal.EditorAssetLibrary.save_loaded_asset(tex)
    except Exception as e:
        log("WARN: could not tune icon texture settings: %r" % e)
    log("icon imported -> %s" % asset_path)
    return asset_path


# --------------------------------------------------------------------------- #
# map building blocks
# --------------------------------------------------------------------------- #
def _spawn(shape, label, loc_m, scale_m, rot=(0.0, 0.0, 0.0), material=None,
           mesh_path=None):
    """Spawn a StaticMeshActor.

    loc_m / scale_m are in METRES (converted to uu here) so the layout below reads naturally.
    mesh_path overrides the default /Engine/BasicShapes/<shape> mesh (used for the
    vanilla water planes, which are 256cm rather than 1m).
    """
    actor = unreal.EditorLevelLibrary.spawn_actor_from_class(
        unreal.StaticMeshActor,
        unreal.Vector(loc_m[0] * UU, loc_m[1] * UU, (loc_m[2] + Z_OFFSET_M) * UU),
        unreal.Rotator(rot[0], rot[1], rot[2]))
    if actor is None:
        raise RuntimeError("spawn failed: " + label)
    mesh = unreal.EditorAssetLibrary.load_asset(mesh_path or ("/Engine/BasicShapes/" + shape))
    comp = actor.get_editor_property("static_mesh_component")
    comp.set_editor_property("static_mesh", mesh)
    actor.set_actor_scale3d(unreal.Vector(scale_m[0], scale_m[1], scale_m[2]))
    if material is not None:
        try:
            comp.set_material(0, material)
        except Exception as e:
            log("WARN: material on %s failed: %s" % (label, e))
    actor.set_actor_label(label)
    return actor


def _spawn_actor(cls, label, loc_m, rot=(0.0, 0.0, 0.0)):
    """Spawn a plain actor (no mesh) at a location given in METRES."""
    actor = unreal.EditorLevelLibrary.spawn_actor_from_class(
        cls,
        unreal.Vector(loc_m[0] * UU, loc_m[1] * UU, (loc_m[2] + Z_OFFSET_M) * UU),
        unreal.Rotator(rot[0], rot[1], rot[2]))
    if actor is None:
        raise RuntimeError("spawn failed: " + label)
    actor.set_actor_label(label)
    return actor


def _try_set(obj, prop, value, label):
    """set_editor_property with a loud-but-non-fatal failure."""
    try:
        obj.set_editor_property(prop, value)
        log("  %s.%s = %r" % (label, prop, value))
        return True
    except Exception as e:
        log("  WARN: %s.%s could not be set: %r" % (label, prop, e))
        return False


def _tag(actor, name):
    """Stamp a tag so the SEP C++ environment subsystem can find our lights at runtime."""
    try:
        actor.set_editor_property("tags", [unreal.Name(name)])
    except Exception as e:
        log("WARN: tag %s on %s failed: %s" % (name, getattr(actor, "get_actor_label", lambda: "?")(), e))


# --------------------------------------------------------------------------- #
# lighting / sky / post process
#   A blank UE5 map has NO lights at all -- the level renders pure black while
#   the HUD still draws (that was the 2026-11-09 "全黑" bug).
#   The recipe below is the standard UE5 daylight set: sun + sky atmosphere +
#   real-time-capture sky light + height fog, plus an unbound post process
#   volume that re-enables auto exposure.
#   NOTE: this project ships r.DefaultFeature.AutoExposure=False (the vanilla
#   game fixes exposure with its own post process). Without a PPV our map would
#   render at exposure 1.0 no matter how bright the sun is, so the PPV below is
#   what actually makes the scene readable.
# --------------------------------------------------------------------------- #
def build_lighting():
    ok = []
    sun = None
    skylight = None

    # --- sun: movable directional light, 45 deg elevation --------------------
    # _spawn_actor -> unreal.Rotator(roll, pitch, yaw). We want pitch = -45 deg
    # (elevation 45 deg, light pointing DOWN). Passing (-45, 25, 0) earlier put
    # pitch=+25 -> sun sank below the horizon -> all-black world. Correct tuple:
    # (roll=0, pitch=-45, yaw=0).
    try:
        sun = _spawn_actor(unreal.DirectionalLight, "SEP_Sun",
                           (0.0, 0.0, 20000.0), rot=(0.0, -45.0, 0.0))
        comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
        comp.set_mobility(unreal.ComponentMobility.MOVABLE)
        # ★★★2026-11-10 光照单位修正（本轮核心）。
        #   一手证据（probe_sun.log，实测本工程）：
        #     r.LightUnits                                             = 0   -> 无单位光照
        #     r.DefaultFeature.AutoExposure                            = 0   -> 固定曝光
        #     Config/DefaultEngine.ini:409  r.DefaultFeature.AutoExposure=False
        #   之前这里填 100000（那是 lux **物理**光照的量级），在无单位体系下等于
        #   比原版亮几万倍。为了压住它只能强开 AutoExposure + 极端 histogram 参数，
        #   后果就是用户看到的「Smart 相机视角白茫茫一片」，以及白色线框（建造全息 /
        #   净空盒描边）在纯白背景上彻底看不见。
        #   现在填回 UE 方向光的经典日光基准 3.14159，与原版白天的量级一致。
        _try_set(comp, "intensity", 3.14159, "sun")
        _try_set(comp, "atmosphere_sun_light", True, "sun")
        _try_set(comp, "cast_shadows", True, "sun")
        _tag(sun, "SEPEnvSun")
        ok.append("sun")
    except Exception as e:
        log("ERROR: sun failed: %r" % e)

    # --- atmospheres ---------------------------------------------------------
    try:
        atmo = _spawn_actor(unreal.SkyAtmosphere, "SEP_SkyAtmosphere", (0.0, 0.0, 0.0))
        # The default TransformMode IS PlanetTopAtAbsoluteWorldOrigin, but pin it
        # explicitly: with that mode the camera is always near the planet centre
        # and the sky renders correctly. Any other mode can leave the entire sky
        # black once the player wanders far from the origin. Guarded so a name
        # difference in a UE build never aborts the whole map generation.
        try:
            atmoc = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
            _try_set(atmoc, "transform_mode",
                     unreal.SkyAtmosphereTransformMode.PLANET_TOP_AT_ABSOLUTE_WORLD_ORIGIN,
                     "atmosphere")
            # ★★11-28 06:09 肥鱼方案：地平线白雾是 SkyAtmosphere Mie 散射远处堆积。
            #   Mie + Rayleigh Scattering Scale 一起压小 → 远处白雾淡掉，海面露出来。
            for pname, val in [("mie_scattering_scale", 0.02),
                               ("rayleigh_scattering_scale", 0.05)]:
                try:
                    atmoc.set_editor_property(pname, val)
                    log("  atmosphere %s = %.3f" % (pname, val))
                except Exception as e2:
                    log("  WARN: atmosphere %s: %r" % (pname, e2))
        except Exception as e:
            log("  WARN: atmosphere.transform_mode could not be set: %r" % e)
        ok.append("atmosphere")
    except Exception as e:
        log("ERROR: sky atmosphere failed: %r" % e)

    # --- sky light (real time capture from the atmosphere) -------------------
    try:
        sl = _spawn_actor(unreal.SkyLight, "SEP_SkyLight", (0.0, 0.0, 20000.0))
        slc = sl.get_component_by_class(unreal.SkyLightComponent)
        slc.set_mobility(unreal.ComponentMobility.MOVABLE)
        _try_set(slc, "real_time_capture", True, "skylight")
        # 天光同样是无单位：原版白天约 1.0。之前填 2.0 偏亮，一并回到原版量级。
        _try_set(slc, "intensity", 1.0, "skylight")
        _tag(sl, "SEPEnvSky")
        skylight = sl
        ok.append("skylight")
    except Exception as e:
        log("ERROR: sky light failed: %r" % e)

    # --- 原版 BP_Sky_Sphere：不再试用 --------------------------------
    # ★★2026-11-10 实测崩溃，已撤除，不要再加回来：
    #   手动 spawn /Game/FactoryGame/World/Environment/DayNight/BP_Sky_Sphere_C
    #   再把 m_sun_light / m_sky_light 指过去，游戏一进图就 AV 崩：
    #     Crash: AFGSkySphere::BeginPlay()  FGSkySphere.cpp:273
    #     Callstack: ULightComponent::SetIntensity -> FConfigCacheIni::Find
    #                reading 0x20
    #   原因：AFGSkySphere 有自己的 BeginPlay 前置条件（它指望在**原版关卡**里
    #   被配套的 WorldSettings / 组件初始化流程创建出来），我们只是在地图里
    #   摆一个裸 actor 再硬塞引用，它的内部状态是空的，BeginPlay 里立刻踩空。
    #   用户也明确要求「所有涉及原版的东西一个都不动」，所以这里只保留我们自己的
    #   定向光 + 天光 + 大气 + 雾，不再去碰原版天空球。
    ok.append("skysphere(skipped: crashes vanilla BeginPlay)")

    # --- height fog: hides the far edge of the 4 km ocean plane --------------
    #   ★★2026-11-16 修「海面泛白」（用户实测）：①density 0.02 太浓 —— 半透明海面
    #   默认吃雾散射（inscattering），灰白雾罩在海面上就是一片白霜；降到 0.005，
    #   近处海面透亮，远处照常由雾吞掉 40km 边缘；②雾色从默认灰白改成海天蓝，
    #   残余的远景雾读作「天际线大气」而不是白雾。
    try:
        fog = _spawn_actor(unreal.ExponentialHeightFog, "SEP_HeightFog", (0.0, 0.0, 0.0))
        fc = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
        _try_set(fc, "fog_density", 0.005, "fog")
        _try_set(fc, "fog_height_falloff", 0.15, "fog")
        # ★2026-11-16 属性名一手核对（ExponentialHeightFogComponent.h:43）：
        #   新版叫 FogInscatteringLuminance（旧 FogInscatteringColor 已 DEPRECATED），
        #   Python 侧是 fog_inscattering_luminance。设成海天蓝，远景雾读作大气而非白雾。
        _try_set(fc, "fog_inscattering_luminance",
                 unreal.LinearColor(0.50, 0.65, 0.80, 1.0), "fog")
        ok.append("fog")
    except Exception as e:
        log("ERROR: height fog failed: %r" % e)

    # --- post process volume ------------------------------------------------
    # ★★★2026-11-10：这里**不再覆盖自动曝光**。
    #
    # 历史（已作废）：为了让 100000 lux 的太阳不爆白，这里曾经强行把曝光改成
    # histogram + min 0.001 / max 100 + speed 20。那套参数是「拿眼睛适应去硬压
    # 一个过亮场景」，代价是 Smart! 的 SceneCapture 预览不走同样的适应 ->
    # 左下角相机画面白茫茫一片，白色线框（建造全息 / 净空盒描边）也被白背景吃掉。
    #
    # 现在照抄原版：工程默认 r.DefaultFeature.AutoExposure=0（固定曝光），
    # 太阳强度也回到无单位量级（3.14159），所以这里保持 PPV 的曝光 override 全关，
    # 画面亮度和原版一致，也就不会再白。
    #
    # PPV 本身还要留着 —— C++（USEPEnvironmentSubsystem::AttachOutlinePostProcess）
    # 会往上挂原版描边后处理材质 PPI_OutlineHologram，那是建造全息 / 拆除高亮的载体。
    try:
        ppv = _spawn_actor(unreal.PostProcessVolume, "SEP_PostProcess", (0.0, 0.0, 0.0))
        _try_set(ppv, "unbound", True, "ppv")
        settings = ppv.get_editor_property("settings")
        # 明确把曝光 override 关掉（默认就是 False，这里显式写一遍防误改）。
        for flag in ("override_auto_exposure_method",
                     "override_auto_exposure_min_brightness",
                     "override_auto_exposure_max_brightness",
                     "override_auto_exposure_bias",
                     "override_auto_exposure_speed_up",
                     "override_auto_exposure_speed_down"):
            _try_set(settings, flag, False, "ppv")
        ppv.set_editor_property("settings", settings)
        ok.append("postprocess")
    except Exception as e:
        log("ERROR: post process volume failed: %r" % e)

    log("lighting built: " + ", ".join(ok) if ok else "lighting FAILED")
    return bool(ok)


def _spawn_mesh(mesh, label, loc_m, rot=(0.0, 0.0, 0.0)):
    """Spawn a StaticMeshActor from an arbitrary loaded StaticMesh (e.g. a real foundation)."""
    actor = unreal.EditorLevelLibrary.spawn_actor_from_class(
        unreal.StaticMeshActor,
        unreal.Vector(loc_m[0] * UU, loc_m[1] * UU, (loc_m[2] + Z_OFFSET_M) * UU),
        unreal.Rotator(rot[0], rot[1], rot[2]))
    if actor is None:
        raise RuntimeError("spawn failed: " + label)
    comp = actor.get_editor_property("static_mesh_component")
    comp.set_editor_property("static_mesh", mesh)
    actor.set_actor_label(label)
    return actor


def _find_foundation_mesh():
    """Locate the vanilla *plain* foundation StaticMesh ("地基（1米）", FICSIT default).

    User 2026-11-09: the spawn platform must use the DEFAULT "地基（1米）" foundation
    (FICSIT grey panel), which is the first of the 5 vanilla foundation types
    (FICSIT地基 / 混凝土地基 / 网纹金属地基 / 镀层混凝土地基 / 柏油地基).
    The previous version guessed by keyword and picked a PILLAR / the concrete skin.

    The 8x1 mesh is the square 8m x 8m tile, so scaling it down to 4m x 4m keeps a
    1:1 footprint (no texture stretch). Explicit paths first; a guarded scan is the
    last resort and refuses pillars/ramps/stairs/pipes/corners.
    """
    def _load(p):
        try:
            a = unreal.EditorAssetLibrary.load_asset(p)
        except Exception:
            return None
        return a if isinstance(a, unreal.StaticMesh) else None

    EXPLICIT = [
        # ★2026-11-09 修正：FICSIT 系列只有 8x1 / 8x2 / 8x4 长条板，没有 8x8 正方
        #   网格。之前首选 8x1 长条再缩放成 4x4，宽度被拉 4 倍 -> 面板纹理碎成黑白
        #   斑块（用户截图）。改用最接近正方的 8x4（8m×4m），并按原生尺寸平铺、不
        #   缩放，纹理才像素级正确。
        "/Game/FactoryGame/Buildable/Building/Foundation/FicsitSet/SM_Foundation_FicsitSet_8x4_01",
        "/Game/FactoryGame/Buildable/Building/Foundation/ConcreteSet/Meshes/SM_Foundation_Concrete_8x4",
        # 次选：8x2（更扁的长条，仍比 8x1 好）
        "/Game/FactoryGame/Buildable/Building/Foundation/FicsitSet/SM_Foundation_FicsitSet_8x2_01",
        "/Game/FactoryGame/Buildable/Building/Foundation/ConcreteSet/Meshes/SM_Foundation_Concrete_8x2",
    ]
    for p in EXPLICIT:
        m = _load(p)
        if m is not None:
            log("foundation mesh -> %s" % p)
            return m

    # Guarded scan fallback -- never accept pillars/ramps/stairs/pipes/corners.
    EXCLUDE = ("pillar", "ramp", "stair", "pipe", "corner", "inverted", "concave",
               "convex", "quarter", "frame", "beam", "wall", "catwalk", "down",
               "double", "middle", "edge", "step", "half")
    try:
        reg = unreal.AssetRegistryHelpers.get_asset_registry()
        for ad in (reg.get_assets_by_class(
                unreal.TopLevelAssetPath("/Script/Engine.StaticMesh")) or []):
            p = str(ad.object_path)
            low = p.lower()
            if ("foundation" in low and "sm_foundation" in low
                    and not any(x in low for x in EXCLUDE)):
                m = _load(p)
                if m is not None:
                    log("foundation mesh (scan) -> %s" % p)
                    return m
    except Exception as e:
        log("WARN: foundation registry scan failed: %s" % e)
    log("NOTE: no flat foundation mesh found")
    return None


_FND_BASE = None


def _get_foundation_base():
    """Cache the vanilla FGBuildableFoundation C++ base class."""
    global _FND_BASE
    if _FND_BASE is None:
        try:
            _FND_BASE = unreal.load_class(None, "/Script/FactoryGame.FGBuildableFoundation")
        except Exception as e:
            log("WARN: could not load FGBuildableFoundation base: %s" % e)
    return _FND_BASE


def _is_foundation_class(cls):
    """判定 cls 是否为 FGBuildableFoundation 的子类。

    ★★2026-11-10 真因修复（这就是「出生点地基材质错乱」的根）：
      原来写的是 unreal.SystemLibrary.class_is_child_of(cls, base)，
      但 **这个函数在本引擎版本里根本不存在** —— 实测抛
      `AttributeError: type object 'SystemLibrary' has no attribute 'class_is_child_of'`。
      外面套着 try/except 就把异常吞成 False，于是：
        · 类其实加载成功了（load_class 返回 BlueprintGeneratedClass）
        · 甚至能 spawn 出来
        · 却被判成「不是地基」→ 正路永远走不通 → 每轮都降级到拉伸网格
      现在改成手动上溯 UClass 父类链（用 get_super_class），不依赖任何可能缺失的 API。
    """
    base = _get_foundation_base()
    if base is None or cls is None:
        return False
    try:
        target = base.get_name()          # "FGBuildableFoundation"
    except Exception:
        return False
    cur = cls
    for _ in range(64):                    # 父类链深度保护，防意外死循环
        if cur is None:
            return False
        try:
            if cur.get_name() == target:
                return True
        except Exception:
            return False
        # get_super_class 是 UE Python 的常规名；个别版本叫 get_super_struct，都试一下
        nxt = None
        for meth in ("get_super_class", "get_super_struct"):
            fn = getattr(cur, meth, None)
            if callable(fn):
                try:
                    nxt = fn()
                    break
                except Exception:
                    continue
        if nxt is None:
            return False
        cur = nxt
    return False


def _find_foundation_buildable_class():
    """Locate the vanilla FICSIT 8x2 foundation BUILDABLE class (real foundation,
    not just the mesh) so the spawn platform is part of the build system and the
    build gun's holographic blueprint projection appears on it.

    User 2026-11-09: the platform must use the vanilla build method (real FICSIT
    8x2 foundations, 8 m x 2 m footprint, 2 m thick, native scale). A decorative
    StaticMeshActor gives no snap surface -> the projection is erased.
    """
    def _load_cls(p):
        # 蓝图要用 generated_class 的 `_C` 路径才能 load_class 成 UClass；
        # 两种写法都试一遍，避免因为漏/多一个 _C 就整条正路失败（那正是本次 bug 的成因）。
        cands = [p]
        cands.append(p[:-2] if p.endswith("_C") else p + "_C")
        for cand in cands:
            try:
                cls = unreal.load_class(None, cand)
                if cls is not None:
                    return cls
            except Exception:
                continue
        return None

    # ★2026-11-10 修复「出生点地基材质错乱」：
    #   原来写的是 `/Foundation/FicsitSet/Build_Foundation_FicsitSet_8x2.…_C` —— 这个路径
    #   **在引擎里根本不存在**：FICSIT 基础地基没有 FicsitSet/ 这一层子目录，类名也不带
    #   "FicsitSet"。load_class 必然返回 None → 降级到 _build_platform_mesh() 的装饰网格路径
    #   → 网格被非等比缩放（sxy=1.562 / sz=0.391）铺平成 4m×1m 板，FICSIT 面板的贴图/线条
    #   全部拉伸错位，玩家看到的就是「地基材质不对」。
    #   真实路径取自 foundation_meshes.txt（引擎资产注册表扫描结果，非猜测）：
    #     /Game/FactoryGame/Buildable/Building/Foundation/Build_Foundation_8x2_01
    #     /Game/FactoryGame/Buildable/Building/Foundation/Build_Foundation_8x4_01
    #   注意它们在 Foundation/ 根目录下，不在 FicsitSet/ 里。
    EXPLICIT = [
        "/Game/FactoryGame/Buildable/Building/Foundation/Build_Foundation_8x2_01.Build_Foundation_8x2_01_C",
        "/Game/FactoryGame/Buildable/Building/Foundation/Build_Foundation_8x4_01.Build_Foundation_8x4_01_C",
    ]
    for p in EXPLICIT:
        cls = _load_cls(p)
        if cls is None:
            continue
        if _is_foundation_class(cls):
            log("foundation buildable class -> " + p)
            return cls
        # ★2026-11-10：EXPLICIT 是**白名单路径**（已对引擎资产注册表核过），
        #   类能加载成功就够用了；类型判定只是额外保险，绝不能因为它失败就放弃正路
        #   （上一版就是被一个不存在的 API 判定挡死，白瞎了正确路径）。
        log("NOTE: explicit class loaded but type check inconclusive -> use it anyway: " + p)
        return cls

    # Scoped registry scan: any vanilla 8x2 foundation blueprint under the Foundation
    # folder. Avoids hard-coding the exact asset name (never guess paths).
    # ★2026-11-10：原条件是 `"ficsit" in low and "8x2" in low` —— 永远匹配不到，因为
    #   真实资产名是 `Build_Foundation_8x2_01`（不含 ficsit）。改成按 build_foundation+8x2 匹配，
    #   顺带允许 Concrete/Metal 等变体做兜底（它们同样是 FGBuildableFoundation 子类）。
    try:
        for d in ("/Game/FactoryGame/Buildable/Building/Foundation",):
            for a in (unreal.EditorAssetLibrary.list_assets(d, recursive=True) or []):
                low = str(a).lower()
                if "build_foundation" in low and "8x2" in low and "ramp" not in low:
                    bp = unreal.EditorAssetLibrary.load_asset(a)
                    if bp is None:
                        continue
                    gen = getattr(bp, "generated_class", None)
                    cls = gen() if callable(gen) else None
                    if cls is not None and _is_foundation_class(cls):
                        log("foundation buildable class (scan) -> " + str(a))
                        return cls
    except Exception as e:
        log("WARN: foundation class scan failed: %s" % e)
    log("NOTE: no vanilla 8x2 foundation buildable class found")
    return None


def build_platform(foundation_cls=None, foundation_mesh=None):
    """Lay the spawn platform from REAL FICSIT 8x2 foundations (vanilla build method).

    Only real foundations are part of the build system, so the build gun's
    holographic blueprint projection shows on the platform. Decorative static-mesh
    slabs (the old approach) give no snap surface -> projection erased.
    """
    if foundation_cls is None:
        foundation_cls = _find_foundation_buildable_class()
    if foundation_cls is not None:
        _build_platform_real(foundation_cls)
        return
    # Last resort: decorative mesh slabs (build-gun hologram will NOT work).
    log("WARN: real foundation class unavailable -> decorative mesh slabs (no hologram)")
    _build_platform_mesh(foundation_mesh)


def _build_platform_real(foundation_cls):
    # ★★2026-11-10：不再用 probe 的 get_actor_bounds() 算尺寸。
    #   实测（diag_fnd_class.log）：刚 spawn 的原版 foundation buildable 在编辑器里
    #   bounds 返回 extent=(128,128,128) —— 那是「网格还没构造出来」的默认值，
    #   拿它算间距会铺成 256cm 一块的碎砖（正是截图里那种花掉的效果）。
    #   改用 Satisfactory 地基的固定标准尺寸：Foundation_8x2 = 8m x 8m，厚 2m
    #   => 800 x 800 x 200 cm；actor 原点在几何中心。
    Lx, Ly, Lz = 800.0, 800.0, 200.0
    poz, pez = 0.0, 100.0

    # 只 spawn 一个探针做日志记录（真实尺寸仍以常量 800x800x200 为准）
    probe = unreal.EditorLevelLibrary.spawn_actor_from_class(
        foundation_cls, unreal.Vector(0.0, 0.0, 0.0))
    if probe is not None:
        try:
            po, e = probe.get_actor_bounds(False)
            log("probe bounds (ignored, buildable mesh not built yet): extent=%.0f,%.0f,%.0f"
                % (abs(e.x), abs(e.y), abs(e.z)))
        except Exception:
            pass
        try:
            unreal.EditorLevelLibrary.destroy_actor(probe)
        except Exception:
            pass

    # Seat the foundation TOP at +0.5 m (matches PlayerStart at z=1.5 m), native
    # thickness (2 m), no scaling -> vanilla FICSIT 8x2 look + build-gun hologram.
    TOP_CM = 50.0
    base_z = TOP_CM - (poz + pez) + Z_OFFSET_M * UU   # actor origin so top surface == TOP_CM + 1km
    # 5 x 3 块 8m 地基 = 40m x 24m 平台（对齐截图里原版手铺那片的比例）
    # ★2026-11-10 用户定：默认出生点要在 **5x5 平台的正中心**。
    #   原来是 5x3（40x24m）的偏心矩形，改成 5x5 = 40x40m 正方形，
    #   此时 (0,0) 恰好是第 3 行第 3 列那块的正中，出生点就落在几何中心上。
    NX, NY = 5, 5
    made = 0
    for i in range(NX):
        for j in range(NY):
            x = (i - (NX - 1) / 2.0) * Lx
            y = (j - (NY - 1) / 2.0) * Ly
            a = unreal.EditorLevelLibrary.spawn_actor_from_class(
                foundation_cls, unreal.Vector(x, y, base_z))
            if a is not None:
                a.set_actor_label("SEP_Found_%d_%d" % (i, j))
                made += 1
    log("platform: %d/%d real FICSIT 8x2 foundations (native %.0fx%.0fx%.0f cm, top +0.5m, %.0f x %.0f m)"
        % (made, NX * NY, Lx, Ly, Lz, NX * Lx / UU, NY * Ly / UU))


def _build_platform_mesh(foundation_mesh):
    if foundation_mesh is None:
        for i in (-2, -1, 0, 1, 2):
            for j in (-2, -1, 0, 1, 2):
                _spawn("Cube", "SEP_Found_%d_%d" % (i, j), (i * 4, j * 4, 0.0), (4, 4, 1))
        log("platform: 5x5 cube fallback placed")
        return
    probe = _spawn_mesh(foundation_mesh, "SEP_Found_probe", (0.0, 0.0, 0.0))
    po, e = probe.get_actor_bounds(False)
    pex, pey, pez, poz = abs(e.x), abs(e.y), abs(e.z), po.z
    unreal.EditorLevelLibrary.destroy_actor(probe)
    TARGET_FULL_CM = 400.0
    TARGET_THICK_CM = 100.0
    sxy = TARGET_FULL_CM / max(1e-3, 2.0 * max(pex, pey))
    sz = TARGET_THICK_CM / max(1e-3, 2.0 * pez)
    spacing_x = 2.0 * pex * sxy
    spacing_y = 2.0 * pey * sxy
    base_z = 50.0 - (poz + pez) * sz
    GRID = 5
    half = GRID // 2
    for i in range(-half, half + 1):
        for j in range(-half, half + 1):
            actor = _spawn_mesh(foundation_mesh, "SEP_Found_%d_%d" % (i, j),
                                (i * spacing_x / UU, j * spacing_y / UU, base_z / UU))
            actor.set_actor_scale3d(unreal.Vector(sxy, sxy, sz))
    log("platform: %dx%d 4m slab fallback (no hologram)" % (GRID, GRID))


def _load_seabed_material():
    # ★2026-11-10 用户要求「海底也走原版」。
    #   原来这里用的是 MI_Foundation_Concrete —— 那是**建筑地基的水泥材质**，
    #   铺在 60m 水下完全不对（灰白一片，像水泥地而不是海床）。
    #   换成原版世界里真实海底用的岩石材质：路径是对 /Game/FactoryGame/World/Environment
    #   做 AssetRegistry 全扫拿到的（MI_SeaRock_* 属于 SeaRock 组，就是原版海里的岩底），
    #   不是凭印象写的。
    cands = [
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Material/MI_SeaRock_01_02",
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Material/MI_SeaRock_03",
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Material/MI_SeaRockTest",
    ]
    return _load_first_material(cands, "seabed")


# --------------------------------------------------------------------------- #
# self-contained SEP materials (2026-11-15)
#   The vanilla Water-plugin ocean materials (OceanWater_Inst etc.) sample a
#   WaterInfoTexture that is only produced by a live AWaterZone at runtime.
#   This project does NOT enable the Water plugin (FactoryGame.uproject, grep
#   -ic water = 0), so that texture is never initialised -> the material reads
#   garbage -> the "blue-white noise" the user keeps seeing. We therefore build
#   our own materials that depend on NOTHING external: no textures, no Water
#   simulation, no plugin. They can never go noisy or black.
# --------------------------------------------------------------------------- #
def _mexpr(mat, cls, x=0, y=0, **kv):
    """在材质上建一个表达式节点。

    用 MaterialEditingLibrary.create_material_expression（传类，不是实例）。
    不要回退到读 mat.expressions —— UE5 里它是 protected，读会抛异常，
    之前就是这里失败导致整个材质回退成原版 MI_Water_Translucent。
    """
    e = unreal.MaterialEditingLibrary.create_material_expression(mat, cls, int(x), int(y))
    if e is None:
        raise RuntimeError("create_material_expression returned None for %s" % cls)
    for k, v in kv.items():
        e.set_editor_property(k, v)
    return e


def _wire(src, out_idx, dst, in_name):
    """把 src 的输出连到 dst 的输入。

    dst 是材质 -> connect_material_property；dst 是节点 -> connect_material_expressions。
    不用读 protected 的 FExpressionInput，也不用已废弃的实例方法。
    """
    # 材质属性名固定就这几个（Python 枚举是大写 MP_BASE_COLOR 这种）；节点输入名是 a/b/input 等，不会撞。
    MATERIAL_PROPS = {"base_color", "opacity", "roughness", "metallic", "emissive_color",
                      "normal", "world_position_offset", "ambient_occlusion"}
    if in_name in MATERIAL_PROPS:
        prop = getattr(unreal.MaterialProperty, "MP_" + in_name.upper(), None)
        if prop is None:
            raise RuntimeError("unknown material property: " + in_name)
        # UE5.6 第二个参数是输出名字符串（不是 int 索引）；这些节点都只有默认输出，传 ""。
        unreal.MaterialEditingLibrary.connect_material_property(src, "", prop)
    else:
        # ★★11-28 04:43 记忆 11-24 08:05 关键发现：这个 UE 的节点连线 API
        #   输入名必须传空串 ""（"a"/"b"/"input" 全返回 False 静默失败！）。
        #   之前所有 Sine 波纹连线都因具体引脚名失败 → 波纹没算出来 → 纯黑。
        ok = unreal.MaterialEditingLibrary.connect_material_expressions(src, "", dst, "")
        if not ok:
            log("WARN: node link failed src=%s dst=%s in=%s" %
                (src.get_name() if src else "?", dst.get_name() if dst else "?", in_name))


def _fresh_material(asset_name):
    """Delete any stale copy, then create a brand-new empty Material at /SEP/Materials.

    Always recreated (not reused) so a broken earlier attempt can never linger.
    Returns the Material, or None on failure.
    """
    asset_path = "/SEP/Materials/" + asset_name
    try:
        if unreal.EditorAssetLibrary.does_asset_exist(asset_path):
            unreal.EditorAssetLibrary.delete_asset(asset_path)
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        mat = tools.create_asset(asset_name, "/SEP/Materials", unreal.Material,
                                 unreal.MaterialFactoryNew())
        return mat
    except Exception as e:
        log("WARN: material create failed (%s): %r" % (asset_name, e))
        return None


def _reuse_existing_material(path):
    """★★2026-11-29 铁律：海面材质是**手工资产**（1.0.0 原版 OceanWater_Inst 的材质实例），
    map 生成只许**读取**，绝不许 delete_asset + 重建。
    11-28 就是这里 delete/重建，把本来正常的深蓝波纹海面搞成纯色→纯黑，用户明确骂过。
    存在就返回，不存在返回 None（调用方走兜底候选）。"""
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        m = unreal.EditorAssetLibrary.load_asset(path)
        if m is not None:
            log("ocean material -> REUSE existing %s (never rebuild)" % path)
            return m
    log("WARN: %s not found (refuse to rebuild; caller will fallback)" % path)
    return None


def create_sep_ocean_material():
    """深墨蓝 + 程序化密集波纹海面（2026-11-24 照原版基准图重写）。

    原版海面：深墨蓝近黑底 + 密集细碎波纹 + 天光流向亮斑 + 油亮高光。
    纯色 Unlit 做不到 ⇒ 用 WorldPosition.XY + Time + 多层 Sine 程序化生成，
    不依赖 Water 插件（本工程没启用，原版水材质会噪点/全黑）。
    节点模式同 MI_SEP_Caustics（已验证能 cook，不崩）。
    """
    # ★★★2026-11-26 用户"不能做成这种蓝色"：Unlit 常量蓝**夜里也照样亮蓝**、而且没有任何
    #   天空/太阳/月亮/云反射 —— 这就是"塑料蓝"的根源。优先走 build_ocean_mat_v2.py 的
    #   Lit PBR 版（原版 SmallWaves/LargeWaves 法线 + Fresnel + SkyLight 环境反射 +
    #   DirectionalLight 镜面高光）；那条路失败才回落到下面的旧 Unlit 逻辑，
    #   保证 genmap 永远不会因为材质而中断。
    # ★★11-28 04:04 用户要「最初黑噪点海面改成波纹流动」：走下面的 Unlit 程序化波纹
    #   （纯黑底+灰白 Time 滚动波纹），跳过 PBR 路径。PBR 依赖光照，纯黑底会连波纹一起黑。
    # ★★11-28 04:27 改回 PBR：Unlit 程序 Sine 在 200km 大平面上浮点精度丢失→波纹算不出→纯黑。
    #   PBR 用原版波浪法线贴图(真实贴图采样,不受大坐标精度影响)+Time滚动=可靠动态波纹。
    #   deep 纯黑底但 sky/refl 保持中等，让波纹反光可见。
    # ★★11-28 04:42 从全盘记忆找到 11-24 08:05 最初版原始配方：
    #   灰黑底 (0.035,0.045,0.055) + 波纹亮斑 (0.16,0.18,0.20)，
    #   双空串连线(输入名传"")，Unlit 程序化双层 Sine + Time 滚动。
    #   走 Unlit 波纹路径（下面），不用 PBR。
    # ★★11-28 06:18 回到 PBR 路径：Unlit 0.0348+0.35 渲染成纯白（引脚/默认材质问题）。
    #   PBR 深墨蓝是 04:08 截图验证过能显示海面的配置。
    _reuse = _reuse_existing_material("/SEP/Materials/MI_SEP_Ocean")
    if _reuse is not None:
        return _reuse
    _USE_PBR_OCEAN = True
    if _USE_PBR_OCEAN:
        try:
            import sys as _sys, os as _os
            _here = _os.path.dirname(_os.path.abspath(__file__))
            if _here not in _sys.path:
                _sys.path.insert(0, _here)
            import build_ocean_mat_v2 as _oc2
            # ★11-28 06:18 深墨蓝（群里最初版观感）+ 原版波浪法线动态，04:08 验证过能显示
            _mat = _oc2.build_ocean(
                "MI_SEP_Ocean",
                deep=(0.006, 0.020, 0.028),    # 深墨蓝近黑
                sky=(0.075, 0.135, 0.165),     # 天光
                refl=(0.11, 0.18, 0.22),       # 波纹反光
                rough=0.055, opacity=0.90, under=False)
            if _mat is not None:
                log("ocean material -> Lit PBR (build_ocean_mat_v2)")
                return _mat
        except Exception as _e:
            log("WARN: lit ocean path failed, fallback to unlit: %r" % _e)

    try:
        mat = _fresh_material("MI_SEP_Ocean")
        if mat is None:
            return None
        mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
        mat.set_editor_property("two_sided", True)

        # ---- 世界坐标 XY（海面是 200km 大平面，用真实 cm 坐标做波纹频率）----
        wp = _mexpr(mat, unreal.MaterialExpressionWorldPosition, -1200, 0)
        mx = _mexpr(mat, unreal.MaterialExpressionComponentMask, -1050, -100)
        mx.set_editor_property("r", True)
        my = _mexpr(mat, unreal.MaterialExpressionComponentMask, -1050, 150)
        my.set_editor_property("g", True)
        _wire(wp, 0, mx, "input")
        _wire(wp, 0, my, "input")

        # ---- 第一层波纹：低频大浪 ----
        fx1 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, -100); fx1.set_editor_property("r", 0.0035)
        fy1 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, 150); fy1.set_editor_property("r", 0.0042)
        sx1 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, -100)
        _wire(mx, 0, sx1, "a"); _wire(fx1, 0, sx1, "b")
        sy1 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, 150)
        _wire(my, 0, sy1, "a"); _wire(fy1, 0, sy1, "b")
        t = _mexpr(mat, unreal.MaterialExpressionTime, -1050, 400)
        ktx1 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, 400); ktx1.set_editor_property("r", 0.55)
        kty1 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, 550); kty1.set_editor_property("r", 0.40)
        ttx1 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, 400)
        _wire(t, 0, ttx1, "a"); _wire(ktx1, 0, ttx1, "b")
        tty1 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, 550)
        _wire(t, 0, tty1, "a"); _wire(kty1, 0, tty1, "b")
        ax1 = _mexpr(mat, unreal.MaterialExpressionAdd, -450, -100)
        _wire(sx1, 0, ax1, "a"); _wire(ttx1, 0, ax1, "b")
        ay1 = _mexpr(mat, unreal.MaterialExpressionAdd, -450, 150)
        _wire(sy1, 0, ay1, "a"); _wire(tty1, 0, ay1, "b")
        sinx1 = _mexpr(mat, unreal.MaterialExpressionSine, -250, -100); _wire(ax1, 0, sinx1, "input")
        siny1 = _mexpr(mat, unreal.MaterialExpressionSine, -250, 150); _wire(ay1, 0, siny1, "input")
        wave1 = _mexpr(mat, unreal.MaterialExpressionMultiply, -50, 50)
        _wire(sinx1, 0, wave1, "a"); _wire(siny1, 0, wave1, "b")

        # ---- 第二层波纹：高频细纹（密集碎光）----
        fx2 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, -350); fx2.set_editor_property("r", 0.017)
        fy2 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, -200); fy2.set_editor_property("r", 0.021)
        sx2 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, -350)
        _wire(mx, 0, sx2, "a"); _wire(fx2, 0, sx2, "b")
        sy2 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, -200)
        _wire(my, 0, sy2, "a"); _wire(fy2, 0, sy2, "b")
        ktx2 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, 700); ktx2.set_editor_property("r", -0.9)
        kty2 = _mexpr(mat, unreal.MaterialExpressionConstant, -850, 850); kty2.set_editor_property("r", 0.7)
        ttx2 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, 700)
        _wire(t, 0, ttx2, "a"); _wire(ktx2, 0, ttx2, "b")
        tty2 = _mexpr(mat, unreal.MaterialExpressionMultiply, -650, 850)
        _wire(t, 0, tty2, "a"); _wire(kty2, 0, tty2, "b")
        ax2 = _mexpr(mat, unreal.MaterialExpressionAdd, -450, -350)
        _wire(sx2, 0, ax2, "a"); _wire(ttx2, 0, ax2, "b")
        ay2 = _mexpr(mat, unreal.MaterialExpressionAdd, -450, -200)
        _wire(sy2, 0, ay2, "a"); _wire(tty2, 0, ay2, "b")
        sinx2 = _mexpr(mat, unreal.MaterialExpressionSine, -250, -350); _wire(ax2, 0, sinx2, "input")
        siny2 = _mexpr(mat, unreal.MaterialExpressionSine, -250, -200); _wire(ay2, 0, siny2, "input")
        wave2 = _mexpr(mat, unreal.MaterialExpressionMultiply, -50, -250)
        _wire(sinx2, 0, wave2, "a"); _wire(siny2, 0, wave2, "b")

        # ---- 合成波纹 = 低频*0.6 + 高频*0.4 ----
        w1s = _mexpr(mat, unreal.MaterialExpressionMultiply, 150, 50)
        _wire(wave1, 0, w1s, "a")
        c1 = _mexpr(mat, unreal.MaterialExpressionConstant, 150, 250); c1.set_editor_property("r", 0.6)
        _wire(c1, 0, w1s, "b")
        w2s = _mexpr(mat, unreal.MaterialExpressionMultiply, 150, -250)
        _wire(wave2, 0, w2s, "a")
        c2 = _mexpr(mat, unreal.MaterialExpressionConstant, 150, -50); c2.set_editor_property("r", 0.4)
        _wire(c2, 0, w2s, "b")
        wsum = _mexpr(mat, unreal.MaterialExpressionAdd, 350, 0)
        _wire(w1s, 0, wsum, "a"); _wire(w2s, 0, wsum, "b")
        # wave 从 [-1,1] 映射到 [0,1]
        half = _mexpr(mat, unreal.MaterialExpressionConstant, 350, 200); half.set_editor_property("r", 0.5)
        wm = _mexpr(mat, unreal.MaterialExpressionMultiply, 550, 0)
        _wire(wsum, 0, wm, "a"); _wire(half, 0, wm, "b")
        wa = _mexpr(mat, unreal.MaterialExpressionAdd, 750, 0)
        _wire(wm, 0, wa, "a"); _wire(half, 0, wa, "b")

        # ---- 颜色：★★11-28 04:04 纯黑底 + 灰白波纹流动（最初黑噪点→动态波纹）----
        deepblue = _mexpr(mat, unreal.MaterialExpressionConstant3Vector, 550, 400)
        # ★★11-28 06:04 从群里最初版 pak 提取的 MI_SEP_Ocean 真实参数：
        #   cooked uexp 里只有两个非0常数 0.0348(颜色) + 0.35(opacity)——极简灰黑半透明，
        #   波纹不靠程序化 Sine（那正是"网格型"根源），靠双层水面(主面+下表面)几何产生。
        deepblue.set_editor_property("constant", unreal.LinearColor(0.0348, 0.0348, 0.0348, 1.0))
        skyglint = _mexpr(mat, unreal.MaterialExpressionConstant3Vector, 550, 600)
        skyglint.set_editor_property("constant", unreal.LinearColor(0.0348, 0.0348, 0.0348, 1.0))
        # 手动 lerp（避开 LinearInterpolate alpha 引脚名不确定的风险）：
        # final = deepblue*(1-wa) + skyglint*wa
        one = _mexpr(mat, unreal.MaterialExpressionConstant, 750, 200); one.set_editor_property("r", 1.0)
        invw = _mexpr(mat, unreal.MaterialExpressionSubtract, 950, 200)
        _wire(one, 0, invw, "a"); _wire(wa, 0, invw, "b")
        dbpart = _mexpr(mat, unreal.MaterialExpressionMultiply, 1150, 400)
        _wire(deepblue, 0, dbpart, "a"); _wire(invw, 0, dbpart, "b")
        sgpart = _mexpr(mat, unreal.MaterialExpressionMultiply, 1150, 600)
        _wire(skyglint, 0, sgpart, "a"); _wire(wa, 0, sgpart, "b")
        lerpcol = _mexpr(mat, unreal.MaterialExpressionAdd, 1350, 400)
        _wire(dbpart, 0, lerpcol, "a"); _wire(sgpart, 0, lerpcol, "b")
        _wire(lerpcol, 0, mat, "base_color")

        # ---- 波峰窄高光（油亮点）：wa 再平方放大，只在接近1处亮 ----
        sq = _mexpr(mat, unreal.MaterialExpressionMultiply, 950, 0)
        _wire(wa, 0, sq, "a"); _wire(wa, 0, sq, "b")
        hi = _mexpr(mat, unreal.MaterialExpressionConstant3Vector, 1150, 0)
        hi.set_editor_property("constant", unreal.LinearColor(0.0348, 0.0348, 0.0348, 1.0))
        higlint = _mexpr(mat, unreal.MaterialExpressionMultiply, 1350, 0)
        _wire(sq, 0, higlint, "a"); _wire(hi, 0, higlint, "b")
        addcol = _mexpr(mat, unreal.MaterialExpressionAdd, 1550, 200)
        _wire(lerpcol, 0, addcol, "a"); _wire(higlint, 0, addcol, "b")
        _wire(addcol, 0, mat, "emissive_color")   # 最终发光=底色波纹+高光

        # ---- opacity：0.72 基础 + 波纹微变（波峰更实）----
        oa0 = _mexpr(mat, unreal.MaterialExpressionConstant, 1150, 500); oa0.set_editor_property("r", 0.0)
        oam = _mexpr(mat, unreal.MaterialExpressionMultiply, 1350, 500)
        _wire(wa, 0, oam, "a"); _wire(oa0, 0, oam, "b")
        oa1 = _mexpr(mat, unreal.MaterialExpressionConstant, 1350, 700); oa1.set_editor_property("r", 0.35)
        oadd = _mexpr(mat, unreal.MaterialExpressionAdd, 1550, 500)
        _wire(oam, 0, oadd, "a"); _wire(oa1, 0, oadd, "b")
        _wire(oadd, 0, mat, "opacity")

        try:
            unreal.MaterialEditingLibrary.recompile_material(mat)
        except Exception:
            pass
        unreal.EditorAssetLibrary.save_loaded_asset(mat)
        log("ocean material created -> MI_SEP_Ocean (deep ink-blue + procedural dense ripples + sky glints)")
        return mat
    except Exception as e:
        log("WARN: ocean material failed, will fall back to vanilla: %r" % e)
        try:
            if unreal.EditorAssetLibrary.does_asset_exist("/SEP/Materials/MI_SEP_Ocean"):
                unreal.EditorAssetLibrary.delete_asset("/SEP/Materials/MI_SEP_Ocean")
        except Exception:
            pass
        return None


def create_sep_ocean_under_material():
    """单面版海面材质（SEP_Ocean_Underside 下表面平面专用）。

    ★2026-11-16 修「海面泛白」：下表面平面与主海面相距仅 5cm 且同用 two_sided
    材质 —— 从上看是**两层 0.75 半透明叠加**（主面 + 下表面的背面），蓝色被叠
    成奶白。下表面改单面：它法线朝下，仰视（潜水）看的是正面照常渲染，
    俯视时背面被剔除 ⇒ 海面只剩一层半透明，颜色恢复纯蓝。
    ★同主海面：base_color/opacity 用节点式（set_editor_property 会静默失败）。
    """
    # ★★11-26 同主海面：下表面原来是更亮的纯蓝 (0.04,0.22,0.42)，从水下往上看就是
    #   "一片塑料蓝"。优先走 Lit PBR 版（深墨青、受光、带波纹法线），失败再回落旧逻辑。
    _reuse = _reuse_existing_material("/SEP/Materials/MI_SEP_Ocean_Under")
    if _reuse is not None:
        return _reuse
    try:
        import sys as _sys, os as _os
        _here = _os.path.dirname(_os.path.abspath(__file__))
        if _here not in _sys.path:
            _sys.path.insert(0, _here)
        import build_ocean_mat_v2 as _oc2
        # ★★11-28 05:48 水下表面改原版青绿（截图取色 sRGB(35,110,101)=norm(0.137,0.43,0.40)）
        _mat = _oc2.build_ocean(
            "MI_SEP_Ocean_Under",
            deep=(0.137, 0.43, 0.40),
            sky=(0.10, 0.28, 0.26),
            refl=(0.12, 0.32, 0.30),
            rough=0.09, opacity=0.75, under=True)
        if _mat is not None:
            log("ocean under material -> Lit PBR (build_ocean_mat_v2)")
            return _mat
    except Exception as _e:
        log("WARN: lit ocean-under path failed, fallback to unlit: %r" % _e)

    try:
        mat = _fresh_material("MI_SEP_Ocean_Under")
        if mat is None:
            return None
        mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
        mat.set_editor_property("two_sided", False)

        # 同样：Unlit 必须接 emissive_color，r.fog=0 关雾后才不会乌黑。
        blue = _mexpr(mat, unreal.MaterialExpressionConstant3Vector, 0, 0)
        blue.set_editor_property("constant", unreal.LinearColor(0.04, 0.22, 0.42, 1.0))
        _wire(blue, 0, mat, "base_color")
        _wire(blue, 0, mat, "emissive_color")
        alpha = _mexpr(mat, unreal.MaterialExpressionConstant, 0, 120)
        alpha.set_editor_property("r", 0.75)
        _wire(alpha, 0, mat, "opacity")

        unreal.EditorAssetLibrary.save_loaded_asset(mat)
        log("ocean under material created -> /SEP/Materials/MI_SEP_Ocean_Under (one-sided)")
        return mat
    except Exception as e:
        log("WARN: ocean under material failed: %r" % e)
        try:
            if unreal.EditorAssetLibrary.does_asset_exist("/SEP/Materials/MI_SEP_Ocean_Under"):
                unreal.EditorAssetLibrary.delete_asset("/SEP/Materials/MI_SEP_Ocean_Under")
        except Exception:
            pass
        return None


def create_sep_caustics_material():
    """Procedural animated caustics (dynamic water flow) for the seabed.

    WorldPosition.XY scaled + Time -> two sine waves multiplied -> moving bright
    bands. Unlit + translucent so only the bright caustic lines show over the
    seabed. Fully procedural (no texture). Any failure deletes the asset and
    returns None, so callers can simply skip it without breaking the map.
    """
    try:
        mat = _fresh_material("MI_SEP_Caustics")
        if mat is None:
            return None
        mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
        mat.set_editor_property("two_sided", True)

        wp = _mexpr(mat, unreal.MaterialExpressionWorldPosition, 0, 0)
        mx = _mexpr(mat, unreal.MaterialExpressionComponentMask, -300, 0)
        mx.set_editor_property("r", True)
        my = _mexpr(mat, unreal.MaterialExpressionComponentMask, -300, 220)
        my.set_editor_property("g", True)
        _wire(wp, 0, mx, "input")
        _wire(wp, 0, my, "input")

        cx = _mexpr(mat, unreal.MaterialExpressionConstant, 100, -120)
        cx.set_editor_property("r", 0.0125)
        cy = _mexpr(mat, unreal.MaterialExpressionConstant, 100, 120)
        cy.set_editor_property("r", 0.016)
        sx = _mexpr(mat, unreal.MaterialExpressionMultiply, 220, -120)
        _wire(mx, 0, sx, "a"); _wire(cx, 0, sx, "b")
        sy = _mexpr(mat, unreal.MaterialExpressionMultiply, 220, 120)
        _wire(my, 0, sy, "a"); _wire(cy, 0, sy, "b")

        t = _mexpr(mat, unreal.MaterialExpressionTime, -140, 360)
        ktx = _mexpr(mat, unreal.MaterialExpressionConstant, -140, 460)
        ktx.set_editor_property("r", 0.6)
        kty = _mexpr(mat, unreal.MaterialExpressionConstant, -140, 560)
        kty.set_editor_property("r", 0.45)
        ttx = _mexpr(mat, unreal.MaterialExpressionMultiply, -20, 460)
        _wire(t, 0, ttx, "a"); _wire(ktx, 0, ttx, "b")
        tty = _mexpr(mat, unreal.MaterialExpressionMultiply, -20, 560)
        _wire(t, 0, tty, "a"); _wire(kty, 0, tty, "b")

        ax = _mexpr(mat, unreal.MaterialExpressionAdd, 340, -120)
        _wire(sx, 0, ax, "a"); _wire(ttx, 0, ax, "b")
        ay = _mexpr(mat, unreal.MaterialExpressionAdd, 340, 120)
        _wire(sy, 0, ay, "a"); _wire(tty, 0, ay, "b")

        sinx = _mexpr(mat, unreal.MaterialExpressionSine, 460, -120)
        _wire(ax, 0, sinx, "input")
        siny = _mexpr(mat, unreal.MaterialExpressionSine, 460, 120)
        _wire(ay, 0, siny, "input")

        prod = _mexpr(mat, unreal.MaterialExpressionMultiply, 580, 0)
        _wire(sinx, 0, prod, "a"); _wire(siny, 0, prod, "b")

        half = _mexpr(mat, unreal.MaterialExpressionConstant, 700, -120)
        half.set_editor_property("r", 0.5)
        bright = _mexpr(mat, unreal.MaterialExpressionMultiply, 820, -120)
        _wire(prod, 0, bright, "a"); _wire(half, 0, bright, "b")
        off = _mexpr(mat, unreal.MaterialExpressionConstant, 700, 120)
        off.set_editor_property("r", 0.5)
        bright2 = _mexpr(mat, unreal.MaterialExpressionAdd, 940, 0)
        _wire(bright, 0, bright2, "a"); _wire(off, 0, bright2, "b")

        # color = blue * bright
        blue = _mexpr(mat, unreal.MaterialExpressionConstant3Vector, 1060, -120)
        blue.set_editor_property("constant", unreal.LinearColor(0.7, 0.85, 1.0, 1.0))
        col = _mexpr(mat, unreal.MaterialExpressionMultiply, 1180, -120)
        _wire(blue, 0, col, "a"); _wire(bright2, 0, col, "b")
        _wire(col, 0, mat, "base_color")

        # opacity = 0.7 * bright  (dark areas -> fully transparent, only bright caustic bands show)
        oa = _mexpr(mat, unreal.MaterialExpressionConstant, 1060, 120)
        oa.set_editor_property("r", 0.7)
        ob = _mexpr(mat, unreal.MaterialExpressionMultiply, 1180, 120)
        _wire(bright2, 0, ob, "a"); _wire(oa, 0, ob, "b")
        oc = _mexpr(mat, unreal.MaterialExpressionConstant, 1300, 220)
        oc.set_editor_property("r", 0.0)
        op = _mexpr(mat, unreal.MaterialExpressionAdd, 1420, 120)
        _wire(ob, 0, op, "a"); _wire(oc, 0, op, "b")
        _wire(op, 0, mat, "opacity")

        # Force a recompile so the new graph is actually built (no-op if the
        # static method isn't exposed in this build; save below will still compile).
        try:
            unreal.MaterialEditingLibrary.recompile_material(mat)
        except Exception:
            pass

        unreal.EditorAssetLibrary.save_loaded_asset(mat)
        # Sanity check: confirm the base_color / opacity inputs are actually wired.
        try:
            bc = mat.get_editor_property("base_color")
            opa = mat.get_editor_property("opacity")
            bc_ok = bc is not None and bc.get_editor_property("expression") is not None
            opa_ok = opa is not None and opa.get_editor_property("expression") is not None
            log("caustics wiring check: base_color=%s opacity=%s" % (bc_ok, opa_ok))
        except Exception as ve:
            log("WARN: caustics wiring check skipped: %r" % ve)
        log("caustics material created -> /SEP/Materials/MI_SEP_Caustics (procedural animated, no texture)")
        return mat
    except Exception as e:
        log("WARN: caustics material failed, skipping dynamic water flow: %r" % e)
        try:
            if unreal.EditorAssetLibrary.does_asset_exist("/SEP/Materials/MI_SEP_Caustics"):
                unreal.EditorAssetLibrary.delete_asset("/SEP/Materials/MI_SEP_Caustics")
        except Exception:
            pass
        return None


def _spawn_caustics_plane(caustics_mat):
    """Place a huge translucent caustics plane just above the seabed (no collision)."""
    # 海底顶面 -200m；焦散放在 -199m（略高于海底，避免 z-fighting）。
    # 平面用 /Engine/BasicShapes/Plane（1m），缩放到 200km 覆盖整片可见海床。
    SEABED_TOP_M = -200.0
    CAUSTICS_Z_M = SEABED_TOP_M + 0.1          # -199.9 m（紧贴海底上方，避免悬空观感）
    CAUSTICS_SCALE_M = 200000.0                # 200 km（与海底视觉平面一致，边缘被雾吞掉）
    actor = _spawn("Plane", "SEP_SeabedCaustics", (0, 0, CAUSTICS_Z_M),
                   (CAUSTICS_SCALE_M, CAUSTICS_SCALE_M, 1), material=caustics_mat)
    try:
        actor.set_actor_enable_collision(False)
    except Exception:
        pass
    log("seabed caustics plane placed at z=%.1fm (dynamic water flow)" % CAUSTICS_Z_M)
    return actor


def build_ocean(water_mat, water_z_m=0.0):
    # 海面：超大平面覆盖整个可玩区域，不收边、不设范围 —— 玩家看不到边缘 = 无限海洋。
    # 远处再由高度雾(SEP_HeightFog)遮挡，视觉上完全无限。
    #
    # ★★2026-11-10 网格换回原版：
    #   一手（probe_water_gt.log）：原版 BP_Water 的两个组件就是
    #     WaterSurface(WaterPlane) + WaterPlaneUnderSide_01
    #   网格实际边长 256cm（不是 1m），所以 40km 需要 40000/2.56 倍缩放。
    #   之前用 /Engine/BasicShapes/Plane 是我们自己的临时替身，换掉。
    # ★★11-28 03:15 water_z_m：水面高度（genmap 米口径）。地形版水面下沉到平台下。
    # ★★2026-11-29 恢复 1.0.0 口径：海面平面边长 40km（scale 15625）。
    #   一手证据：桌面 SEP-v1.0.0-test.zip 的 SeaLevel.uexp 里只有 4 个 double=15625.0
    #   （= 2 个平面 × X/Y），40000/2.56=15625 ⇒ 1.0.0 是 40km 平铺。
    #   现在这张 200km（78125）单四边形 + 波浪位移 4 顶点插值 ⇒ 两个三角形不共面，
    #   斜边一明一暗（用户看到的"斜亮带/半屏纯黑"就是这个）。40km 是 1.0.0 实测没问题的口径。
    ocean_scale = 40000.0 / WATER_MESH_SIZE_M
    ocean = _spawn("Plane", "SEP_Ocean", (0, 0, water_z_m),
                   (ocean_scale, ocean_scale, 1),
                   material=water_mat, mesh_path=WATER_SURFACE_MESH)
    if water_mat is not None:
        log("ocean material applied (infinite extent 200km, vanilla WaterPlane mesh x%.0f)"
            % ocean_scale)
    else:
        log("NOTE: sea uses the default plane material")

    # ★★11-28 10:35 平面反射（Planar Reflection）——真实天空/云/日月倒影。
    #   预放 APlanarReflection（引擎类 /Script/Engine.PlanarReflection，非AFG*无ABI问题）。
    #   ★Z必须与海面精确对齐(同water_z_m,_spawn_actor自动加Z_OFFSET_M)，偏一点倒影就漂。
    #   材质母体 build_ocean_mat_v2.py 已勾 use_planar_forward_reflections=True，
    #   引擎自动把反射喂给海面，无需手动连SceneTexture节点。
    try:
        pr = _spawn_actor(unreal.PlanarReflection, "SEP_OceanPlanarReflection",
                          (0.0, 0.0, water_z_m))
        prc = pr.get_editor_property("planar_reflection_component")
        if prc:
            # 捕捉分辨率减半(默认50→30) + 关闭预览平面(编辑器才显示)
            for _k, _v in (("screen_percentage", 30), ("show_preview_plane", False),
                           ("normal_distortion_strength", 100.0)):
                try:
                    prc.set_editor_property(_k, _v)
                except Exception as e:
                    log("WARN: planar comp %s=%r failed: %r" % (_k, _v, e))
            log("PlanarReflection placed at sea z=%.1fm, screen%%=30, distortion=100"
                % water_z_m)
        else:
            log("WARN: PlanarReflection has no component")
    except Exception as e:
        log("WARN: PlanarReflection spawn failed: %r" % e)

    # ★2026-11-10 用户要求「玩家要能下潜到海底」。
    #   之前海面是一个带碰撞的 Plane —— 玩家掉下来会**站在水面上走**，永远下不去。
    #   水面必须是纯视觉的（原版 Satisfactory 的水也没有可站的碰撞面），
    #   所以这里把碰撞整个关掉，玩家可以直接穿过水面沉到 -60m 的海床。
    try:
        ocean.set_actor_enable_collision(False)
        log("ocean collision DISABLED -> player can dive to the seabed")
    except Exception as e:
        log("WARN: could not disable ocean collision: %r" % e)

    # ★★2026-11-10 用户反馈「在海床上看不见海平面」；随后海面换原版网格。
    #   一手：原版自带 WaterPlaneUnderSide_01（法线朝下的下表面），
    #   它比我们自己把 Plane 绕 Pitch 翻 180° 更可靠 —— 不需要翻转、UV 也是配套的。
    #   z 比主海面低 5cm，避免两层共面 z-fighting。
    #   ★★2026-11-16 泛白修复：改用**单面**材质（MI_SEP_Ocean_Under），
    #   俯视时下表面背面被剔除，海面不再双层半透明叠加成奶白。
    try:
        under_mat = create_sep_ocean_under_material() or water_mat
        under = _spawn("Plane", "SEP_Ocean_Underside", (0, 0, water_z_m - 0.05),
                       (ocean_scale, ocean_scale, 1),
                       material=under_mat, mesh_path=WATER_UNDERSIDE_MESH)
        try:
            under.set_actor_enable_collision(False)
        except Exception:
            pass
        log("ocean underside added (vanilla WaterPlaneUnderSide_01, no collision)")
    except Exception as e:
        log("WARN: ocean underside failed: %r" % e)

    # 海底：z=-200m（200 m 深，用户 2026-11-15 定：能看见底），超大平面作为**远景底**。
    # ★★11-28 03:39 VOID_MODE 地形版：海床由 Poisson 网格负责，build_ocean 只管水面，
    #   跳过这里的平平面/实心盒/散布石头（石头会高出水面）。
    seabed_mat = _load_seabed_material()
    if not _OCEAN_SKIP_SEABED:
        bed = _spawn("Plane", "SEP_Seabed", (0, 0, -200.0), (40000, 40000, 1),
                     material=seabed_mat)
        try:
            bed.set_actor_enable_collision(False)
        except Exception:
            pass
        log("seabed placed at z=-200m (200m deep ocean, infinite extent)")

    # ★★11-28 06:21 焦散平面禁用：它是 200km 大平面 z=80010（平台下20m），材质渲染成
    #   纯白大面 → 盖住整个水面 = 白色虚空。VOID_MODE 地形版不需要它，直接不生成。
    if not _OCEAN_SKIP_SEABED:
        try:
            caustics_mat = create_sep_caustics_material()
            if caustics_mat is not None:
                _spawn_caustics_plane(caustics_mat)
            else:
                log("NOTE: caustics material unavailable -> skip dynamic water flow")
        except Exception as e:
            log("WARN: seabed caustics failed: %r" % e)
    else:
        log("OCEAN_SKIP_SEABED=ON -> caustics plane SKIPPED (was the white void)")

    # ★★2026-11-10 修：海床必须有**实体**，否则玩家潜到海底直接穿过去掉进虚空。
    #   ★★2026-11-15：海底从 -6000m 挪到 -200m（用户定：能看见底）：
    #     顶面 -200m（200m 深），底面 -700m（SEP_SeabedSolid 整体），8km x 8km x 500m。
    #   为什么用 Cube 而不是把上面那个 Plane 打开碰撞：
    #     Plane 缩放后厚度只有 ~1cm，玩家自由落体一帧就能穿过去（tunneling），
    #     必须靠有厚度的实心体才行。500m 厚保证任何下落速度都穿不过。
    if not _OCEAN_SKIP_SEABED:
        SEABED_Z_M = -200.0           # 海底顶面（200m 深，能看见底）
        SOLID_TOP_M = SEABED_Z_M
        SOLID_THICK_M = 500.0         # 500m 厚，底面到 -700m
        solid = _spawn("Cube", "SEP_SeabedSolid",
                       (0, 0, SOLID_TOP_M - SOLID_THICK_M / 2.0),
                       (8000, 8000, SOLID_THICK_M), material=seabed_mat)
        try:
            solid.set_actor_enable_collision(True)
            log("seabed solid: 8x8 km x %.0fm, top=%.2fm, collision ON (player can stand)"
                % (SOLID_THICK_M, SOLID_TOP_M))
        except Exception as e:
            log("WARN: seabed solid collision failed: %r" % e)

        # ★2026-11-10 用户要求「海底要原版那种不规则形的」。
        #   只有一块平面的话水下就是一整片灰色平板，完全没有原版海床的嶙峋感。
        #   这里用原版自己的海蚀岩网格围绕平台随机散布，形成不规则起伏；
        #   固定随机种子 => 每次生成结果一致，便于复现和对比。
        _scatter_seabed_rocks(-200.0)
    else:
        log("OCEAN_SKIP_SEABED=ON -> no flat plane / solid box / scattered rocks (Poisson terrain only)")
    return ocean


def build_underwater_postprocess():
    """水下观感：轻度蓝调着色，**不压暗**（替换原版 UnderWaterLakePostProcess_Master）。

    ★★2026-11-15 用户实测「水下还很暗」：根因是套用了原版
    UnderWaterLakePostProcess_Master —— 那个材质会把水压实压暗（蓝黑 + 暗角 + 降曝光）。
    本工程没有原版那套水下光照补偿，套上去就是纯黑。
    改法：不再挂任何压暗材质，只在水下 PPV 上做**轻度蓝调着色**
    （scene_color_tint 偏蓝、整体不降亮度），水下立刻变亮、且仍像在水里。
    覆盖 z 0..-700m（水面到海床下），水平 20km 覆盖整张海图。
    """
    try:
        ppv = _spawn_actor(unreal.PostProcessVolume, "SEP_UnderwaterPP",
                           (0.0, 0.0, -350.0))
        # 有界体积，覆盖水下可玩区域（z 0 -> -700m）。
        ppv.set_editor_property("unbound", False)
        ppv.set_actor_scale3d(unreal.Vector(20000.0, 20000.0, 350.0))
        settings = ppv.get_editor_property("settings")
        # ★★2026-11-15 二次修正：上一版 tint=(0.92,0.98,1.05) 是乘性微调，
        #   固定曝光下几乎不提亮 -> 用户实测「水下还很暗」。这里直接把 RGB 抬到 >1
        #   （SceneColorTint 是最终颜色变换，固定曝光下照样生效），明显提亮 + 偏冷蓝。
        #   再用 ColorGain 补一档增益兜底（有的版本会钳制 SceneColorTint）。
        #   任何属性设置失败都只跳过该着色，绝不回退到压暗材质。
        # ★★11-28 05:47 按用户原版截图取色改成「暗青绿」（原版水下靠水体体积雾，
        #   目标 sRGB(14,51,51)=norm(0.055,0.20,0.20)）。scene_color_tint 是乘性，
        #   取 (0.18,0.42,0.40) 把灰白场景压成青绿且保留地形可见度。
        try:
            settings.set_editor_property("override_scene_color_tint", True)
            settings.set_editor_property("scene_color_tint",
                                         unreal.LinearColor(0.18, 0.42, 0.40, 1.0))
            log("underwater PP: scene_color_tint -> (0.18,0.42,0.40) vanilla dark teal")
        except Exception as e:
            log("WARN: scene_color_tint could not be set: %r" % e)
        try:
            # ColorGain 是 FVector4（不是 FLinearColor，引擎头 Scene.h:1432）。原版不增益，设 1.0。
            settings.set_editor_property("override_color_gain", True)
            settings.set_editor_property("color_gain",
                                         unreal.Vector4(1.0, 1.0, 1.0, 1.0))
            log("underwater PP: color_gain -> (1.0,1.0,1.0) neutral (vanilla)")
        except Exception as e:
            log("WARN: color_gain could not be set (skip): %r" % e)
        ppv.set_editor_property("settings", settings)
        try:
            ppv.set_editor_property("priority", 2.0)
        except Exception:
            pass
        log("underwater post process: light blue tint (NO darkening), covers z 0..-700m")
    except Exception as e:
        log("WARN: underwater post process failed: %r" % e)


def _scatter_seabed_rocks(seabed_z_m):
    """用原版 SM_SeaRock_* 铺不规则海床（只读原版资产 + spawn，不新增 uasset）。"""
    import random
    import math

    # ★★11-27 13:46 照抄原版：4 个原版 SeaRock 网格全用（不再只 02/06）
    paths = [
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Mesh/SM_SeaRock_02",
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Mesh/SM_SeaRock_06",
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Mesh/SeaRock_01",
        "/Game/FactoryGame/World/Environment/Rock/SeaRock/Mesh/SeaRock_03",
    ]
    meshes = []
    for p in paths:
        try:
            a = unreal.EditorAssetLibrary.load_asset(p)
        except Exception:
            a = None
        if a is not None:
            meshes.append(a)
    if not meshes:
        log("WARN: no vanilla SeaRock meshes found -> seabed stays flat")
        return 0

    rnd = random.Random(20261110)
    # ★★11-27 13:46 原版网格 256cm，之前 0.7~3.3 倍只有 2~8m 小石头=戈壁滩。
    #   放大到 20~80 倍（50~200m 巨石）密铺重叠 → 连绵起伏的山丘洼地海床。
    RADIUS_M = 8000.0         # ★15:59 推远：3km 内 500 块巨石把平台围成盆地、地平线全挡
    COUNT = 400               # 数量降一点，避免远处也糊成墙
    made = 0
    top_z_max = -1e30
    top_z_min = 1e30
    for i in range(COUNT):
        ang = rnd.random() * math.tau
        rr = math.sqrt(rnd.random()) * RADIUS_M     # sqrt -> 面积均匀分布
        # ★★15:59 关键：平台周围 2km 内一块石头都不放！之前 60m 避让 → 巨石贴着平台堆成山墙，
        #   地平线全挡。玩家站在平台要能一眼看到开阔海面+地平线，海床只在远处水下。
        if rr < 2000.0:
            rr = 2000.0 + rnd.random() * 800.0
        x = rr * math.cos(ang)
        y = rr * math.sin(ang)
        s = 12.0 + rnd.random() * 20.0              # ★12~32 倍（30~80m，比之前小）
        z_off = rnd.uniform(-30.0, 0.0)             # 只往下沉不上浮
        mesh = meshes[i % len(meshes)]
        try:
            a = _spawn_mesh(mesh, "SEP_SeaRock_%03d" % i,
                            (x, y, seabed_z_m + z_off),
                            rot=(rnd.uniform(-8.0, 8.0), rnd.uniform(-8.0, 8.0), rnd.random() * 360.0))
            a.set_actor_scale3d(unreal.Vector(
                s,
                s * (0.9 + rnd.random() * 0.4),
                s * (0.3 + rnd.random() * 0.3)))     # ★Z 压扁 0.3~0.6（顶部最高 256*40*0.6/2=30m）
            # ★★实测顶部世界 z（mesh 半高128cm × scaleZ + actor z，再 +Z_OFFSET 1km）
            try:
                sc = a.get_actor_scale3d()
                top_m = (seabed_z_m + z_off) + 1.28 * sc.z / 2.0 + 1000.0
                top_z_max = max(top_z_max, top_m)
                top_z_min = min(top_z_min, top_m)
            except Exception:
                pass
            made += 1
        except Exception as e:
            log("  WARN: seabed rock %d failed: %r" % (i, e))
            break
    log("seabed rocks scattered: %d/%d (4x vanilla SM_SeaRock, scale 15-40, radius %.0fm)"
        % (made, COUNT, RADIUS_M))
    # ★★实测高度报告：平台基准 z=1000m（110000uu 口径），水面=1000m，海床基准=800m
    log("SEABED HEIGHT CHECK (world meters): rock-top MIN=%.1fm MAX=%.1fm | platform/water=1000.0m | seabed datum=800.0m"
        % (top_z_min, top_z_max))
    return made


def build_vehicle_air_wall():
    """已废弃 —— 空气墙改由 C++ 在运行时创建（USEPEnvironmentSubsystem::CreateVehicleAirWalls）。

    ★2026-11-10 实测：在编辑器里给 StaticMeshActor 设「自定义碰撞响应」
    （set_collision_profile_name("Custom") + set_collision_response_to_channel）
    在内存里读回完全正确（profile=Custom, VEHICLE=BLOCK, PAWN=IGNORE），
    **但保存进 .umap 后读回来又变回 BlockAll（全 BLOCK）** —— 关卡 delta 序列化
    没把 BodyInstance 的自定义响应写进去（verify_air_wall.log / gen_sea_map_fix12.log 为证）。
    与其跟编辑器的序列化较劲，不如放到 C++ 里在 BeginPlay 直接建碰撞体：
    运行时设置的响应不会被任何序列化/烘焙环节吞掉，而且以后调参数不用重新烤地图。
    """
    log("air wall: skipped in editor (created at runtime by C++)")
    return


def main():
    log("begin: generate SEP sea map -> " + MAP_SAVE_PATH)

    # ★11-28 10:42 commandlet 启动时 AssetRegistry 没挂载 Mods 内容 → does_asset_exist=False
    #   但磁盘uasset存在 → create_asset报"already exists"→海面材质回退unlit(planar勾不上)。
    #   先扫描 mod 内容目录让 registry 认到现有资产。
    try:
        _reg = unreal.AssetRegistryHelpers.get_asset_registry()
        _reg.scan_paths_synchronous(["/SEP"], True, False)
        log("asset registry scanned /SEP before material build")
    except Exception as _e:
        log("WARN: registry scan failed: %r" % _e)

    if not unreal.EditorLoadingAndSavingUtils.new_blank_map(False):
        log("ERROR: new_blank_map() returned False")
        return 1
    world = unreal.EditorLevelLibrary.get_editor_world()
    if world is None:
        log("ERROR: no editor world available")
        return 1

    cube = unreal.EditorAssetLibrary.load_asset('/Engine/BasicShapes/Cube')
    plane = unreal.EditorAssetLibrary.load_asset('/Engine/BasicShapes/Plane')
    if cube is None or plane is None:
        log("ERROR: could not load /Engine/BasicShapes meshes")
        return 1

    # ★★2026-11-27 07:18 虚空模式（用户拍板：全部删除，平台周围虚空，从虚空开始做海床）
    #   True = 只生成平台+光照+PlayerStart+引导，水面/海床/260岩石/caustics/水下后处理全不生成。
    #   要恢复旧海图把 VOID_MODE 改 False（旧逻辑原样保留）。
    VOID_MODE = True
    # ★11-28 03:39 build_ocean 内部的旧海床（平平面/实心盒/400石头）在地形版全部跳过
    global _OCEAN_SKIP_SEABED
    _OCEAN_SKIP_SEABED = VOID_MODE
    foundation_mesh = _find_foundation_mesh()
    foundation_cls = _find_foundation_buildable_class()

    build_lighting()
    build_platform(foundation_cls, foundation_mesh)
    if VOID_MODE:
        # ★★11-28 02:39 原版地形高度场版海床：
        #   SM_SeabedTerrain = 原版 Landscape 法线经全局Poisson反推的真实起伏网格
        #   (256x192 顶点, X±101600 Y±76200, Z 78000~90000 自带绝对坐标)。
        #   顶点 Z 78000 = genmap 口径 -220m（水面下 220m），平台 100000，不冒出水面。
        seabed_mat = _load_seabed_material()
        terrain_mesh = unreal.EditorAssetLibrary.load_asset("/SEP/Meshes/SM_SeabedTerrain")
        if terrain_mesh:
            # ★网格顶点已是世界绝对坐标(Z 78000~90000)，_spawn_mesh 会加 Z_OFFSET=1000m，
            #   所以传 z=-1000 抵消，让 actor 落在世界原点，顶点保持原高度。
            terrain = _spawn_mesh(terrain_mesh, "SEP_SeabedTerrain", (0, 0, -1000.0),
                                  rot=(0.0, 0.0, 0.0))
            # ★★11-28 03:36 地形全部延伸：actor 横向放大 20 倍 → 覆盖 40km×30km，
            #   一直铺到视野尽头。Z 不放大（保持水下 100~220m 起伏幅度）。
            # ★★11-29 12:4x 环岛礁盘地形：网格换成分辨率 901x677（点距 27m），
            #   scale 20 -> 12 覆盖 24.4km x 18.3km，一路铺到分界线（雾外看不见边）。
            terrain.set_actor_scale3d(unreal.Vector(12.0, 12.0, 1.0))
            log("terrain extended: scale=(20,20,1) -> 40km x 30km coverage")
            try: terrain.set_actor_enable_collision(True)  # 玩家能站在起伏地形上
            except Exception: pass
            # 贴原版海床材质
            try:
                comp = terrain.get_editor_property("static_mesh_component")
                comp.set_material(0, seabed_mat)
                log("terrain material applied: %s" % (seabed_mat.get_name() if seabed_mat else "None"))
            except Exception as e:
                log("WARN: terrain material failed: %r" % e)
            log("VOID_MODE: SEABED TERRAIN spawned from vanilla Landscape Poisson heightfield (256x192 verts)")
        else:
            log("WARN: SM_SeabedTerrain asset NOT FOUND -> flat seabed fallback")
            bed = _spawn("Plane", "SEP_Seabed", (0, 0, -200.0), (40000, 40000, 1),
                         material=seabed_mat)
            try: bed.set_actor_enable_collision(False)
            except Exception: pass
        # ★★11-28 02:58 用户：移除自建海床（实心盒），只用 Poisson 地形本身。
        #   地形网格自带碰撞（玩家能站），一直铺到网格边缘=分界线位置。
        # SEP_SeabedSolid 已删（它的顶面总是会埋住地形洼地，或露出平面盖住地形）。
        # ★不再散布 SM_SeaRock 石头——地形网格自带连绵起伏，撒石头会破坏连贯性
        log("VOID_MODE step1: SEABED = Poisson terrain mesh ONLY (no solid, no rocks)")
        # ★★11-28 03:28 海平面与地基平台顶面平齐（平台 genmap z=0 = 世界 100000）。
        #   之前下沉 3m 不对——水面应与平台平齐，玩家站在平台上正好在水线。
        water_mat = create_sep_ocean_material()
        if water_mat is None:
            water_mat = _load_first_material(WATER_MAT_CANDIDATES, "ocean")
        build_ocean(water_mat, water_z_m=0.0)
        build_underwater_postprocess()
        log("VOID_MODE step2: OCEAN added at z=0 (flush with foundation platform top)")
    else:
        # 优先用自包含海洋材质（不依赖 Water 插件，永不噪点）；失败才退到简单半透明蓝兜底。
        water_mat = create_sep_ocean_material()
        if water_mat is None:
            water_mat = _load_first_material(WATER_MAT_CANDIDATES, "ocean")
        build_ocean(water_mat)
        build_underwater_postprocess()
    build_vehicle_air_wall()

    # ★★2026-11-10 修复「每次进档玩家悬在高空几百米」：
    #   症状根因不在坐标，而在**游戏认不出这个出生点**。
    #   链条（全是一手证据，不是猜）：
    #     1) Satisfactory 的 AFGGameMode 用 EFGSpawnPointPriority 分桶挑出生点
    #        （见 SDK FGGameMode.h:81-99，桶里是 TArray<APlayerStart*>）。
    #        挑不到任何匹配的桶 -> 落到 SpawnPointPriority_LastResort，
    #        那就是「丢到高空让你自由落体」的兜底 —— 正是用户看到的症状。
    #     2) 桶的归属由 PlayerStartTag 与 mStartingPointTagName 是否相等决定。
    #     3) SML 的 FSMLGameMapStartingLocationData.PlayerStartTag 在 SML 源码里
    #        **只有 header 声明、没有任何消费点**（Mods/SML/Source 全目录 grep 确认），
    #        所以游戏侧 mStartingPointTagName 到底会不会等于它，我们无法控制。
    #     4) 实测存档 header：mapOptions = "?SessionSettings=...?skiponboarding?..."
    #        **不含 startingarea** -> 游戏侧 tag 为空 FName。
    #   而我们原来把地图里的 PlayerStart tag 写死成 "PlayerStart"，
    #   空 != "PlayerStart" -> 永远匹配不上 -> 永远 LastResort -> 永远高空。
    #
    #   ⇒ 不赌某一种 tag：同位置放两个 PlayerStart，一个保持默认空 tag
    #     （对应「URL 没带 startingarea」），一个显式 "PlayerStart"
    #     （对应 SML 若把它当 startingarea 传），两种寻址方式都能命中，
    #     且两者坐标完全一致，玩家侧看不出区别。
    SPAWN_POS = unreal.Vector(0.0, 0.0, 150.0 + Z_OFFSET_M * UU)  # +1km 同口径
    made_ps = 0

    def _place_start(tag, label):
        """tag=None 表示保留 APlayerStart 的默认空 PlayerStartTag。"""
        a = unreal.EditorLevelLibrary.spawn_actor_from_class(unreal.PlayerStart, SPAWN_POS)
        if a is None:
            log("WARN: failed to spawn " + label)
            return 0
        if tag is not None:
            try:
                a.set_editor_property('player_start_tag', unreal.Name(tag))
            except Exception as e:
                log("WARN: set tag on %s failed: %r" % (label, e))
        a.set_actor_label(label)
        log("  player start: %-26s tag=%s loc=(%.0f,%.0f,%.0f)"
            % (label, "<default empty>" if tag is None else tag,
               SPAWN_POS.x, SPAWN_POS.y, SPAWN_POS.z))
        return 1

    made_ps += _place_start(None, "SEP_PlayerStart_Default")
    made_ps += _place_start("PlayerStart", "SEP_PlayerStart_Tagged")
    if made_ps == 0:
        log("ERROR: failed to spawn any PlayerStart")
        return 1
    log("player starts placed: %d (both at %.0f,%.0f,%.0f)"
        % (made_ps, SPAWN_POS.x, SPAWN_POS.y, SPAWN_POS.z))

    # ★★2026-11-10 修用户报「原版存档首次建好加载后会发放枢纽建设的 20 铁矿石，我们地图没发放」。
    #
    # 【一手依据】
    #   · SDK Public/FGTutorialIntroManager.h：
    #       UCLASS( abstract ) class AFGTutorialIntroManager : public AFGSubsystem
    #       里面有 TSoftClassPtr<UFGItemDescriptor> mIronOreDescriptor; // "Class of Iron Resource Descriptor"
    #     —— 那 20 个铁矿石就是它发的。
    #   · AFGGameState::mTutorialIntroManager（Public/FGGameState.h:208/669）持有它。
    #   · 它是**关卡里摆的蓝图子类**：/Game/FactoryGame/-Shared/Blueprint/BP_TutorialIntroManager
    #
    # 【根因】实测本图 actor 清单（probe_tt.log）：296 个 actor 里**没有**
    #   BP_TutorialIntroManager —— 也就是说整套新手引导管理器都不存在，
    #   所以「完成 T0 / 跳过开局时补 20 铁矿石」这一步没人执行。
    #
    # 【修法 = 照搬原版】把原版这个蓝图摆进地图（跟原版关卡一样），一个字段都不改。
    try:
        intro_cls = unreal.load_class(
            None, "/Game/FactoryGame/-Shared/Blueprint/BP_TutorialIntroManager.BP_TutorialIntroManager_C")
        if intro_cls is None:
            log("WARN: BP_TutorialIntroManager class not found, T0 iron ore will NOT be granted")
        else:
            intro = _spawn_actor(intro_cls, "SEP_TutorialIntroManager", (0.0, 0.0, 0.0))
            log("tutorial intro manager placed (vanilla BP) -> T0 completion grants 20 iron ore")
    except Exception as e:
        log("WARN: tutorial intro manager failed: %r" % e)

    icon_asset = make_map_icon(os.path.join(
        unreal.Paths.project_saved_dir(), "SEP_MapIcon.png"))

    if not unreal.EditorLoadingAndSavingUtils.save_map(world, MAP_SAVE_PATH):
        log("ERROR: save_map() failed")
        return 1
    log("saved -> " + MAP_SAVE_PATH)
    log("icon asset = %s" % icon_asset)
    return 0


if __name__ == "__main__":
    try:
        rc = main()
    except Exception as e:
        log("FATAL: " + repr(e))
        rc = 2
    unreal.log_warning("[gen_sea_map] exit code = " + str(rc))
    import sys
    sys.exit(rc if isinstance(rc, int) else 0)
