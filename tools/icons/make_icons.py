"""Renders Ember Realms' item icons into one atlas: games/realms/assets/ui/items.png.

Each item (by its id in shared/Battle.cpp's list, counted from 1) gets a 128 x 128 picture, 8 to a row: the
real model where the game has one (the class weapons and shields, the helmet, the boots, the clothes, all
taken from the built hero files), otherwise a small model made here (rings, amulets, belts, bracers). Drawn
by a little software rasteriser (no GPU needed): lit, outlined, with a soft shadow, on a clear background.

    python3 tools/icons/make_icons.py            (after tools/hero/build_mannequin.py)
"""
import os
import sys

import numpy as np
import trimesh
from PIL import Image, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HEROES = os.path.join(ROOT, "games", "realms", "assets", "heroes")
OUT = os.path.join(ROOT, "games", "realms", "assets", "ui", "items.png")
ICON, SS, COLS = 128, 3, 8  # icon size, supersampling, icons a row


# ------------------------------------------------------------------------------------------
# Meshes: (V, F, per-face colour (n, 3) or None, UV, texture (h, w, 3) or None)
# ------------------------------------------------------------------------------------------
class Part:
    def __init__(self, V, F, color=None, uv=None, tex=None):
        self.V, self.F = np.asarray(V, float), np.asarray(F, int)
        self.color = color
        self.uv, self.tex = uv, tex


_scenes = {}


def from_hero(file, node, tint=None, keep=None):
    if file not in _scenes:
        _scenes[file] = trimesh.load(os.path.join(HEROES, file))
    s = _scenes[file]
    g = s.geometry[s.graph[node][1]]
    V, F = np.asarray(g.vertices), np.asarray(g.faces)
    uv = np.asarray(g.visual.uv) if getattr(g.visual, "uv", None) is not None else None
    if keep is not None:  # (one of a pair: just its own vertices)
        F = F[keep(V[F].mean(axis=1))]
        used, F = np.unique(F, return_inverse=True)
        F = F.reshape(-1, 3)
        V = V[used]
        uv = uv[used] if uv is not None else None
    mat = g.visual.material
    img = getattr(mat, "baseColorTexture", None) or getattr(mat, "image", None)
    tex = np.asarray(img.convert("RGB"), np.float32) / 255.0 if img is not None else None
    if tex is not None and tint is not None:
        lum = tex @ np.array([0.3, 0.55, 0.15])
        tex = np.clip(lum[..., None] / max(lum.mean(), 1e-3) * 0.62 * np.array(tint), 0, 1)
    if tex is None:
        col = np.tile(np.array(tint or (0.7, 0.7, 0.7)), (len(F), 1))
        return Part(V, F, col)
    return Part(V, F, uv=uv, tex=tex)


def solid(mesh, rgb):
    return Part(mesh.vertices, mesh.faces, np.tile(np.array(rgb, float), (len(mesh.faces), 1)))


def moved(mesh, t=(0, 0, 0), r=None, s=None):
    m = mesh.copy()
    if r is not None:
        ax, deg = r
        m.apply_transform(trimesh.transformations.rotation_matrix(np.radians(deg), ax))
    if s is not None:
        m.vertices = m.vertices * np.asarray(s, float)
    m.apply_translation(t)
    return m


C = trimesh.creation
COPPER, SILVER, GOLD, IRON = (0.80, 0.45, 0.25), (0.82, 0.84, 0.88), (0.95, 0.74, 0.25), (0.55, 0.57, 0.62)
LEATHER, DARK_LEATHER, ROPE, BONE = (0.55, 0.36, 0.20), (0.34, 0.22, 0.14), (0.76, 0.64, 0.42), (0.90, 0.86, 0.74)


def ring(band, gem=None, gem_r=0.16):
    parts = [solid(moved(C.torus(0.32, 0.075, 48, 16), r=([1, 0, 0], 90)), band)]
    if gem:
        parts.append(solid(moved(C.cylinder(0.12, 0.06, 16), t=(0, 0.36, 0), r=([1, 0, 0], 90)), band))
        parts.append(solid(moved(C.icosphere(2, gem_r), t=(0, 0.44, 0), s=(1, 0.8, 1)), gem))
    return parts


def amulet(chain, pendant):
    parts = [solid(moved(C.torus(0.30, 0.02, 48, 8), s=(1, 1.3, 1), t=(0, 0.16, -0.05)), chain)]
    return parts + pendant


def gem(rgb, r=0.2, at=(0, -0.36, 0.05)):
    return [solid(moved(C.icosphere(1, r), s=(0.85, 1.15, 0.6), t=at), rgb)]


