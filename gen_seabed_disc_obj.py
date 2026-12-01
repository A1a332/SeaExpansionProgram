# -*- coding: utf-8 -*-
"""gen_seabed_disc_obj.py — 把海床从「24x18km 矩形块」改成「圆形海床」并向外延伸到 30km。

用户 2026-11-30 18:4x："SEP我不是说了不做方形的吗？"
  —— 上一轮只把**海面**换成了圆盘（SM_SEP_OceanSphere，R=1200km），海床地形
     SM_SeabedTerrain 仍然是 901x677 的**矩形网格**（actor scale 12 ⇒ 24.4km x 18.3km），
     它的四条直边 / 四个直角透过半透明水面清晰可见 ⇒ 用户眼里的"方形/矩形地形"就是它。

做法（不重算高度场，只换采样形状）：
  · 输入 seabed_vertices_radial.bin（901x677 水深 m，覆盖 24384m x 18288m）
  · 输出**极坐标圆盘**：中心 1 点 + NR 环 x NA 方位，半径 R0=6m 到 RIM=30000m
    - r <= 12200m：双线性采样原水深场（真实环礁起伏，与旧网格同一份数据）
    - r >  12200m：平滑过渡到 300~320m 深海平原（圆形，无边界直角）
  · z = 100000 - depth（cm，绝对世界坐标口径，与 SeaLevel 水面 z=100000 对齐）
  · 单位 cm、actor scale = 1 ⇒ mesh 真实直径 60km，边界半径 30km
  · UV = 世界 XY / 2000cm（材质按 UV 平铺，远处不吃拉伸）
  · 法线 = 高度场梯度（有限差分），朝 +Z

输出：F:/Workbuddy/SMLDev/_fmodel_fix/SM_SeabedTerrain_disc.obj
"""
import math
import os
import struct

import numpy as np

OUT_DIR = r"F:/Workbuddy/SMLDev/_fmodel_fix"
SRC = os.path.join(OUT_DIR, "seabed_vertices_radial.bin")
OUT = os.path.join(OUT_DIR, "SM_SeabedTerrain_disc.obj")

# 源高度场世界覆盖（与 build_seabed_radial.py 一致）
SRC_W = 24384.0     # m
SRC_D = 18288.0     # m

RIM = 30000.0       # 圆盘半径 m（30km：水面半透明，2km 外基本看不见底，30km 绰绰有余）
R_FAITHFUL = 12200.0  # 该半径内直接用原高度场
R0 = 6.0            # 最内环半径 m
NR = 190            # 环数
NA = 384            # 方位数
SEA_Z = 100000.0    # 水面世界 z（cm）


def load_field():
    with open(SRC, "rb") as f:
        nx, ny = struct.unpack("<ii", f.read(8))
        raw = f.read()
    a = np.frombuffer(raw, dtype="<f4").astype(np.float64)
    assert a.size == nx * ny, (a.size, nx * ny)
    return a.reshape(ny, nx), nx, ny


def bilinear(field, nx, ny, xm, ym):
    """世界米坐标 -> 水深 m（超出范围钳制到边缘）。"""
    u = (xm / SRC_W + 0.5) * (nx - 1)
    v = (0.5 - ym / SRC_D) * (ny - 1)
    u = np.clip(u, 0.0, nx - 1.001)
    v = np.clip(v, 0.0, ny - 1.001)
    i0 = np.floor(u).astype(np.int64)
    j0 = np.floor(v).astype(np.int64)
    fu = u - i0
    fv = v - j0
    h00 = field[j0, i0]
    h01 = field[j0, i0 + 1]
    h10 = field[j0 + 1, i0]
    h11 = field[j0 + 1, i0 + 1]
    return (h00 * (1 - fu) * (1 - fv) + h01 * fu * (1 - fv)
            + h10 * (1 - fu) * fv + h11 * fu * fv)


def ring_radii():
    q = (RIM / R0) ** (1.0 / (NR - 1))
    return np.array([R0 * (q ** k) for k in range(NR)], dtype=np.float64)


