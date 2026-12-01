# -*- coding: utf-8 -*-
"""rebuild_seabed_disc.py — 把 SM_SeabedTerrain 换成**圆形**海床并让 SeaLevel 用 scale=1。

与 rebuild_seabed_radial.py 的差别只有两处：
  1) 导入 _fmodel_fix/SM_SeabedTerrain_disc.obj（72,961 顶点 / 145,536 三角，R=30km 圆盘）
     而不是矩形 901x677；OBJ 已经是 cm 绝对坐标、actor scale 应为 1。
  2) 地形 actor 的 XY 缩放 12 -> 1（网格自身已是 60km 直径）。

为什么要换（用户 2026-11-30 18:4x："SEP我不是说了不做方形的吗？"）：
  海面早在 11-30 05:27 就已经是圆盘（运行日志 `ocean sphere installed` 实证），
  但**海床地形**仍是 24.4km x 18.3km 的矩形网格，四条直边透过半透明水面可见
  ⇒ 用户看到的"方形"就是它。
"""
import unreal

OUT = r"F:\Workbuddy\SMLDev\_rebuild_seabed_disc.txt"
OBJ = r"F:/Workbuddy/SMLDev/_fmodel_fix/SM_SeabedTerrain_disc.obj"
DST = "/SEP/Meshes/SM_SeabedTerrain"
PKG = "/SEP/Meshes"
NAME = "SM_SeabedTerrain"
NEW_SCALE = 1.0

L = []


def log(m):
    L.append(str(m))
    unreal.log("[RSD] " + str(m))


# ---------- 0) 空图，避免旧资产被关卡引用 ----------
try:
    unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
    log("blank map ok")
except Exception as e:
    log("blank map warn: %r" % e)

# ---------- 1) 导入 OBJ ----------
task = unreal.AssetImportTask()
task.set_editor_property("automated", True)
task.set_editor_property("destination_path", PKG)
task.set_editor_property("destination_name", NAME)
task.set_editor_property("filename", OBJ)
task.set_editor_property("replace_existing", True)
task.set_editor_property("save", True)

opts = unreal.FbxImportUI()
opts.set_editor_property("import_mesh", True)
opts.set_editor_property("import_as_skeletal", False)
opts.set_editor_property("import_materials", False)
opts.set_editor_property("import_textures", False)
sm_data = opts.get_editor_property("static_mesh_import_data")
if sm_data:
    sm_data.set_editor_property("generate_lightmap_u_vs", False)
    sm_data.set_editor_property("auto_generate_collision", False)
    sm_data.set_editor_property("normal_import_method",
                                unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
task.set_editor_property("options", opts)

log("importing %s" % OBJ)
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
paths = task.get_editor_property("imported_object_paths")
log("imported paths=%d" % len(paths))

mesh = unreal.EditorAssetLibrary.load_asset(DST)
if not mesh:
    log("ERROR: mesh not loaded after import")
    open(OUT, "w", encoding="utf-8").write("\n".join(L))
    raise RuntimeError("mesh missing")

# ---------- 2) 碰撞 ----------
try:
    bs = mesh.get_editor_property("body_setup")
    if bs:
        bs.set_editor_property("collision_trace_flag",
                               unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
        mesh.set_editor_property("body_setup", bs)
        log("collision = USE_COMPLEX_AS_SIMPLE")
    else:
        log("WARN: body_setup is None")
except Exception as e:
    log("WARN collision: %r" % e)

try:
    log("num_lods=%d" % mesh.get_num_lods())
    bb = mesh.get_bounding_box()
    log("bbox min=(%.0f,%.0f,%.0f) max=(%.0f,%.0f,%.0f) size=(%.0f,%.0f,%.0f)"
        % (bb.min.x, bb.min.y, bb.min.z, bb.max.x, bb.max.y, bb.max.z,
           bb.max.x - bb.min.x, bb.max.y - bb.min.y, bb.max.z - bb.min.z))
except Exception as e:
    log("WARN bbox: %r" % e)

unreal.EditorAssetLibrary.save_asset(DST, only_if_is_dirty=False)
log("asset saved")

# ---------- 3) SeaLevel: 地形 actor scale -> 1 ----------
les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
log("load level -> %r" % les.load_level("/SEP/Maps/SeaLevel"))

changed = 0
for a in unreal.EditorLevelLibrary.get_all_level_actors():
    lb = a.get_actor_label()
    if lb == "SEP_SeabedTerrain":
        loc = a.get_actor_location()
        old = a.get_actor_scale3d()
        log("%s before loc=(%.1f,%.1f,%.1f) scale=(%.2f,%.2f,%.2f)"
            % (lb, loc.x, loc.y, loc.z, old.x, old.y, old.z))
        a.set_actor_scale3d(unreal.Vector(NEW_SCALE, NEW_SCALE, 1.0))
        new = a.get_actor_scale3d()
        log("%s after  scale=(%.2f,%.2f,%.2f)" % (lb, new.x, new.y, new.z))
        try:
            comp = a.get_editor_property("static_mesh_component")
            m0 = comp.get_material(0)
            log("material0 = %s" % (m0.get_name() if m0 else "None"))
        except Exception as e:
            log("WARN mat: %r" % e)
        changed += 1

log("changed=%d" % changed)
if changed == 1:
    log("save_current_level -> %r" % les.save_current_level())
else:
    log("ABORT save: expected 1 seabed actor, got %d" % changed)

with open(OUT, "w", encoding="utf-8") as f:
    f.write("\n".join(L))
unreal.log("[RSD] done")