def disc(rgb, inner=None, r=0.24, at=(0, -0.36, 0.0)):
    out = [solid(moved(C.cylinder(r, 0.07, 32), t=at), rgb)]  # (facing the viewer)
    if inner:
        out.append(solid(moved(C.cylinder(r * 0.5, 0.08, 16), t=(at[0], at[1], at[2] + 0.02)), inner))
    return out


def fang():
    return [solid(moved(C.cone(0.1, 0.42, 16), r=([1, 0, 0], 90), t=(0, -0.12, 0.0)), BONE),
            solid(moved(C.cylinder(0.105, 0.07, 16), r=([1, 0, 0], 90), t=(0, -0.12, 0)), DARK_LEATHER)]


def beads(rgb):
    out = []
    for a in np.linspace(0, 2 * np.pi, 22, endpoint=False):
        out.append(solid(C.icosphere(1, 0.055).apply_translation([0.38 * np.sin(a), 0.2 + 0.47 * np.cos(a), 0.0]), rgb))
    out.append(solid(moved(C.icosphere(2, 0.12), t=(0, -0.33, 0)), (0.30, 0.55, 0.75)))
    return out


def belt(strap, buckle):
    return [solid(moved(C.annulus(0.40, 0.46, 0.13, 48), r=([1, 0, 0], 75), s=(1.2, 1, 1)), strap),
            solid(moved(C.box((0.2, 0.17, 0.05)), t=(0, -0.04, 0.47), r=([1, 0, 0], -15)), buckle)]


def rope_belt():
    out = []
    for k in range(3):  # three twisted strands
        m = moved(C.torus(0.44, 0.035, 64, 8), r=([1, 0, 0], 75), s=(1.2, 1, 1), t=(0, 0.02 * (k - 1), 0.0))
        out.append(solid(m, tuple(np.clip(np.array(ROPE) * (0.9 + 0.1 * k), 0, 1))))
    out.append(solid(moved(C.icosphere(1, 0.09), t=(0.08, -0.03, 0.47)), ROPE))
    out.append(solid(moved(C.cylinder(0.03, 0.3, 8), t=(0.12, -0.2, 0.47)), ROPE))
    return out


def bracer(rgb, studs=None):
    up = ([1, 0, 0], 90)  # (an annulus stands along z; a bracer along y)
    out = [solid(moved(C.annulus(0.20, 0.25, 0.5, 32), r=up, s=(1, 1, 0.85)), rgb)]
    for y in (-0.2, 0.2):
        out.append(solid(moved(C.annulus(0.245, 0.27, 0.06, 32), r=up, s=(1, 1, 0.85), t=(0, y, 0)), DARK_LEATHER))
    if studs:
        for y in (-0.08, 0.06):
            for a in np.linspace(-1.0, 1.0, 4):
                out.append(solid(C.icosphere(0, 0.035).apply_translation([0.25 * np.sin(a), y, 0.215 * np.cos(a)]), studs))
    return out


# ------------------------------------------------------------------------------------------
# What each item looks like: (parts, view) where view is "diag" (a weapon, corner to corner), "front",
# "three" (three-quarter), or "flat" (lying, seen from a little above)
# ------------------------------------------------------------------------------------------
K, B, M, R = "Male_Knight.glb", "Male_Barbarian.glb", "Male_Mage.glb", "Male_Rogue.glb"
STEEL, BLUE_STEEL, EMBER, BONE_T = (1.0, 1.02, 1.08), (0.82, 0.92, 1.15), (1.35, 0.72, 0.38), (1.15, 1.08, 0.9)
left_one = lambda c: c[:, 0] > 0  # (the left boot of the pair)

