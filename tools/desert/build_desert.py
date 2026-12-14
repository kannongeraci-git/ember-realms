"""Ember Realms: the Sunscar's (the desert zone's) art, built for the game.

    python3 build_desert.py <KayKit-Medieval-Hexagon-Pack folder> <KayKit-Dungeon-Remastered folder>

Makes games/realms/assets/desert/:
  hexagons_desert.png    KayKit's hex palette with its greens turned to sand and dry scrub, its greys to red sandstone
  sand_hex, sand_road_A..M, dune_A..C, cliff_A..C, sandrock_A/C/E
                         KayKit's own tiles, hills, mountains and rocks (CC0, Kay Lousberg), pointed at that palette
  palm_A.glb, palm_B.glb date palms, made here (CC0)
  pyramid.glb            the Valley of Kings' stepped pyramid, its door on the +Z side, made here (CC0)
and copies the red KayKit buildings (Palmwell's houses) into assets/hex and a few more dungeon pieces into
assets/dungeon (the Buried Tomb's).
"""

import json
import math
import os
import shutil
import sys

import numpy as np
import pygltflib as gl
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "..", "..", "games", "realms", "assets")
OUT = os.path.join(ASSETS, "desert")

# --- the palette ------------------------------------------------------------------------------------------
# KayKit's palette is 8 x 4 swatches (128 x 256 pixels each), each a vertical gradient. Some are remapped to
# new gradients (top colour, bottom colour); the rest are kept.
REMAP = {
    (1, 0): ((251, 240, 214), (230, 206, 160)),  # white (snow caps): pale sand
    (2, 0): ((226, 170, 120), (184, 112, 72)),   # light grey (rock): sandstone
    (3, 0): ((190, 118, 76), (140, 76, 48)),     # dark grey: darker sandstone
    (4, 1): ((170, 160, 84), (120, 108, 52)),    # green: dry scrub
    (0, 2): ((240, 212, 152), (212, 162, 92)),   # grass (the tiles' tops): sand
    (1, 2): ((138, 140, 66), (92, 90, 42)),      # green (tree tops): dusty olive
    (2, 2): ((214, 150, 100), (160, 92, 60)),    # grey: sandstone
    (3, 3): ((138, 140, 66), (92, 90, 42)),      # green: dusty olive
}


def build_palette(pack):
    src = os.path.join(pack, "addons", "kaykit_medieval_hexagon_pack", "Assets", "gltf", "tiles", "base", "hexagons_medieval.png")
    if not os.path.exists(src):
        src = os.path.join(ASSETS, "hex", "hexagons_medieval.png")
    im = np.array(Image.open(src).convert("RGBA")).astype(np.float32)
    h, w = im.shape[:2]
    cw, ch = w // 8, h // 4
    for (cx, cy), (top, bottom) in REMAP.items():
        y = np.linspace(0.0, 1.0, ch)[:, None, None]
        grad = np.array(top, np.float32)[None, None, :] * (1 - y) + np.array(bottom, np.float32)[None, None, :] * y
        im[cy * ch:(cy + 1) * ch, cx * cw:(cx + 1) * cw, :3] = grad
    Image.fromarray(im.clip(0, 255).astype(np.uint8)).save(os.path.join(OUT, "hexagons_desert.png"))


def find(root, name):
    for d, _, files in os.walk(root):
        if name in files:
            return os.path.join(d, name)
    raise FileNotFoundError(name)


def recolour(pack, src_name, dst_name):
    """A copy of a KayKit .gltf (and its .bin) that uses the desert palette."""
    src = find(pack, src_name + ".gltf")
    g = json.load(open(src))
    for im in g.get("images", []):
        im["uri"] = "hexagons_desert.png"
    bin_src = os.path.join(os.path.dirname(src), g["buffers"][0]["uri"])
    g["buffers"][0]["uri"] = dst_name + ".bin"
    shutil.copyfile(bin_src, os.path.join(OUT, dst_name + ".bin"))
    json.dump(g, open(os.path.join(OUT, dst_name + ".gltf"), "w"), indent=1)