def main():
    field, nx, ny = load_field()
    print("[disc] source %dx%d  depth %.1f..%.1f m" % (nx, ny, field.min(), field.max()))

    radii = ring_radii()
    ang = np.array([2.0 * math.pi * i / NA for i in range(NA)], dtype=np.float64)
    ca, sa = np.cos(ang), np.sin(ang)

    # ---- 极坐标顶点（中心 1 点 + NR*NA）----
    X = [0.0]
    Y = [0.0]
    for r in radii:
        X.extend((r * ca).tolist())
        Y.extend((r * sa).tolist())
    X = np.array(X)
    Y = np.array(Y)
    R = np.sqrt(X * X + Y * Y)

    depth = bilinear(field, nx, ny, X, Y)
    # 12.2km 外用深海平原：从该处的实际深度平滑过渡到 315m
    far = np.clip((R - R_FAITHFUL) / (RIM - R_FAITHFUL), 0.0, 1.0)
    deep_target = 312.0
    w = np.clip((R - R_FAITHFUL) / 3000.0, 0.0, 1.0)   # 3km 内完成过渡
    # 远端单调加深到 300m，避免"远处反而变浅"的视觉反转
    depth = depth * (1.0 - w) + (deep_target - 12.0 * far) * w

    Z = SEA_Z - depth * 100.0        # m -> cm

    # ---- 法线：高度场梯度 ----
    eps = 25.0                       # cm
    dzdx = np.zeros_like(Z)
    dzdy = np.zeros_like(Z)
    # 用极坐标邻域近似：沿 X / Y 做差分代价高，这里用解析近似（径向坡度）
    # 用简单做法：对每个顶点用它在高度场上的梯度（中心差分，米制）
    gx = np.zeros_like(depth)
    gy = np.zeros_like(depth)
    d = 60.0  # 采样步长 m
    gx = (bilinear(field, nx, ny, X + d, Y) - bilinear(field, nx, ny, X - d, Y)) / (2 * d)
    gy = (bilinear(field, nx, ny, X, Y + d) - bilinear(field, nx, ny, X, Y - d)) / (2 * d)
    # 外圈淡出坡度（深海平原是平的）
    gx *= (1.0 - w)
    gy *= (1.0 - w)
    NXv, NYv, NZv = -gx * 100.0, -gy * 100.0, np.ones_like(depth) * 100.0
    ln = np.sqrt(NXv * NXv + NYv * NYv + NZv * NZv)
    NXv, NYv, NZv = NXv / ln, NYv / ln, NZv / ln

    def vid(ring, i):
        if ring == 0:
            return 0
        return 1 + (ring - 1) * NA + (i % NA)

    tris = []
    for i in range(NA):
        tris.append((0, vid(1, i), vid(1, i + 1)))
    for k in range(1, NR):
        for i in range(NA):
            a, b = vid(k, i), vid(k, i + 1)
            c, d2 = vid(k + 1, i), vid(k + 1, i + 1)
            tris.append((a, c, b))
            tris.append((b, c, d2))
    tris = np.array(tris, dtype=np.int64)
    p0, p1, p2 = tris[len(tris) // 2]
    v1 = np.array([X[p1] - X[p0], Y[p1] - Y[p0], Z[p1] - Z[p0]])
    v2 = np.array([X[p2] - X[p0], Y[p2] - Y[p0], Z[p2] - Z[p0]])
    if np.cross(v1, v2)[2] < 0:
        tris = tris[:, [0, 2, 1]]
        print("[disc] winding flipped to +Z")
    else:
        print("[disc] winding ok (+Z)")

    # ---- 写 OBJ（cm 单位）----
    n = len(X)
    with open(OUT, "w", encoding="ascii") as f:
        f.write("# SEP seabed disc R=%.0fm rim=%.0fm rings=%d sectors=%d\n" % (SRC_W / 2, RIM, NR, NA))
        f.write("o SM_SeabedTerrain\n")
        for i in range(n):
            f.write("v %.1f %.1f %.1f\n" % (X[i] * 100.0, Y[i] * 100.0, Z[i]))
        for i in range(n):
            f.write("vn %.6f %.6f %.6f\n" % (NXv[i], NYv[i], NZv[i]))
        for i in range(n):
            f.write("vt %.6f %.6f\n" % (X[i] * 100.0 / 2000.0, Y[i] * 100.0 / 2000.0))
        for t in tris:
            a, b, c = int(t[0]) + 1, int(t[1]) + 1, int(t[2]) + 1
            f.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (a, a, a, b, b, b, c, c, c))

    print("[disc] verts=%d tris=%d -> %s (%.1f MB)"
          % (n, len(tris), OUT, os.path.getsize(OUT) / 1e6))
    print("[disc] depth center=%.1fm r=2km=%.1f r=6km=%.1f r=12km=%.1f r=30km=%.1f"
          % (depth[0],
             depth[np.searchsorted(radii, 2000.0) * NA + 1],
             depth[np.searchsorted(radii, 6000.0) * NA + 1],
             depth[np.searchsorted(radii, 12000.0) * NA + 1],
             depth[-1]))


if __name__ == "__main__":
    main()