ITEMS = {
    1: ([from_hero(K, "1H_Sword")], "diag"),
    2: ([from_hero(R, "1H_Crossbow")], "three"),
    3: ([from_hero(B, "1H_Axe", tint=BONE_T)], "diag"),
    4: ([from_hero(K, "Cloth_Tunic", tint=(1.05, 0.70, 0.45))], "front"),
    5: ([from_hero(K, "Cloth_Tunic")], "front"),
    6: ([from_hero(K, "Cloth_Tunic", tint=(0.62, 0.80, 0.62))], "front"),
    7: (amulet(DARK_LEATHER, disc(BONE, (0.55, 0.50, 0.42))), "front"),
    8: (amulet(DARK_LEATHER, fang()), "front"),
    9: (ring((0.35, 0.75, 0.72), (0.9, 0.95, 1.0), 0.1), "flat"),
    10: ([from_hero(K, "2H_Sword")], "diag"),
    11: ([from_hero(R, "Knife")], "diag"),
    12: ([from_hero(K, "Cloth_Tunic", tint=(0.72, 0.74, 0.80))], "front"),
    13: ([from_hero(K, "Cloth_Tunic", tint=(0.55, 0.62, 0.85))], "front"),
    14: (amulet(GOLD, gem((1.0, 0.45, 0.10))), "front"),
    15: (amulet(SILVER, disc(GOLD, (0.25, 0.40, 0.85))), "front"),
    16: ([from_hero(M, "1H_Wand")], "diag"),
    17: ([from_hero(K, "Cloth_Tunic", tint=(0.72, 0.52, 0.95))], "front"),
    18: (amulet(DARK_LEATHER, disc((0.55, 0.57, 0.6), (0.35, 0.75, 0.95))), "front"),
    19: (beads((0.85, 0.80, 0.70)), "front"),
    20: ([from_hero(M, "2H_Staff", tint=(0.75, 0.9, 1.35))], "diag"),
    21: ([from_hero(K, "Cloth_Tunic", tint=(0.45, 0.55, 1.05))], "front"),
    22: ([from_hero(B, "2H_Axe")], "diag"),
    23: ([from_hero(M, "Spellbook")], "three"),
    24: ([from_hero(K, "2H_Sword", tint=EMBER)], "diag"),
    25: ([from_hero(K, "Cloth_Tunic", tint=BONE_T)], "front"),
    26: ([from_hero(K, "Cloth_Tunic", tint=(1.15, 0.45, 0.35))], "front"),
    27: (amulet(DARK_LEATHER, [solid(moved(C.capsule(0.3, 0.12), t=(0, -0.4, 0)), BONE)] + gem((0.6, 0.15, 0.12), 0.08, (0, -0.4, 0.12))), "front"),
    28: (amulet(GOLD, gem((0.95, 0.12, 0.10), 0.22, (0, -0.42, 0.03))), "front"),
    29: ([from_hero(K, "Gear_Head_29")], "three"),
    30: ([from_hero(B, "Barbarian_Round_Shield")], "front"),
    31: (bracer(LEATHER), "three"),
    32: ([from_hero(K, "Cloth_Pants")], "front"),
    33: ([from_hero(K, "Gear_Feet_33", keep=left_one)], "three"),
    34: (ring(COPPER), "flat"),
    35: (rope_belt(), "flat"),
    36: ([from_hero(K, "Badge_Shield")], "front"),
    37: (bracer(DARK_LEATHER, IRON), "three"),
    38: ([from_hero(K, "Cloth_Pants", tint=(0.72, 0.74, 0.80))], "front"),
    39: ([from_hero(K, "Gear_Feet_33", keep=left_one, tint=(0.6, 0.85, 1.1))], "three"),
    40: (ring(SILVER, (0.35, 0.55, 1.0)), "flat"),
    41: (belt(LEATHER, GOLD), "flat"),
    # the swords, by metal (each wears its own palette in the hero files)
    **{i: ([from_hero(K, f"Gear_Main_{i}")], "diag") for i in range(42, 50)},
    # the bows, by wood
    **{i: ([from_hero(K, f"Gear_Main_{i}")], "diag") for i in range(50, 57)},
}


# ------------------------------------------------------------------------------------------
# The rasteriser
# ------------------------------------------------------------------------------------------
def rot(axis, deg):
    return trimesh.transformations.rotation_matrix(np.radians(deg), axis)[:3, :3]


def view_matrix(parts, view):
    V = np.concatenate([p.V for p in parts])
    c = (V.min(axis=0) + V.max(axis=0)) / 2
    if view == "diag":  # longest axis from bottom left to top right, turned a little to show its face
        _, _, vt = np.linalg.svd(V - V.mean(axis=0), full_matrices=False)
        a = vt[0]
        Rm = trimesh.geometry.align_vectors(a, [0, 1, 0])[:3, :3]
        return rot([0, 0, 1], -45) @ rot([0, 1, 0], 20) @ Rm, c
    if view == "three":
        return rot([1, 0, 0], 18) @ rot([0, 1, 0], -35), c
    if view == "flat":
        return rot([1, 0, 0], 32), c
    return rot([1, 0, 0], 8) @ rot([0, 1, 0], -12), c