def copy_gltf(pack, name, dest):
    src = find(pack, name + ".gltf")
    g = json.load(open(src))
    shutil.copyfile(src, os.path.join(dest, name + ".gltf"))
    shutil.copyfile(os.path.join(os.path.dirname(src), g["buffers"][0]["uri"]), os.path.join(dest, g["buffers"][0]["uri"]))


# --- simple mesh building -----------------------------------------------------------------------------------
class MeshOut:
    """Collects triangles per material and writes a static .glb."""

    def __init__(self):
        self.groups = {}  # material name -> (colour, roughness, [verts], [normals], [indices])

    def group(self, name, colour, rough=0.8):
        if name not in self.groups:
            self.groups[name] = (colour, rough, [], [], [])
        return self.groups[name]

    def tri(self, name, a, b, c, colour, rough=0.8, two_sided=False):
        _, _, V, N, I = self.group(name, colour, rough)
        a, b, c = (np.asarray(x, np.float32) for x in (a, b, c))
        n = np.cross(b - a, c - a)
        if np.linalg.norm(n) < 1e-9:
            return
        n /= np.linalg.norm(n)
        base = len(V)
        V += [a, b, c]
        N += [n, n, n]
        I += [base, base + 1, base + 2]
        if two_sided:
            base = len(V)
            V += [a, c, b]
            N += [-n, -n, -n]
            I += [base, base + 1, base + 2]

    def quad(self, name, a, b, c, d, colour, rough=0.8, two_sided=False):
        self.tri(name, a, b, c, colour, rough, two_sided)
        self.tri(name, a, c, d, colour, rough, two_sided)

    def save(self, path, name):
        g = gl.GLTF2(asset=gl.Asset(version="2.0", generator="Ember Realms desert builder"))
        g.scenes = [gl.Scene(nodes=[0])]
        g.scene = 0
        data = bytearray()

        def view(raw, target):
            nonlocal data
            while len(data) % 4:
                data += b"\0"
            off = len(data)
            data += raw
            g.bufferViews.append(gl.BufferView(buffer=0, byteOffset=off, byteLength=len(raw), target=target))
            return len(g.bufferViews) - 1

        def accessor(arr, kind, comp, target, minmax=False):
            arr = np.ascontiguousarray(arr)
            a = gl.Accessor(bufferView=view(arr.tobytes(), target), componentType=comp, count=int(arr.shape[0]), type=kind)
            if minmax:
                a.min = arr.min(axis=0).astype(float).tolist()
                a.max = arr.max(axis=0).astype(float).tolist()
            g.accessors.append(a)
            return len(g.accessors) - 1

        prims = []
        for mname, (colour, rough, V, N, I) in self.groups.items():
            g.materials.append(gl.Material(name=mname, pbrMetallicRoughness=gl.PbrMetallicRoughness(baseColorFactor=list(colour) + [1.0], metallicFactor=0.0, roughnessFactor=rough)))
            attrs = gl.Attributes(POSITION=accessor(np.array(V, np.float32), "VEC3", 5126, 34962, True), NORMAL=accessor(np.array(N, np.float32), "VEC3", 5126, 34962))
            prims.append(gl.Primitive(attributes=attrs, indices=accessor(np.array(I, np.uint32).reshape(-1, 1), "SCALAR", 5125, 34963), material=len(g.materials) - 1))
        g.meshes = [gl.Mesh(name=name, primitives=prims)]
        g.nodes = [gl.Node(name=name, mesh=0)]
        while len(data) % 4:
            data += b"\0"
        g.buffers = [gl.Buffer(byteLength=len(data))]
        g.set_binary_blob(bytes(data))
        g.save_binary(path)


def ring(centre, radius, axis_u, axis_v, n):
    return [np.asarray(centre) + radius * (math.cos(2 * math.pi * k / n) * axis_u + math.sin(2 * math.pi * k / n) * axis_v) for k in range(n)]


def build_palm(name, seed, height, lean, fronds):
    rng = np.random.default_rng(seed)
    m = MeshOut()
    bark = (0.42, 0.3, 0.18)
    bark_dark = (0.3, 0.2, 0.12)
    leaf = (0.33, 0.47, 0.16)
    leaf_dark = (0.24, 0.36, 0.12)
    # the trunk: a curve leaning one way, banded, thinning to the top
    segs = 9
    lean_dir = np.array([math.cos(lean), 0.0, math.sin(lean)])
    pts = []
    for k in range(segs + 1):
        t = k / segs
        pts.append(np.array([0.0, height * t, 0.0]) + lean_dir * (height * 0.22) * t * t)
    sides = 7
    rings = []
    for k, p in enumerate(pts):
        nxt = pts[min(k + 1, segs)] - pts[max(k - 1, 0)]
        ax = nxt / np.linalg.norm(nxt)
        u = np.cross(ax, [0, 0, 1.0])
        u /= np.linalg.norm(u)
        v = np.cross(ax, u)
        rings.append(ring(p, 0.24 - 0.1 * k / segs + (0.03 if k % 2 else 0.0), u, v, sides))
    for k in range(segs):
        col = bark if k % 2 == 0 else bark_dark
        for s in range(sides):
            a, b = rings[k][s], rings[k][(s + 1) % sides]
            c, d = rings[k + 1][(s + 1) % sides], rings[k + 1][s]
            m.quad("bark" if k % 2 == 0 else "bark2", a, d, c, b, col, 0.9)
    top = pts[-1]
    # dates under the crown
    for k in range(5):
        a = 2 * math.pi * k / 5 + rng.random()
        c = top + np.array([math.cos(a) * 0.25, -0.25, math.sin(a) * 0.25])
        r = 0.12
        for s in range(6):
            a0, a1 = 2 * math.pi * s / 6, 2 * math.pi * (s + 1) / 6
            p0 = c + np.array([math.cos(a0) * r, 0, math.sin(a0) * r])
            p1 = c + np.array([math.cos(a1) * r, 0, math.sin(a1) * r])
            m.tri("dates", c + np.array([0, r, 0]), p1, p0, (0.55, 0.28, 0.1), 0.6)
            m.tri("dates", c - np.array([0, r, 0]), p0, p1, (0.55, 0.28, 0.1), 0.6)
    # the fronds: arching, drooping strips with a fold down the middle
    for k in range(fronds):
        a = 2 * math.pi * k / fronds + rng.random() * 0.4
        out = np.array([math.cos(a), 0.0, math.sin(a)])
        side = np.cross([0, 1.0, 0], out)
        length = 2.6 + rng.random() * 0.8
        rise = 0.6 + rng.random() * 0.4
        n = 8
        spine, widths = [], []
        for i in range(n + 1):
            t = i / n
            spine.append(top + out * length * t + np.array([0, rise * math.sin(math.pi * t * 0.6) - 1.6 * t * t, 0]))
            widths.append(0.5 * math.sin(math.pi * min(1.0, t * 1.15)) + 0.04)
        col = leaf if k % 2 == 0 else leaf_dark
        for i in range(n):
            for sgn in (1, -1):
                a0 = spine[i] + side * widths[i] * sgn - np.array([0, 0.12 * widths[i], 0])
                a1 = spine[i + 1] + side * widths[i + 1] * sgn - np.array([0, 0.12 * widths[i + 1], 0])
                m.quad("leaf" if k % 2 == 0 else "leaf2", spine[i], a0, a1, spine[i + 1], col, 0.7, two_sided=True)
    m.save(os.path.join(OUT, name + ".glb"), name)