def render(parts, view):
    Rm, c = view_matrix(parts, view)
    N = ICON * SS
    W = [((p.V - c) @ Rm.T) for p in parts]
    allv = np.concatenate(W)
    span = max(np.ptp(allv[:, 0]), np.ptp(allv[:, 1]))
    scale = N * 0.80 / span
    mid = (allv.min(axis=0) + allv.max(axis=0)) / 2
    zbuf = np.full((N, N), -np.inf)
    col = np.zeros((N, N, 3))
    nrm = np.zeros((N, N, 3))
    light = np.array([-0.45, 0.65, 0.62])
    light /= np.linalg.norm(light)
    for p, Vw in zip(parts, W):
        P = np.empty_like(Vw)
        P[:, 0] = (Vw[:, 0] - mid[0]) * scale + N / 2
        P[:, 1] = N / 2 - (Vw[:, 1] - mid[1]) * scale
        P[:, 2] = Vw[:, 2]
        tri = P[p.F]
        fn = np.cross(Vw[p.F][:, 1] - Vw[p.F][:, 0], Vw[p.F][:, 2] - Vw[p.F][:, 0])
        fn /= np.linalg.norm(fn, axis=1, keepdims=True) + 1e-12
        vn = np.zeros_like(Vw)
        for k in range(3):
            np.add.at(vn, p.F[:, k], fn)
        vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
        for f in range(len(p.F)):
            t = tri[f]
            x0, y0 = np.floor(t[:, :2].min(axis=0)).astype(int)
            x1, y1 = np.ceil(t[:, :2].max(axis=0)).astype(int)
            x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, N - 1), min(y1, N - 1)
            if x1 < x0 or y1 < y0:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            a, b, cc = t[0], t[1], t[2]
            den = (b[1] - cc[1]) * (a[0] - cc[0]) + (cc[0] - b[0]) * (a[1] - cc[1])
            if abs(den) < 1e-12:
                continue
            w0 = ((b[1] - cc[1]) * (gx - cc[0]) + (cc[0] - b[0]) * (gy - cc[1])) / den
            w1 = ((cc[1] - a[1]) * (gx - cc[0]) + (a[0] - cc[0]) * (gy - cc[1])) / den
            w2 = 1 - w0 - w1
            ins = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
            if not ins.any():
                continue
            z = w0 * a[2] + w1 * b[2] + w2 * cc[2]
            yy, xx = np.nonzero(ins)
            yy, xx = yy + y0, xx + x0
            zz = z[ins]
            front = zz > zbuf[yy, xx]
            if not front.any():
                continue
            yy, xx, zz = yy[front], xx[front], zz[front]
            bw = np.stack([w0[ins][front], w1[ins][front], w2[ins][front]], axis=1)
            n = bw @ vn[p.F[f]]
            if n.mean(axis=0) @ np.array([0, 0, 1.0]) < 0:
                n = -n  # (two-sided: the inside of a shell lights like its outside)
            if p.tex is not None:
                uv = bw @ p.uv[p.F[f]]
                th, tw = p.tex.shape[:2]
                px = np.clip(((uv[:, 0] % 1.0) * tw).astype(int), 0, tw - 1)
                py = np.clip(((1.0 - uv[:, 1] % 1.0) * th).astype(int), 0, th - 1)
                cpx = p.tex[py, px]
            else:
                cpx = np.tile(p.color[f], (len(zz), 1))
            zbuf[yy, xx] = zz
            col[yy, xx] = cpx
            nrm[yy, xx] = n
    mask = np.isfinite(zbuf)
    nn = nrm / (np.linalg.norm(nrm, axis=2, keepdims=True) + 1e-9)
    diff = np.clip(nn @ light, 0, 1)
    half = light + np.array([0, 0, 1.0])
    half /= np.linalg.norm(half)
    spec = np.clip(nn @ half, 0, 1) ** 24 * 0.35
    rim = (1 - np.clip(nn[..., 2], 0, 1)) ** 3 * 0.35
    shade = col * (0.42 + 0.78 * diff)[..., None] + (spec + rim)[..., None]
    rgb = np.clip(shade, 0, 1)
    img = np.zeros((N, N, 4))
    img[..., :3] = rgb
    img[..., 3] = mask
    big = Image.fromarray((img * 255).astype(np.uint8), "RGBA")
    # a dark outline, and a soft shadow down and to the right
    alpha = big.split()[3]
    outline = alpha.filter(ImageFilter.MaxFilter(2 * SS + 1))
    shadow = alpha.filter(ImageFilter.GaussianBlur(4 * SS)).point(lambda v: int(v * 0.55))
    canvas = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    canvas.paste(Image.new("RGBA", (N, N), (0, 0, 0, 255)), (3 * SS, 4 * SS), shadow)
    canvas.paste(Image.new("RGBA", (N, N), (22, 16, 12, 255)), (0, 0), outline)
    canvas.alpha_composite(big)
    return canvas.resize((ICON, ICON), Image.LANCZOS)


def main():
    count = max(ITEMS)
    rows = (count + COLS - 1) // COLS
    atlas = Image.new("RGBA", (COLS * ICON, rows * ICON), (0, 0, 0, 0))
    for item, (parts, view) in sorted(ITEMS.items()):
        icon = render(parts, view)
        k = item - 1
        atlas.paste(icon, ((k % COLS) * ICON, (k // COLS) * ICON))
        print(f"item {item}: {sum(len(p.F) for p in parts)} tris")
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    atlas.save(OUT, optimize=True)
    print(f"wrote {OUT} ({atlas.size[0]}x{atlas.size[1]})")


if __name__ == "__main__":
    main()