def build_pyramid():
    """A stepped pyramid: four tiers of sandstone, a capstone of gold, a dark doorway in its south (+Z) face."""
    m = MeshOut()
    stone = (0.82, 0.62, 0.4)
    stone_dark = (0.7, 0.5, 0.32)
    base, tier_h, tiers = 11.0, 1.7, 4

    def box(x0, x1, y0, y1, z0, z1, mat, col):
        P = lambda x, y, z: np.array([x, y, z], float)
        m.quad(mat, P(x0, y1, z0), P(x0, y1, z1), P(x1, y1, z1), P(x1, y1, z0), col)  # top
        m.quad(mat, P(x0, y0, z1), P(x1, y0, z1), P(x1, y1, z1), P(x0, y1, z1), col)  # +z
        m.quad(mat, P(x1, y0, z0), P(x0, y0, z0), P(x0, y1, z0), P(x1, y1, z0), col)  # -z
        m.quad(mat, P(x1, y0, z1), P(x1, y0, z0), P(x1, y1, z0), P(x1, y1, z1), col)  # +x
        m.quad(mat, P(x0, y0, z0), P(x0, y0, z1), P(x0, y1, z1), P(x0, y1, z0), col)  # -x

    for k in range(tiers):
        half = base / 2 * (1 - k / (tiers + 0.6))
        box(-half, half, k * tier_h, (k + 1) * tier_h, -half, half, "stone" if k % 2 == 0 else "stone2", stone if k % 2 == 0 else stone_dark)
    # the top: a small sloped cap in gold
    half = base / 2 * (1 - tiers / (tiers + 0.6))
    y = tiers * tier_h
    apex = np.array([0, y + 1.6, 0])
    corners = [np.array(c) for c in ((-half, y, -half), (half, y, -half), (half, y, half), (-half, y, half))]
    for i in range(4):
        m.tri("gold", corners[i], apex, corners[(i + 1) % 4], (0.95, 0.75, 0.3), 0.35)
    # the door: a dark recess in the lowest tier's south face, with a lintel
    half0 = base / 2
    box(-1.0, 1.0, 0.0, 2.2, half0 - 0.05, half0 + 0.02, "door", (0.05, 0.035, 0.03))
    box(-1.5, 1.5, 2.2, 2.7, half0 - 0.1, half0 + 0.35, "lintel", (0.66, 0.46, 0.28))
    m.save(os.path.join(OUT, "pyramid.glb"), "pyramid")


def main():
    pack = sys.argv[1] if len(sys.argv) > 1 else "/tmp/kk/KayKit-Medieval-Hexagon-Pack-1.0"
    dungeon = sys.argv[2] if len(sys.argv) > 2 else "/tmp/kk/KayKit-Dungeon-Remastered-1.0"
    os.makedirs(OUT, exist_ok=True)
    build_palette(pack)
    recolour(pack, "hex_grass", "sand_hex")
    for t in "ABCDEFGHIJKLM":
        recolour(pack, f"hex_road_{t}", f"sand_road_{t}")
    for t in "ABC":
        recolour(pack, f"hills_{t}", f"dune_{t}")
        recolour(pack, f"mountain_{t}", f"cliff_{t}")
    for t in "ACE":
        recolour(pack, f"rock_single_{t}", f"sandrock_{t}")
    build_palm("palm_A", 1, 5.2, 0.6, 8)
    build_palm("palm_B", 7, 4.2, 2.4, 7)
    build_pyramid()
    for n in ("building_tavern_red", "building_blacksmith_red", "building_market_red", "building_home_A_red", "building_home_B_red",
              "building_well_red", "building_tower_A_red", "building_church_red"):
        copy_gltf(pack, n, os.path.join(ASSETS, "hex"))
    for n in ("pillar_decorated", "banner_patternA_yellow", "coin_stack_large", "coin_stack_medium", "candle_lit", "trunk_large_B"):
        shutil.copyfile(find(dungeon, n + ".gltf.glb"), os.path.join(ASSETS, "dungeon", n + ".gltf.glb"))
    print("desert assets in", os.path.normpath(OUT))


if __name__ == "__main__":
    main()
