"""Builds Ember Realms' male hero template from the blank-faced clay mannequin (Meshy export, T-pose, 1.8 m).

For each class it writes games/realms/assets/heroes/Male_<Class>.glb:
  * the body, decimated for the game, painted with a small palette texture whose blocks the game
    recolours (skin, briefs, waistband); the face is blank on purpose: gear is the customisation;
  * the heroes' skeleton (the KayKit adventurers' bone names and rest rotations) fitted to this body,
    with skin weights, so all 76 animations play on it (only hips and root keep their travel, scaled
    to these legs);
  * the class's weapons in the hand slots (the game shows the ones its style picks).

Run from anywhere:  python3 tools/hero/build_mannequin.py <mannequin.glb>
Needs: numpy, trimesh (+ fast_simplification), pygltflib, scipy, Pillow.
"""

import io
import math
import os
import sys

import numpy as np
import pygltflib as gl
import trimesh
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build_male import (ASSETS, CHILD, CLASSES, DEFORM, OUT_DIR, PARENT, SLOTS, KayKit, Writer, mat_to_quat,  # noqa: E402
                        quat_to_mat, rot_between, seg_dist)

TARGET_FACES = 32000

# The body texture, 512 x 512:
#   top half    two maps of the pelvis, painted with the briefs: the front (left 256 px) and the back
#               (right 256 px), x in [-MAP_X, MAP_X] across, y from MAP_Y1 (top) down to MAP_Y0;
#   bottom half flat blocks of 32 px (block i at column i % 8, row 8 + i // 8): skin, briefs, waistband.
# The game recolours every pixel of exactly the skin colour (see Characters.cpp), so paint skin nowhere else.
SKIN, BRIEFS, BAND = 0, 1, 2
PALETTE = {SKIN: (214, 150, 118), BRIEFS: (92, 84, 76), BAND: (70, 63, 57)}
TEX = 512
MAP_X, MAP_Y0, MAP_Y1 = 0.27, 0.66, 1.08


def block_uv(i):
    bx, by = i % 8, 8 + i // 8
    return ((bx + 0.5) * 32 / TEX, (by + 0.5) * 32 / TEX)


def map_uv(P, back):
    u = np.clip((P[:, 0] + MAP_X) / (2 * MAP_X), 0.004, 0.996) * 0.5 + np.where(back, 0.5, 0.0)
    v = np.clip((MAP_Y1 - P[:, 1]) / (MAP_Y1 - MAP_Y0), 0.004, 0.996) * 0.5
    return np.stack([u, v], axis=1)


def texture_png(region_at):
    img = np.zeros((TEX, TEX, 3), np.uint8)
    img[:] = (255, 0, 255)
    img[TEX // 2:, :] = PALETTE[SKIN]
    for i, c in PALETTE.items():
        bx, by = i % 8, 8 + i // 8
        img[by * 32:by * 32 + 32, bx * 32:bx * 32 + 32] = c
    # the two maps (sampled at pixel centres)
    n = TEX // 2
    xs = (np.arange(n) + 0.5) / n * 2 * MAP_X - MAP_X
    ys = MAP_Y1 - (np.arange(n) + 0.5) / n * (MAP_Y1 - MAP_Y0)
    gx, gy = np.meshgrid(xs, ys)
    for half, back in ((0, False), (1, True)):
        P = np.stack([gx.ravel(), gy.ravel(), np.full(gx.size, -0.2 if back else 0.1)], axis=1)
        reg = region_at(P).reshape(n, n)
        tile = np.zeros((n, n, 3), np.uint8)
        for i, c in PALETTE.items():
            tile[reg == i] = c
        img[:n, half * n:(half + 1) * n] = tile
    buf = io.BytesIO()
    Image.fromarray(img).save(buf, "PNG")
    return buf.getvalue()



# ------------------------------------------------------------------------------------------
# The two bodies. Everything measured on a sculpt (metres, T-pose, facing +z, +x its left) lives here.
# ------------------------------------------------------------------------------------------
class Profile:
    def __init__(self, **kw):
        self.__dict__.update(kw)


MALE = Profile(
    name="Male", briefs=True,
    hips=(0.0, 0.95, -0.035), spine=(0.0, 1.07, -0.025), chest=(0.0, 1.22, -0.035), head=(0.0, 1.475, -0.045), head_end=(0.0, 1.80, -0.01),
    upperarm=(0.205, 1.37, -0.065), lowerarm=(0.490, 1.366, -0.072), wrist=(0.772, 1.370, -0.073), hand=(0.800, 1.366, -0.067),
    hand_end=(0.995, 1.362, -0.068), upperleg=(0.100, 0.89, -0.03), lowerleg=(0.125, 0.50, -0.055), foot=(0.144, 0.10, -0.085),
    toes=(0.165, 0.03, 0.095), toe_end=(0.175, 0.02, 0.205),
    shoulder_x=0.19, arm_min_y=1.18, hip_top=1.0, pec_x=0.15, blend_x=(0.13, 0.29),
    knuckle=0.872, fist_y=1.362, fist_r=0.026, thumb_z=-0.016, thumb_x=0.812, thumb_pivot=(1.366, -0.012), slot_z=-0.072,
    arm_y=1.366, arm_z=-0.068, arm_hang=87.0,
)
FEMALE = Profile(
    name="Female", briefs=False,
    hips=(0.0, 0.93, -0.02), spine=(0.0, 1.06, -0.005), chest=(0.0, 1.22, -0.01), head=(0.0, 1.50, -0.05), head_end=(0.0, 1.80, -0.03),
    upperarm=(0.175, 1.395, -0.06), lowerarm=(0.465, 1.394, -0.059), wrist=(0.772, 1.400, -0.067), hand=(0.795, 1.395, -0.064),
    hand_end=(0.985, 1.388, -0.06), upperleg=(0.095, 0.87, -0.02), lowerleg=(0.135, 0.48, -0.04), foot=(0.151, 0.10, -0.065),
    toes=(0.170, 0.03, 0.10), toe_end=(0.180, 0.02, 0.19),
    shoulder_x=0.17, arm_min_y=1.22, hip_top=1.0, pec_x=0.13, blend_x=(0.11, 0.26),
    knuckle=0.878, fist_y=1.388, fist_r=0.022, thumb_z=-0.022, thumb_x=0.80, thumb_pivot=(1.388, -0.02), slot_z=-0.07,
    arm_y=1.395, arm_z=-0.063, arm_hang=84.5,
)
P = MALE  # the body being built


# ------------------------------------------------------------------------------------------
# The skeleton on this body: measured from cross-sections (metres, facing +z, +x is its left)
# ------------------------------------------------------------------------------------------
def fit_joints():
    A = lambda v: np.array(v, float)
    J = {"root": np.zeros(3), "hips": A(P.hips), "spine": A(P.spine), "chest": A(P.chest), "head": A(P.head)}
    ends = {"head": A(P.head_end)}
    m = lambda v, s: np.array([s * v[0], v[1], v[2]])
    for s, side in ((1.0, "l"), (-1.0, "r")):
        for b in ("upperarm", "lowerarm", "wrist", "hand", "upperleg", "lowerleg", "foot", "toes"):
            J[f"{b}.{side}"] = m(getattr(P, b), s)
        ends[f"hand.{side}"] = m(P.hand_end, s)
        ends[f"toes.{side}"] = m(P.toe_end, s)
        J[f"handslot.{side}"] = np.array([s * P.knuckle, P.fist_y - P.fist_r, P.slot_z])  # in the fist
    return J, ends


def bone_segment(name, J, ends):
    a = J[name]
    b = J[CHILD[name]] if name in CHILD else ends.get(name, a + np.array([0, 0.05, 0]))
    return a, b


# ------------------------------------------------------------------------------------------
# Skin weights for a T-pose body: arms are whatever lies out past the shoulders
# ------------------------------------------------------------------------------------------
GROUPS = {"torso": ["hips", "spine", "chest", "head"], "arm.l": ["upperarm.l", "lowerarm.l", "wrist.l", "hand.l"],
          "arm.r": ["upperarm.r", "lowerarm.r", "wrist.r", "hand.r"], "leg.l": ["upperleg.l", "lowerleg.l", "foot.l", "toes.l"],
          "leg.r": ["upperleg.r", "lowerleg.r", "foot.r", "toes.r"]}
NEIGHBOURS = {"torso": ["upperarm.l", "upperarm.r", "upperleg.l", "upperleg.r"], "arm.l": ["chest"], "arm.r": ["chest"],
              "leg.l": ["hips"], "leg.r": ["hips"]}


def skin_weights(V, F, J, ends):
    bones = [b for b in DEFORM if b != "root"]
    D = np.stack([seg_dist(V, *bone_segment(b, J, ends)) for b in bones], axis=1)
    group_of = {b: g for g, bs in GROUPS.items() for b in bs}
    gnames = list(GROUPS)
    gi = {g: i for i, g in enumerate(gnames)}
    ax = np.abs(V[:, 0])
    # which bones each vertex may belong to
    ok = np.ones_like(D, dtype=bool)
    for k, b in enumerate(bones):
        g = group_of[b]
        if g.startswith("arm"):
            sgn = 1.0 if g.endswith(".l") else -1.0
            ok[:, k] = (V[:, 0] * sgn > P.shoulder_x) & (V[:, 1] > P.arm_min_y)
        elif g.startswith("leg"):
            sgn = 1.0 if g.endswith(".l") else -1.0
            ok[:, k] = (V[:, 1] < P.hip_top) & (V[:, 0] * sgn > -0.005)
    Dm = np.where(ok, D, 1e9)
    nearest = np.argmin(Dm, axis=1)
    label = np.array([gi[group_of[bones[k]]] for k in nearest])
    # far out along the arm is always arm
    label[(V[:, 0] > 0.26) & (V[:, 1] > 1.2)] = gi["arm.l"]
    label[(V[:, 0] < -0.26) & (V[:, 1] > 1.2)] = gi["arm.r"]
    # islands: every group should be one piece; strays join their neighbours' group
    edges = trimesh.geometry.faces_to_edges(F)
    for _ in range(3):
        for g, gidx in gi.items():
            mask = label == gidx
            if not mask.any():
                continue
            e = edges[mask[edges[:, 0]] & mask[edges[:, 1]]]
            comp = trimesh.graph.connected_component_labels(e, node_count=len(V))
            sizes = np.bincount(comp[mask])
            stray = mask & (comp != np.argmax(sizes))
            if stray.any():
                Dg = Dm[stray].copy()
                for k, b in enumerate(bones):
                    if group_of[b] == g:
                        Dg[:, k] = 1e9
                label[stray] = [gi[group_of[bones[k]]] for k in np.argmin(Dg, axis=1)]
    # weights among the group's bones and those it joins on to
    W = np.zeros((len(V), len(bones)))
    for g, gidx in gi.items():
        mask = label == gidx
        if not mask.any():
            continue
        names = GROUPS[g] + NEIGHBOURS[g]
        allowed = [bones.index(b) for b in names]
        d = D[mask][:, allowed].copy()
        Q = V[mask]
        for k, b in enumerate(names):
            if g == "torso" and b.startswith("upperarm"):   # only the top of the shoulder and the pec / lat edge
                d[(Q[:, 1] < 1.25) | (np.abs(Q[:, 0]) < P.pec_x), k] = 1e9
            if g == "torso" and b.startswith("upperleg"):   # only the hips' underside
                d[Q[:, 1] > P.hip_top, k] = 1e9
                sgn = 1.0 if b.endswith(".l") else -1.0
                d[Q[:, 0] * sgn < -0.01, k] = 1e9
        w = np.exp(-(d - d.min(axis=1, keepdims=True)) / 0.022)
        W[np.ix_(mask, allowed)] = w
    W /= W.sum(axis=1, keepdims=True)
    # the shoulders: a T-pose arm hands over to the chest gradually across the shoulder, so the armpits,
    # lats and rear delts stretch smoothly when the arms come down
    chest = bones.index("chest")
    for side, sgn in (("l", 1.0), ("r", -1.0)):
        ua = bones.index(f"upperarm.{side}")
        x = V[:, 0] * sgn
        zone = (x > P.blend_x[0] - 0.03) & (x < P.blend_x[1] + 0.03) & (V[:, 1] > 1.12)
        t = np.clip((x[zone] - P.blend_x[0]) / (P.blend_x[1] - P.blend_x[0]), 0, 1)
        t = t * t * (3 - 2 * t)
        Wz = np.zeros((zone.sum(), len(bones)))
        Wz[:, ua] = t
        Wz[:, chest] = 1 - t
        W[zone] = Wz
    # soften joints across the surface, then keep the 4 strongest
    adj = trimesh.graph.edges_to_coo(edges, count=len(V)).tocsr()
    adj = adj + adj.T
    deg = np.asarray(adj.sum(axis=1)).ravel()
    deg[deg == 0] = 1
    for _ in range(5):
        W = 0.5 * W + 0.5 * (adj @ W) / deg[:, None]
    top = np.argsort(-W, axis=1)[:, :4]
    tw = np.take_along_axis(W, top, axis=1)
    tw /= tw.sum(axis=1, keepdims=True)
    joint_index = {b: DEFORM.index(b) for b in bones}
    joints = np.vectorize(lambda k: joint_index[bones[k]])(top)
    return joints.astype(np.uint16), tw.astype(np.float32), label, gnames


# ------------------------------------------------------------------------------------------
# Briefs (modelled on the body; just coloured): measured on the sculpt
# ------------------------------------------------------------------------------------------
def regions(V, lower=None):
    region = np.full(len(V), SKIN)
    if lower is None:
        lower = np.ones(len(V), bool)
    ax = np.abs(V[:, 0])
    front = V[:, 2] > -0.03
    bottom = np.where(front, 0.785 + 0.09 * (1 - np.exp(-ax / 0.07)), 0.80 + 1.9 * ax ** 2)
    top = 0.989
    briefs = lower & (V[:, 1] <= top) & (V[:, 1] >= bottom)
    region[briefs] = BRIEFS
    band_lo = np.where(front, 0.952, 0.968)
    region[briefs & (V[:, 1] >= band_lo)] = BAND
    return region



# ------------------------------------------------------------------------------------------
# Hands: the sculpt's open, flat hands are closed into fists (palms face down in the T-pose, thumbs
# forward, fingers from the knuckles at |x| = KNUCKLE). The fingers roll down round a bar along z.
# ------------------------------------------------------------------------------------------
FIST_MAX = math.radians(255)


def smooth01(t):
    t = np.clip(t, 0.0, 1.0)
    return t * t * (3 - 2 * t)


def make_fists(V):
    V = V.copy()
    ax = np.abs(V[:, 0])
    sgn = np.sign(V[:, 0])
    # fingers: a bend deformer round the axis (P.knuckle, P.fist_y - P.fist_r) along z
    fz = smooth01((P.thumb_z - V[:, 2]) / 0.006)          # 1 on the finger side, fading over the web
    fing = (ax > P.knuckle) & (fz > 0)
    d = ax[fing] - P.knuckle
    h = V[fing, 1] - P.fist_y
    phi = np.minimum(d / P.fist_r, FIST_MAX)
    extra = np.maximum(d - FIST_MAX * P.fist_r, 0.0)        # past the end of the roll: straight on, tangent
    r = P.fist_r + h
    cx, cy = P.knuckle, P.fist_y - P.fist_r
    nx = cx + r * np.sin(phi) + extra * np.cos(phi)
    ny = cy + r * np.cos(phi) - extra * np.sin(phi)
    w = fz[fing]
    V[fing, 0] = sgn[fing] * (ax[fing] * (1 - w) + nx * w)
    V[fing, 1] = V[fing, 1] * (1 - w) + ny * w
    # thumb: folds down across the front of the fingers (about an axis along x)
    tz = smooth01((V[:, 2] - P.thumb_z) / 0.006)
    thumb = (ax > P.thumb_x) & (tz > 0)
    a = math.radians(80) * smooth01((ax[thumb] - P.thumb_x) / 0.045) * tz[thumb]
    py, pz = P.thumb_pivot
    y, z = V[thumb, 1] - py, V[thumb, 2] - pz
    V[thumb, 1] = py + y * np.cos(a) - z * np.sin(a)
    V[thumb, 2] = pz + y * np.sin(a) + z * np.cos(a)
    return V


# ------------------------------------------------------------------------------------------
# Arms: KayKit's animations hold the arms well out from their chunky bodies. On this one they go down
# to the sides: while an arm hangs (points down at all), it's turned in toward the body and forward.
# Clips where both hands share a weapon (or aim, or block) keep their arms as they are; one-handed
# clips only turn the off (left) arm.
# ------------------------------------------------------------------------------------------
ARM_IN, ARM_FWD = math.radians(30), math.radians(28)


def axis_angle(axis, a):
    axis = np.asarray(axis, float) / np.linalg.norm(axis)
    x, y, z = axis
    c, s_ = math.cos(a), math.sin(a)
    C = 1 - c
    return np.array([[c + x * x * C, x * y * C - z * s_, x * z * C + y * s_],
                     [y * x * C + z * s_, c + y * y * C, y * z * C - x * s_],
                     [z * x * C - y * s_, z * y * C + x * s_, c + z * z * C]])


def arms_turned(clip):
    if clip.startswith(("2H_", "Dualwield", "Block", "1H_Ranged", "2H_Ranged", "T-Pose")):
        return ()
    if clip.startswith("1H_Melee") or clip in ("Throw",):
        return ("l",)
    return ("l", "r")


def settle_arm(qs, side, chest_rest, extra=0.0):
    """qs: (n, 4) local rotations (x, y, z, w) of upperarm.<side> under the chest. Returns them turned."""
    out = np.empty_like(qs)
    sgn = 1.0 if side == "l" else -1.0
    Rc = chest_rest  # chest's rest rotation in the world: chest space -> body space
    for i, q in enumerate(qs):
        R = quat_to_mat(q)
        e = Rc @ (R @ np.array([0.0, 1.0, 0.0]))          # the arm's direction, in body space
        w = float(np.clip((-e[1] + 0.3) / 0.5, 0.0, 1.0))
        C = axis_angle([0, 0, 1], -sgn * (ARM_IN + extra) * w) @ axis_angle([1, 0, 0], -ARM_FWD * w)
        out[i] = mat_to_quat(Rc.T @ C @ Rc @ R)
    return out


# An empty hand hangs relaxed: KayKit's wrists are cocked as if every hand held something, and its
# walk and run pump the forearms up to the shoulder. On a class's free hand the wrist bends only a
# third as far, and in the walk and run the elbow bends a little over half as far.
FREE_HAND = {"Knight": (), "Barbarian": ("l",), "Mage": ("l",), "Rogue": (), "Archer": ("l",)}


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz])


def relax(qs, rest, f):
    """Each rotation's turn away from the rest rotation, scaled by f."""
    rest = np.asarray(rest, float)
    inv = np.array([-rest[0], -rest[1], -rest[2], rest[3]])
    out = np.empty_like(qs)
    for i, q in enumerate(qs):
        r = qmul(inv, q)
        if r[3] < 0:
            r = -r
        ang = 2 * math.acos(min(1.0, r[3]))
        sn = math.sqrt(max(1e-12, 1 - r[3] * r[3]))
        axis = r[:3] / sn
        a = ang * f
        r2 = np.array([*(axis * math.sin(a / 2)), math.cos(a / 2)]) if ang > 1e-6 else np.array([0, 0, 0, 1.0])
        out[i] = qmul(rest, r2)
    return out


# ------------------------------------------------------------------------------------------
# Clothes: a garment sculpted in Meshy for the T-pose (here the starting tunic), fitted to each body:
# scaled and placed by its sleeves, pushed out wherever the body would poke through, drawn in a little
# where it floats off the chest and back, and skinned like the body under it. Its skirt hangs from the
# hips (half hips, half the thigh on its side), so striding legs swing it rather than tear it.
# ------------------------------------------------------------------------------------------
GARMENT_FACES = 26000
TOP_SCALE = 1.72  # the tops came out of Meshy 0.6 m tall; this is their size on a 1.8 m hero
PANTS_LIFT = 0.06  # the pants come at their real size (0.92 m); their cuffs sit this far off the floor

# Which garments each body wears: (node name, file, kind, height it should be when loaded, metres)
GARMENTS = {"Male": [("Cloth_Pants", "male_pants.glb", "pants", 0.92), ("Cloth_Tunic", "tunic.glb", "top", 0.6)],
            "Female": [("Cloth_Pants", "female_pants.glb", "pants", 0.92), ("Cloth_Tunic", "female_tunic.glb", "top", 0.6)]}


class Garment:
    def __init__(self, mesh, uv, albedo, normal, sleeve):
        self.mesh, self.uv, self.albedo, self.normal, self.sleeve = mesh, uv, albedo, normal, sleeve


GARMENT_TEX = 1024


def _png(img):
    buf = io.BytesIO()
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(buf, "PNG")
    return buf.getvalue()


def load_garment(path, height, pieces=1):
    """The garment at `height` (hem on y = 0, whatever units Meshy exported it in), rebuilt light enough for
    the game but looking like the original: its own colours and its folds' detail are baked from the original
    onto the new mesh (a fresh UV layout, a colour texture and a normal map)."""
    from scipy import ndimage
    from scipy.spatial import cKDTree
    from skimage import measure
    import xatlas
    sc = trimesh.load(path, force="mesh")
    V, F = np.asarray(sc.vertices, float), np.asarray(sc.faces)
    V = (V - [0.0, V[:, 1].min(), 0.0]) * (height / (V[:, 1].max() - V[:, 1].min()))
    uv0 = np.asarray(sc.visual.uv)
    tex = np.asarray(sc.visual.material.baseColorTexture.convert("RGB"), dtype=np.float32)
    th, tw = tex.shape[:2]
    src = trimesh.Trimesh(V, F, process=False)
    # dense samples of the original's surface: where, its colour, its (smooth) normal
    pts, fid = trimesh.sample.sample_surface(src, 3_000_000, seed=3)
    bary = trimesh.triangles.points_to_barycentric(src.triangles[fid], pts)
    suv = np.einsum("ij,ijk->ik", bary, uv0[F[fid]])
    px = np.clip((suv[:, 0] % 1.0) * tw, 0, tw - 1).astype(int)
    py = np.clip((1.0 - suv[:, 1] % 1.0) * th, 0, th - 1).astype(int)
    scol = tex[py, px]
    snrm = np.einsum("ij,ijk->ik", bary, src.vertex_normals[F[fid]])
    snrm /= np.linalg.norm(snrm, axis=1, keepdims=True) + 1e-12
    surf = cKDTree(pts)
    # Meshy's cloth is a thin, torn, two-sided sheet: decimating it directly tears holes in it. So it is
    # rebuilt as a thin solid (everything within `half` of its surface; marching cubes), then decimated.
    step, half = 0.0022, 0.0022
    lo, hi = V.min(axis=0) - 0.01, V.max(axis=0) + 0.01
    axes = [np.arange(lo[i], hi[i] + step, step) for i in range(3)]
    gx, gy, gz = np.meshgrid(*axes, indexing="ij")
    q = np.stack([gx.ravel(), gy.ravel(), gz.ravel()], axis=1)
    dist = np.empty(len(q))
    for k in range(0, len(q), 2_000_000):
        dist[k:k + 2_000_000] = surf.query(q[k:k + 2_000_000], distance_upper_bound=0.01, workers=-1)[0]
    dist = np.minimum(dist, 0.01).reshape(gx.shape)
    verts, faces, _, _ = measure.marching_cubes(dist, level=half, spacing=(step, step, step))
    verts += lo
    m = trimesh.Trimesh(verts, faces[:, ::-1], process=True)
    parts = sorted(m.split(only_watertight=False), key=lambda c: -len(c.faces))  # (a pair of boots: two pieces)
    m = trimesh.util.concatenate(parts[:pieces])
    m = m.simplify_quadric_decimation(face_count=GARMENT_FACES)
    m = trimesh.Trimesh(np.asarray(m.vertices), np.asarray(m.faces), process=True)
    m.invert()  # (marching cubes' winding, as decimated: faces point in)
    # a fresh UV layout for it
    vmap, fidx, uvs = xatlas.parametrize(np.asarray(m.vertices, np.float32), np.asarray(m.faces, np.uint32))
    m = trimesh.Trimesh(np.asarray(m.vertices)[vmap], fidx, process=False)
    Vn = np.asarray(m.vertex_normals)
    Vm, Fm = np.asarray(m.vertices), np.asarray(m.faces)
    # every texel the new mesh covers: where it is on the mesh, and the mesh's own normal and tangent there
    N = GARMENT_TEX
    tri_uv = uvs[Fm] * N
    tp, tn, tt, tix = [], [], [], []
    for f in range(len(Fm)):
        t = tri_uv[f]
        x0, y0 = np.floor(t.min(axis=0)).astype(int)
        x1, y1 = np.ceil(t.max(axis=0)).astype(int)
        gxx, gyy = np.meshgrid(np.arange(max(x0, 0), min(x1, N - 1) + 1) + 0.5, np.arange(max(y0, 0), min(y1, N - 1) + 1) + 0.5)
        P2 = np.stack([gxx.ravel(), gyy.ravel()], axis=1)
        a_, b_, c_ = t
        den = (b_[1] - c_[1]) * (a_[0] - c_[0]) + (c_[0] - b_[0]) * (a_[1] - c_[1])
        if abs(den) < 1e-12:
            continue
        w0 = ((b_[1] - c_[1]) * (P2[:, 0] - c_[0]) + (c_[0] - b_[0]) * (P2[:, 1] - c_[1])) / den
        w1 = ((c_[1] - a_[1]) * (P2[:, 0] - c_[0]) + (a_[0] - c_[0]) * (P2[:, 1] - c_[1])) / den
        w2 = 1 - w0 - w1
        ins = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if not ins.any():
            continue
        W3 = np.stack([w0[ins], w1[ins], w2[ins]], axis=1)
        tp.append(W3 @ Vm[Fm[f]])
        nn = W3 @ Vn[Fm[f]]
        tn.append(nn)
        # tangent: the direction of +u on this triangle
        e1, e2 = Vm[Fm[f, 1]] - Vm[Fm[f, 0]], Vm[Fm[f, 2]] - Vm[Fm[f, 0]]
        d1, d2 = uvs[Fm[f, 1]] - uvs[Fm[f, 0]], uvs[Fm[f, 2]] - uvs[Fm[f, 0]]
        r = d1[0] * d2[1] - d2[0] * d1[1]
        T = (e1 * d2[1] - e2 * d1[1]) / (r if abs(r) > 1e-12 else 1e-12)
        B = (e2 * d1[0] - e1 * d2[0]) / (r if abs(r) > 1e-12 else 1e-12)
        tt.append(np.tile(np.concatenate([T, B]), (ins.sum(), 1)))
        tix.append(P2[ins].astype(int))
    tp, tn, tt, tix = np.concatenate(tp), np.concatenate(tn), np.concatenate(tt), np.concatenate(tix)
    tn /= np.linalg.norm(tn, axis=1, keepdims=True) + 1e-12
    # the original there: its colour (a few nearest samples) and its normal (turned to face the same way)
    _, nb = surf.query(tp, k=6, workers=-1)
    col = scol[nb].mean(axis=1)
    hn = snrm[nb]
    flip = np.einsum("ikj,ij->ik", hn, tn) < 0
    hn[flip] *= -1
    hn = hn.mean(axis=1)
    hn /= np.linalg.norm(hn, axis=1, keepdims=True) + 1e-12
    T, B = tt[:, :3], tt[:, 3:]
    T = T - tn * np.einsum("ij,ij->i", T, tn)[:, None]
    T /= np.linalg.norm(T, axis=1, keepdims=True) + 1e-12
    sign = np.where(np.einsum("ij,ij->i", np.cross(tn, T), B) < 0, -1.0, 1.0)
    Bt = np.cross(tn, T) * sign[:, None]
    local = np.stack([np.einsum("ij,ij->i", hn, T), np.einsum("ij,ij->i", hn, Bt), np.einsum("ij,ij->i", hn, tn)], axis=1)
    albedo = np.zeros((N, N, 3), np.float32)
    normal = np.zeros((N, N, 3), np.float32)
    filled = np.zeros((N, N), bool)
    albedo[tix[:, 1], tix[:, 0]] = col
    normal[tix[:, 1], tix[:, 0]] = (local * 0.5 + 0.5) * 255.0
    filled[tix[:, 1], tix[:, 0]] = True
    # bleed the islands' edges outward (no seams at the edges, nor in the smaller mip levels)
    _, (iy, ix) = ndimage.distance_transform_edt(~filled, return_indices=True)
    albedo, normal = albedo[iy, ix], normal[iy, ix]
    Vm2 = np.asarray(m.vertices)
    xmax = np.abs(Vm2[:, 0]).max()
    band = Vm2[(np.abs(Vm2[:, 0]) > 0.55 * xmax) & (np.abs(Vm2[:, 0]) < 0.75 * xmax)]
    sleeve = ((band[:, 1].min() + band[:, 1].max()) / 2, (band[:, 2].min() + band[:, 2].max()) / 2) if len(band) else (0.0, 0.0)
    print(f"garment {path}: {len(F)} -> {len(m.faces)} tris; {filled.mean() * 100:.0f}% of the texture used; sleeve axis {sleeve}")
    return Garment(m, uvs, _png(albedo), _png(normal), sleeve)


def cached_garment(path, height, pieces=1):
    """load_garment, remembered between runs (it takes a minute or so a garment) until the file changes."""
    import hashlib
    import pickle
    st = os.stat(path)
    key = hashlib.sha1(f"{os.path.abspath(path)}|{st.st_size}|{st.st_mtime}|{height}|{GARMENT_FACES}|{GARMENT_TEX}{"" if pieces == 1 else f"|{pieces}"}".encode()).hexdigest()[:16]
    cache = os.path.join(os.path.dirname(os.path.abspath(path)), ".cache", key + ".pkl")
    if os.path.exists(cache):
        with open(cache, "rb") as f:
            return pickle.load(f)
    g = load_garment(path, height, pieces)
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    with open(cache, "wb") as f:
        pickle.dump(g, f)
    return g


def under_extra(V):
    """How much thicker what's under a top is than the bare body: the pants, up to the waistband."""
    return 0.012 * smooth01((1.05 - V[:, 1]) / 0.05)


def fit_garment(g, kind, body, under, joints, weights, arm_verts):
    """Places garment g on this body and skins it. `under`: what it must stay outside of (the body and
    anything worn beneath)."""
    m = g.mesh.copy()
    V = np.asarray(m.vertices).copy()
    if kind == "top":   # by its sleeves, onto the arms
        s = TOP_SCALE
        V *= s
        V[:, 1] += P.arm_y - g.sleeve[0] * s
        V[:, 2] += P.arm_z - g.sleeve[1] * s
        off, pull_above = 0.006, 0.9
    else:               # pants: as they are, a little off the floor, centred on the hips
        V[:, 1] += PANTS_LIFT
        V[:, 2] += P.hips[2] - (V[:, 2].min() + V[:, 2].max()) / 2
        off, pull_above = 0.006, 0.55
    m.vertices = V
    from scipy.spatial import cKDTree
    for it in range(6):
        V = np.asarray(m.vertices)
        p, _, tri = trimesh.proximity.closest_point(body, V)
        n = body.face_normals[tri]
        d = np.einsum("ij,ij->i", V - p, n)
        want = off + (under_extra(V) if kind == "top" else 0.0)  # (over the pants, for a top)
        if kind == "top":
            # skin tight down to the hips; below, the skirt is drawn in towards the legs but still hangs
            snug = smooth01((V[:, 1] - 0.86) / 0.06)
            loose = np.where(d < want, want, np.where(d > want + 0.02, want + 0.02 + (d - want - 0.02) * 0.4, d))
            target = want * snug + loose * (1 - snug)
        else:
            upper = V[:, 1] > pull_above
            target = np.where(d < want, want, np.where(upper & (d > want + 0.025), want + 0.025 + (d - want - 0.025) * 0.3, d))
        move = n * (target - d)[:, None]
        # the cloth is a thin solid: its inner and outer skins must move together, or they cross and the
        # inside shows through. So each point moves as its neighbours in space do (both skins, averaged);
        # that also keeps the UV seams closed.
        _, nb = cKDTree(V).query(V, k=24)
        move = move[nb].mean(axis=1)
        m.vertices = V + move
    V = np.asarray(m.vertices)
    Vb = np.asarray(body.vertices)
    _, near = cKDTree(Vb).query(V)
    # sleeves (and the tatters hanging off them) go with the arm, not the side of the chest they hang near
    if kind == "top":
        on_arm = (np.abs(V[:, 0]) > P.shoulder_x + 0.02) & (np.hypot(V[:, 1] - P.arm_y, V[:, 2] - P.arm_z) < 0.14)
        arm_idx = np.where(arm_verts)[0]
        side_ok = np.sign(Vb[arm_idx, 0])
        for sgn in (1.0, -1.0):
            sel = on_arm & (np.sign(V[:, 0]) == sgn)
            if sel.any():
                pool = arm_idx[side_ok == sgn]
                _, k = cKDTree(Vb[pool]).query(V[sel])
                near[sel] = pool[k]
    W = np.zeros((len(V), len(DEFORM)))
    np.put_along_axis(W, joints[near].astype(int), weights[near], axis=1)
    hips = DEFORM.index("hips")
    t = smooth01((0.97 - V[:, 1]) / 0.14)[:, None] * 0.85
    skirt = np.zeros_like(W)
    side = smooth01(np.abs(V[:, 0]) / 0.06)
    skirt[:, hips] = 1.0 - 0.45 * side
    skirt[V[:, 0] >= 0, DEFORM.index("upperleg.l")] = 0.45 * side[V[:, 0] >= 0]
    skirt[V[:, 0] < 0, DEFORM.index("upperleg.r")] = 0.45 * side[V[:, 0] < 0]
    legs = np.isin(np.argmax(W, axis=1), [DEFORM.index(b) for b in ("upperleg.l", "upperleg.r", "lowerleg.l", "lowerleg.r", "hips")])
    t = t * legs[:, None] * (1.0 if kind == "top" else 0.0)  # (pants follow the legs themselves)
    W = W * (1 - t) + skirt * t
    top = np.argsort(-W, axis=1)[:, :4]
    tw = np.take_along_axis(W, top, axis=1)
    tw /= tw.sum(axis=1, keepdims=True)
    return m, top.astype(np.uint16), tw.astype(np.float32)


# ------------------------------------------------------------------------------------------
# The mask: a shell over the face (an ellipse a little smaller than the head), lifted just off it.
# Its UVs lay a square over the ellipse's bounding box, so the game's 16 x 16 grid of colours maps
# straight onto it (the grid's corners fall outside the ellipse and don't show).
# ------------------------------------------------------------------------------------------
MASK_LIFT, MASK_RIM = 0.010, 0.007


def make_mask(body):
    V = np.asarray(body.vertices)
    head = V[(V[:, 1] > P.head[1] + 0.06) & (np.abs(V[:, 0]) < 0.2)]
    y1 = head[:, 1].max()
    # the chin: going down the middle of the face, where the profile falls back toward the neck
    mid = V[np.abs(V[:, 0]) < 0.015]
    ys = np.arange(P.head[1], y1, 0.002)
    zf = np.array([mid[np.abs(mid[:, 1] - y) < 0.003][:, 2].max(initial=-1.0) for y in ys])
    face = zf > zf.max() - 0.045
    chin = ys[np.argmax(face)]
    top = y1 - 0.055                       # (the forehead, below the crown)
    cy = (chin + top) / 2
    half_w = np.abs(head[np.abs(head[:, 1] - cy) < 0.02][:, 0]).max() * 0.8
    ax, ay = half_w, (top - chin) / 2
    rings, segs = 14, 56
    pts, uv = [], []
    for i in range(rings + 1):
        r = i / rings
        for j in range(segs if i else 1):
            a = 2 * math.pi * j / segs
            x, y = ax * r * math.cos(a), cy + ay * r * math.sin(a)
            pts.append((x, y))
            uv.append((0.5 + x / (2 * ax), 0.5 - (y - cy) / (2 * ay)))
    pts, uv = np.array(pts), np.array(uv)
    origins = np.c_[pts[:, 0], pts[:, 1], np.full(len(pts), 1.0)]
    locs, ray, tri = body.ray.intersects_location(origins, np.tile([0.0, 0.0, -1.0], (len(pts), 1)), multiple_hits=False)
    zs = np.full(len(pts), np.nan)
    nz = np.zeros((len(pts), 3))
    zs[ray] = locs[:, 2]
    nz[ray] = body.face_normals[tri]
    zs = np.where(np.isnan(zs), np.nanmin(zs), zs)
    # (lifted a little more toward the chin, where the jaw moves under it)
    # (a little more toward the chin and round the edge, where the face curves away under it)
    rr = np.hypot(pts[:, 0] / ax, (pts[:, 1] - cy) / ay)
    lift = MASK_LIFT * (1.0 + 1.2 * np.clip(-(pts[:, 1] - cy) / ay, 0.0, 1.0) ** 2 + 0.6 * rr ** 4)
    front = np.c_[pts, zs] + nz * lift[:, None] + [0, 0, 0.001]
    # a little smoothing (it's a mask, not a cast of the face)
    F = []
    def ring_idx(i, j):
        return 0 if i == 0 else 1 + (i - 1) * segs + (j % segs)
    for i in range(rings):
        for j in range(segs):
            if i == 0:
                F.append([0, ring_idx(1, j), ring_idx(1, j + 1)])
            else:
                a, b, c, d = ring_idx(i, j), ring_idx(i, j + 1), ring_idx(i + 1, j), ring_idx(i + 1, j + 1)
                F += [[a, c, d], [a, d, b]]
    F = np.array(F)
    m = trimesh.Trimesh(front, F, process=False)
    for _ in range(2):
        trimesh.smoothing.filter_laplacian(m, lamb=0.4, iterations=3, volume_constraint=False)
    front = np.asarray(m.vertices)
    # the rim: the edge turned back toward the face, so the mask has some thickness from the side
    edge = [ring_idx(rings, j) for j in range(segs)]
    back = front[edge] - [0, 0, MASK_RIM + MASK_LIFT]
    base = len(front)
    rimF = []
    for j in range(segs):
        a, b = edge[j], edge[(j + 1) % segs]
        rimF += [[a, b, base + (j + 1) % segs], [a, base + (j + 1) % segs, base + j]]
    Vall = np.vstack([front, back])
    UVall = np.vstack([uv, uv[edge]])
    Fall = np.vstack([F, np.array(rimF)])
    mm = trimesh.Trimesh(Vall, Fall, process=False)
    # facing out (front faces toward +z)
    if mm.face_normals[: len(F)][:, 2].mean() < 0:
        Fall = Fall[:, ::-1]
        mm = trimesh.Trimesh(Vall, Fall, process=False)
    print(f"  mask: {ax * 2:.3f} x {ay * 2:.3f} m at y {cy:.3f}")
    return mm, UVall, chin


def mask_png():
    """A plain light mask (the game paints each hero's own)."""
    img = np.full((16, 16, 3), 236, np.uint8)
    return _png(img)


# ------------------------------------------------------------------------------------------
# Walk and run, made for these bodies (KayKit's are bouncy, wide-armed and slide at this size):
# a gait cycle from textbook joint curves - hip, knee and ankle through stance and swing, the pelvis
# turning with the leading leg and the chest against it, the arms hanging and swinging opposite the
# legs with the elbows bending as they come forward. The pelvis is set at each moment so the lowest
# point of either foot (heel, ball or toe tip) just touches the ground, and the cycle's length is
# chosen so the planted foot travels backward exactly as fast as the hero moves: no sliding.
# ------------------------------------------------------------------------------------------
GAIT_SPEED = {"Walking_A": 2.2, "Running_A": 6.4}
GAIT_STRETCH = {"Walking_A": 1.0, "Running_A": 1.25}  # (the run a little slower than its feet: legs that don't blur)  # metres a second (Shared.h kWalkSpeed, kRunSpeed)


def _g(p, centre, width):
    d = (p - centre + 0.5) % 1.0 - 0.5  # (wraps round the cycle)
    return math.exp(-0.5 * (d / width) ** 2)


def _rx(deg):
    return axis_angle([1, 0, 0], math.radians(deg))


def _ry(deg):
    return axis_angle([0, 1, 0], math.radians(deg))


def _rz(deg):
    return axis_angle([0, 0, 1], math.radians(deg))


def gait_pose(name, p, J, ends):
    """World rotations of each bone away from the bind (T) pose at phase p, and the hips' sideways sway."""
    run = name == "Running_A"
    tau = 2 * math.pi
    D = {}
    yaw = (8.0 if run else 5.0) * math.cos(tau * p)          # pelvis turns with the right leg's swing forward
    roll = 0.0 if run else -3.0 * math.sin(tau * p)          # the swing side's hip drops a little
    lean = 9.0 if run else 2.5
    D["hips"] = _ry(yaw) @ _rz(roll)
    D["spine"] = _ry(yaw * 0.2) @ _rx(lean * 0.5)
    D["chest"] = _ry(-yaw * 0.7) @ _rx(lean)
    D["head"] = _rx(lean * 0.25)
    for side, sgn, off in (("r", -1.0, 0.0), ("l", 1.0, 0.5)):
        ps = (p + off) % 1.0
        if run:
            hip = 12 + 38 * math.cos(tau * (ps + 0.07))
            knee = 22 + 18 * _g(ps, 0.15, 0.07) + 105 * _g(ps, 0.68, 0.13)
            foot = 6 * _g(ps, 0.0, 0.05) - 28 * _g(ps, 0.40, 0.06) + 10 * _g(ps, 0.82, 0.10)
        else:
            hip = 10 + 26 * math.cos(tau * ps)
            knee = 5 + 16 * _g(ps, 0.12, 0.06) + 62 * _g(ps, 0.71, 0.10)
            foot = 14 * _g(ps, 0.0, 0.05) - 26 * _g(ps, 0.58, 0.06) + 8 * _g(ps, 0.80, 0.09)  # toes up (+), heel up (-)
        D[f"upperleg.{side}"] = D["hips"] @ _rx(-hip)
        D[f"lowerleg.{side}"] = D[f"upperleg.{side}"] @ _rx(knee)
        D[f"foot.{side}"] = _ry(yaw * 0.5) @ _rx(-foot)
        D[f"toes.{side}"] = _ry(yaw * 0.5) @ _rx(-max(foot, 0.0))  # (toes stay on the ground as the heel lifts)
        # the arm on this side swings with the other leg
        swing = (32.0 if run else 16.0) * -math.cos(tau * ps) + (6.0 if run else 3.0)
        elbow = (78.0 + 12.0 * max(0.0, swing) / 32.0) if run else (12.0 + 16.0 * max(0.0, swing) / 16.0)
        down = (P.arm_hang - (3.0 if run else 0.0)) * sgn          # out of the T-pose, down to the side (just clear of the hips)
        base = D["chest"]
        D[f"upperarm.{side}"] = base @ _rx(-swing) @ _rz(-down)
        D[f"lowerarm.{side}"] = base @ _rx(-swing - elbow) @ _rz(-down)
        D[f"wrist.{side}"] = D[f"lowerarm.{side}"]
        D[f"hand.{side}"] = D[f"lowerarm.{side}"] @ _rx(-6.0)
    sway = 0.0 if run else 0.018 * -math.sin(tau * p)        # weight over the planted foot
    return D, sway


def gait_clip(name, J, ends, Rbind, parent, heel_back):
    """Returns (duration, {bone: quaternions}, hips translations, times)."""
    def contacts(D, hips_off):
        P = {"hips": J["hips"] + hips_off}
        for side in "lr":
            P[f"upperleg.{side}"] = P["hips"] + D["hips"] @ (J[f"upperleg.{side}"] - J["hips"])
            P[f"lowerleg.{side}"] = P[f"upperleg.{side}"] + D[f"upperleg.{side}"] @ (J[f"lowerleg.{side}"] - J[f"upperleg.{side}"])
            P[f"foot.{side}"] = P[f"lowerleg.{side}"] + D[f"lowerleg.{side}"] @ (J[f"foot.{side}"] - J[f"lowerleg.{side}"])
            P[f"toes.{side}"] = P[f"foot.{side}"] + D[f"foot.{side}"] @ (J[f"toes.{side}"] - J[f"foot.{side}"])
        pts = {}
        for side in "lr":
            jf, jt = J[f"foot.{side}"], J[f"toes.{side}"]
            heel = np.array([jf[0], 0.004, jf[2] - heel_back])
            ball = np.array([jt[0], 0.004, jt[2]])
            tip = np.array([ends[f"toes.{side}"][0], 0.004, ends[f"toes.{side}"][2]])
            pts[side] = [P[f"foot.{side}"] + D[f"foot.{side}"] @ (heel - jf), P[f"foot.{side}"] + D[f"foot.{side}"] @ (ball - jf),
                         P[f"toes.{side}"] + D[f"toes.{side}"] @ (tip - jt)]
        return pts

    n = 40
    phases = np.arange(n + 1) / n
    poses, offs = [], []
    for p in phases:
        D, sway = gait_pose(name, p, J, ends)
        pts = contacts(D, np.zeros(3))
        low = {side: min(q[1] for q in pts[side]) for side in "lr"}
        if name == "Running_A":
            # a foot is planted for the first 36% of its cycle; between, both are off the ground
            stance = [side for side, off in (("r", 0.0), ("l", 0.5)) if ((p + off) % 1.0) < 0.36]
            off = np.array([sway, -low[stance[0]] if stance else np.nan, 0.0])
        else:
            off = np.array([sway, -min(low.values()), 0.0])
        poses.append(D)
        offs.append(off)
    # (flight, when running: from one foot's push-off to the other's landing, a little hop)
    ys = np.array([o[1] for o in offs])
    gaps = np.isnan(ys)
    if gaps.any():
        idxs = np.arange(len(ys))
        filled = np.interp(idxs, idxs[~gaps], ys[~gaps], period=len(ys) - 1)
        for i in np.where(gaps)[0]:
            a = i
            while a > 0 and gaps[a - 1]:
                a -= 1
            b = i
            while b < len(ys) - 1 and gaps[b + 1]:
                b += 1
            t = (i - a + 1) / (b - a + 2)
            filled[i] += 0.045 * math.sin(math.pi * t)
        for i, o in enumerate(offs):
            o[1] = filled[i]
    # the cycle's length: the right foot, planted (its ball, early to mid stance), moves back at the hero's speed
    def ball_z(p):
        D, _ = gait_pose(name, p, J, ends)
        return contacts(D, np.zeros(3))["r"][1][2]
    p0, p1 = (0.08, 0.30) if name == "Running_A" else (0.10, 0.45)
    dz = ball_z(p0) - ball_z(p1)
    duration = dz / (p1 - p0) / GAIT_SPEED[name] * GAIT_STRETCH[name]
    times = (phases * duration).astype(np.float32)
    rots = {}
    for b in [x for x in DEFORM if x != "root"]:
        qs = []
        for D in poses:
            G = D.get(b, np.eye(3)) @ Rbind[b]
            Gp = (D.get(parent[b], np.eye(3)) @ Rbind[parent[b]]) if parent[b] != "root" else np.eye(3)
            q = mat_to_quat(Gp.T @ G)
            if qs and np.dot(q, qs[-1]) < 0:
                q = -q
            qs.append(q)
        rots[b] = np.array(qs, np.float32)
    hips_t = np.array([J["hips"] + o for o in offs], np.float32)
    print(f"  {name}: cycle {duration:.2f} s at {GAIT_SPEED[name]} m/s (stride {GAIT_SPEED[name] * duration:.2f} m)")
    return duration, rots, hips_t, times


# ------------------------------------------------------------------------------------------
# Shooting a bow ("Bow_Shoot"): the archer turns side-on, left arm out to the target with the bow upright,
# draws the string to the jaw, holds, looses (the drawing hand flies back past the ear), and comes back to
# rest. Keyed as world turns from the T-pose, like the gait; between keys each bone turns smoothly.
# ------------------------------------------------------------------------------------------
BOW_RELEASE = 0.80  # seconds in: the arrow leaves (the game times its flight from here)


def slerp_m(A, B, t):
    qa, qb = mat_to_quat(A), mat_to_quat(B)
    if np.dot(qa, qb) < 0:
        qb = -qb
    d = np.clip(np.dot(qa, qb), -1, 1)
    if d > 0.9995:
        q = qa + t * (qb - qa)
    else:
        th = math.acos(d)
        q = (math.sin((1 - t) * th) * qa + math.sin(t * th) * qb) / math.sin(th)
    q /= np.linalg.norm(q)
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def shoot_keys():
    hang = P.arm_hang

    def rest():
        D = {}
        for side, sgn in (("r", -1.0), ("l", 1.0)):
            down = hang * sgn
            D[f"upperarm.{side}"] = _rz(-down)
            D[f"lowerarm.{side}"] = _rx(-12) @ _rz(-down)
            D[f"wrist.{side}"] = D[f"lowerarm.{side}"]
            D[f"hand.{side}"] = D[f"lowerarm.{side}"] @ _rx(-6)
        return D

    def stance(D, turn):  # side-on: hips, spine and chest turned (the hero faces -z), feet apart, eyes on the target
        D["hips"] = _ry(0.6 * turn)
        D["spine"] = _ry(0.8 * turn)
        D["chest"] = _ry(turn)
        D["head"] = _ry(0.08 * turn)
        for side, sgn in (("l", 1.0), ("r", -1.0)):
            D[f"upperleg.{side}"] = D["hips"] @ _rz(7 * sgn * turn / 90)
            D[f"lowerleg.{side}"] = D[f"upperleg.{side}"]
            D[f"foot.{side}"] = D["hips"]
            D[f"toes.{side}"] = D["hips"]
        return D

    def aim(D, fold, upper=-8.0, back=0.0):
        Y = _ry(90)  # (T-pose left arm, +x, onto the hero's forward, -z)
        # the bow arm: straight out to the target, the fist turned so the bow stands up
        D["upperarm.l"] = Y @ _rz(3)
        D["lowerarm.l"] = Y @ _rz(3)
        D["wrist.l"] = D["lowerarm.l"]
        D["hand.l"] = _rz(-90 + BOW_HAND)
        # the drawing arm: the upper arm back at shoulder height, the forearm folded towards the jaw
        D["upperarm.r"] = Y @ _ry(-back) @ _rz(upper)
        D["lowerarm.r"] = Y @ _ry(-back - fold) @ _rz(upper)
        D["wrist.r"] = D["lowerarm.r"]
        D["hand.r"] = D["lowerarm.r"] @ _rx(-10)
        return D

    nock = stance(aim(rest(), 25, upper=-2, back=165), 90)  # (the drawing hand forward, at the string)
    drawn = stance(aim(rest(), 158), 90)
    loosed = stance(aim(rest(), 110, upper=-14, back=-12), 90)
    return [(0.0, rest()), (0.32, nock), (0.68, drawn), (BOW_RELEASE - 0.04, drawn), (BOW_RELEASE + 0.06, loosed),
            (1.05, loosed), (1.5, rest())]


def shoot_clip(J, Rbind, parent):
    keys = shoot_keys()
    times = np.arange(0.0, keys[-1][0] + 1e-6, 1 / 30)
    poses = []
    for t in times:
        k = max(i for i, (kt, _) in enumerate(keys) if kt <= t + 1e-9)
        k = min(k, len(keys) - 2)
        (t0, A), (t1, B) = keys[k], keys[k + 1]
        u = np.clip((t - t0) / (t1 - t0), 0, 1)
        u = u * u * (3 - 2 * u)  # (eased)
        poses.append({b: slerp_m(A.get(b, np.eye(3)), B.get(b, np.eye(3)), u) for b in set(A) | set(B)})
    rots = {}
    for b in [x for x in DEFORM if x != "root"]:
        qs = []
        for D in poses:
            G = D.get(b, np.eye(3)) @ Rbind[b]
            Gp = (D.get(parent[b], np.eye(3)) @ Rbind[parent[b]]) if parent[b] != "root" else np.eye(3)
            q = mat_to_quat(Gp.T @ G)
            if qs and np.dot(q, qs[-1]) < 0:
                q = -q
            qs.append(q)
        rots[b] = np.array(qs, np.float32)
    hips_t = np.array([J["hips"] - np.array([0, 0.015 * math.sin(math.pi * min(t / 1.5, 1.0)), 0]) for t in times], np.float32)
    return float(times[-1]), rots, hips_t, times.astype(np.float32)


# ------------------------------------------------------------------------------------------
# Head gear: rigid pieces on the head bone, one node each ("Gear_Head_<item id>"), hidden until worn.
# Each is scaled (about the head's middle) just enough to clear the head everywhere it covers, then
# lifted so its crown sits a little over the top of the head.
# ------------------------------------------------------------------------------------------
HEAD_GEAR = [(29, "iron_barbute.glb")]
GEAR_CLEAR = 0.012  # (item id in Battle.cpp's list, file in the garments folder)


def load_rigid(path, tex_size=1024):
    sc = trimesh.load(path, force="mesh")
    V = np.asarray(sc.vertices, float)
    uv = np.asarray(sc.visual.uv).copy()
    uv[:, 1] = 1.0 - uv[:, 1]  # (back to glTF's way up)
    img = sc.visual.material.baseColorTexture.convert("RGB").resize((tex_size, tex_size), Image.LANCZOS)
    buf = io.BytesIO()
    img.save(buf, "PNG")
    return trimesh.Trimesh(V, np.asarray(sc.faces), process=False), uv, buf.getvalue()


def fit_head_gear(item, body):
    m, uv, png = item
    Vb = np.asarray(body.vertices)
    head = Vb[(Vb[:, 1] > P.head[1] + 0.08) & (np.abs(Vb[:, 0]) < 0.2)]
    top = head[:, 1].max()
    c = np.array([0.0, top - 0.12, (head[:, 2].min() + head[:, 2].max()) / 2])
    V = np.asarray(m.vertices).copy()
    V -= [(V[:, 0].min() + V[:, 0].max()) / 2, V[:, 1].max(), (V[:, 2].min() + V[:, 2].max()) / 2]  # crown at the origin
    # Meshy's helmets are solid with thick walls, so it's the outer shell that must clear the head (by
    # GEAR_CLEAR): rays out from the head's middle through the head's surface to the helmet's outermost
    # wall; scaled up until that holds nearly everywhere the helmet covers (rays out through the face
    # opening meet nothing and don't count).
    hp = head[head[:, 1] > c[1] - 0.02]
    dirs = hp - c
    dist_head = np.linalg.norm(dirs, axis=1)
    dirs /= dist_head[:, None]
    # (a rounded skull in a pointed helmet: also try the helmet a little higher, and widen it more than
    # it's lengthened; the smallest fit wins)
    def required(sxz, sy, lift):
        S = np.array([sxz, sy, sxz])
        trial = trimesh.Trimesh(V * S + [0, top + lift, c[2]], m.faces, process=False)
        loc, ray, _ = trial.ray.intersects_location(np.tile(c, (len(dirs), 1)), dirs, multiple_hits=True)
        far = np.zeros(len(dirs))
        np.maximum.at(far, ray, np.linalg.norm(loc - c[None, :], axis=1))
        covered = far > 0
        return np.percentile((dist_head[covered] + GEAR_CLEAR) / far[covered], 98) if covered.any() else 1.0
    best = None
    for lift in (0.012, 0.03, 0.05):
        sxz = 1.0
        for _ in range(5):
            r = required(sxz, max(1.0, sxz * 0.8), lift)
            if r <= 1.0005:
                break
            sxz *= r
        if best is None or sxz < best[0]:
            best = (sxz, lift)
    sxz, lift = best
    S = np.array([sxz, max(1.0, sxz * 0.8), sxz])
    Vf = V * S + [0, top + lift, c[2]]
    need = sxz
    print(f"  head gear: scaled x{need:.2f}, {np.ptp(Vf[:, 0]):.3f} wide, {np.ptp(Vf[:, 1]):.3f} tall")
    return trimesh.Trimesh(Vf, m.faces, process=False), uv, png


# ------------------------------------------------------------------------------------------
# Footwear: a pair (Meshy, standing side by side, toes to +z), one node a pair ("Gear_Feet_<item id>"),
# skinned like the feet and shins under it, hidden until worn. Each boot is turned to its foot's splay,
# stretched to the foot (a little longer and wider), then pushed out past the leg and the pants.
# ------------------------------------------------------------------------------------------
FEET_GEAR = {"Male": [(33, "male_boots.glb", 0.34)], "Female": [(33, "female_boots.glb", 0.32)]}
BOOT_ROOM = (1.06, 0.022, 1.10)  # length x foot + extra (m), width x foot


def fit_boots(g, body, under, joints, weights):
    from scipy.spatial import cKDTree
    m = g.mesh.copy()
    V = np.asarray(m.vertices).copy()
    Vb = np.asarray(body.vertices)
    for sgn in (1.0, -1.0):
        sel = np.sign(V[:, 0]) == sgn
        B = V[sel]
        # this foot: its sole's long axis (pointing forward) and middle
        S = Vb[(Vb[:, 1] < 0.05) & (np.sign(Vb[:, 0]) == sgn) & (np.abs(Vb[:, 0]) > 0.03)][:, [0, 2]]
        c = S.mean(axis=0)
        _, _, vt = np.linalg.svd(S - c)
        fwd = vt[0] if vt[0][1] > 0 else -vt[0]
        side = np.array([fwd[1], -fwd[0]])
        along, across = (S - c) @ fwd, (S - c) @ side
        foot_mid = c + fwd * (along.min() + along.max()) / 2 + side * (across.min() + across.max()) / 2
        foot_len, foot_w = np.ptp(along), np.ptp(across)
        # this boot's sole: middle, length (z), width (x)
        Sb = B[B[:, 1] < 0.03]
        bmid = np.array([(Sb[:, 0].min() + Sb[:, 0].max()) / 2, (Sb[:, 2].min() + Sb[:, 2].max()) / 2])
        sl = (foot_len * BOOT_ROOM[0] + BOOT_ROOM[1]) / np.ptp(Sb[:, 2])
        sw = foot_w * BOOT_ROOM[2] / np.ptp(Sb[:, 0])
        lx, lz = (B[:, 0] - bmid[0]) * sw, (B[:, 2] - bmid[1]) * sl
        # boot +z onto fwd, boot +x onto the outside of the foot's frame
        xz = foot_mid + np.outer(lz, fwd) + np.outer(lx, np.array([fwd[1], -fwd[0]]))
        V[sel, 0], V[sel, 2] = xz[:, 0], xz[:, 1]
        print(f"  boot {'l' if sgn > 0 else 'r'}: foot {foot_len:.3f} x {foot_w:.3f}, boot x{sl:.2f} long x{sw:.2f} wide, "
              f"splay {np.degrees(np.arctan2(fwd[0], fwd[1])):+.1f} deg")
    m.vertices = V
    # out past the leg (and the pants on it): each point moves as its neighbours do (no crossing walls)
    for it in range(6):
        V = np.asarray(m.vertices)
        p, _, tri = trimesh.proximity.closest_point(under, V)
        n = under.face_normals[tri]
        d = np.einsum("ij,ij->i", V - p, n)
        want = 0.005
        move = n * np.maximum(want - d, 0.0)[:, None]
        move[:, 1] = np.maximum(move[:, 1], 0.0) * (V[:, 1] > 0.04)  # (the sole stays on the ground)
        _, nb = cKDTree(V).query(V, k=24)
        move = move[nb].mean(axis=1)
        m.vertices = V + move
    V = np.asarray(m.vertices)
    _, near = cKDTree(Vb).query(V)
    W = np.zeros((len(V), len(DEFORM)))
    np.put_along_axis(W, joints[near].astype(int), weights[near], axis=1)
    top = np.argsort(-W, axis=1)[:, :4]
    tw = np.take_along_axis(W, top, axis=1)
    tw /= tw.sum(axis=1, keepdims=True)
    return m, top.astype(np.uint16), tw.astype(np.float32)


# ------------------------------------------------------------------------------------------
# Main-hand weapons the game shows by item: one mesh (Meshy: lying along x, tip at -x, pommel at +x,
# untextured), in the right hand the way KayKit holds its swords, one node an item ("Gear_Main_<id>") with its
# own little palette (blade, guard and pommel, grip): the metal is the look.
# ------------------------------------------------------------------------------------------
SWORD_FILE, SWORD_LENGTH = "sword.glb", 1.0  # metres, pommel to tip
SWORD_METALS = {  # item id: (blade, guard and pommel, grip wrap)
    42: ((0.50, 0.50, 0.52), (0.36, 0.35, 0.36), (0.36, 0.24, 0.15)),  # Iron
    43: ((0.80, 0.82, 0.86), (0.55, 0.56, 0.60), (0.30, 0.20, 0.12)),  # Steel
    44: ((0.95, 0.96, 0.99), (0.80, 0.82, 0.88), (0.20, 0.24, 0.42)),  # Silver
    45: ((0.10, 0.09, 0.11), (0.28, 0.24, 0.26), (0.48, 0.08, 0.08)),  # Ebony
    46: ((0.80, 0.90, 1.00), (0.62, 0.74, 0.92), (0.88, 0.88, 0.92)),  # Mithril
    47: ((0.30, 0.34, 0.52), (0.62, 0.68, 0.95), (0.12, 0.12, 0.18)),  # Starmetal
    48: ((0.90, 0.68, 0.32), (0.98, 0.84, 0.45), (0.95, 0.92, 0.85)),  # Celestial Bronze
    49: ((0.92, 0.48, 0.27), (1.00, 0.76, 0.35), (0.36, 0.10, 0.08)),  # Orichalcum
}


def load_sword(path, weapon_scale):
    """The sword in the hand slot's own units: blade up +y, the grip's hand-hold at the origin, the flat of the
    blade facing +-z (as KayKit's); its grip slimmed to sit in the fist. UVs pick a palette block by part."""
    sc = trimesh.load(path, force="mesh")
    m = trimesh.Trimesh(np.asarray(sc.vertices, float), np.asarray(sc.faces), process=True)
    m = m.simplify_quadric_decimation(face_count=8000)
    V = np.asarray(m.vertices).copy()
    length = np.ptp(V[:, 0])
    tip, pommel = V[:, 0].min(), V[:, 0].max()
    # the parts, along it: blade, guard (the widest place near the hilt), grip, pommel
    xs = np.linspace(tip, pommel, 200)
    width = np.array([np.ptp(V[np.abs(V[:, 0] - x) < length / 200, 1]) if (np.abs(V[:, 0] - x) < length / 200).any() else 0 for x in xs])
    guard = xs[np.argmax(width)]
    hilt = V[:, 0] > guard
    near = np.abs(V[:, 0] - guard) < length * 0.035
    g0, g1 = V[near, 0].min(), V[near, 0].max()  # the guard's span
    grip_end = pommel - length * 0.06
    part = np.where(V[:, 0] < g0, 0, np.where(V[:, 0] <= g1, 1, np.where(V[:, 0] < grip_end, 2, 1)))
    cy, cz = (V[:, 1].min() + V[:, 1].max()) / 2, (V[:, 2].min() + V[:, 2].max()) / 2
    # the grip: slimmed to 3.6 cm across (the fist's hole is about 5)
    s = SWORD_LENGTH / length
    grip = part == 2
    r_now = np.ptp(V[grip, 1]) * s
    shrink = min(1.0, 0.036 / max(r_now, 1e-6))
    V[grip, 1] = cy + (V[grip, 1] - cy) * shrink
    V[grip, 2] = cz + (V[grip, 2] - cz) * shrink
    hold = g1 + (grip_end - g1) * 0.3  # the hand: near the guard
    k = s / weapon_scale  # (into the slot's units)
    P = np.stack([(V[:, 1] - cy) * k, (hold - V[:, 0]) * k, (V[:, 2] - cz) * k], axis=1)
    m2 = trimesh.Trimesh(P, np.asarray(m.faces), process=False)
    uv = np.stack([(part + 0.5) / 4.0, np.full(len(P), 0.5)], axis=1)
    print(f"sword: {len(m.faces)} tris, {length * s:.2f} m, grip slimmed x{shrink:.2f}")
    return m2, uv


def palette_png(colors):
    img = np.zeros((16, 64, 3), np.uint8)
    for i, c in enumerate(colors):
        img[:, i * 16:(i + 1) * 16] = np.array(c) * 255
    buf = io.BytesIO()
    Image.fromarray(img).save(buf, "PNG")
    return buf.getvalue()


# ------------------------------------------------------------------------------------------
# Bows (Meshy: standing upright, the curve's back toward -x, no string): held in the LEFT hand, upright, the
# string toward the archer. One mesh, a recoloured texture a wood (the wood itself; the grey wraps and
# fittings take the fitting colour), and a string added here, tip to tip.
# ------------------------------------------------------------------------------------------
BOW_FILE = "bow.glb"
BOW_WOODS = {  # item id: (wood, fittings)
    50: ((0.66, 0.50, 0.32), (0.36, 0.26, 0.18)),  # Elm
    51: ((0.52, 0.36, 0.21), (0.48, 0.48, 0.50)),  # Oak
    52: ((0.66, 0.30, 0.16), (0.80, 0.58, 0.30)),  # Heartwood
    53: ((0.20, 0.15, 0.12), (0.82, 0.84, 0.88)),  # Darkwood
    54: ((0.40, 0.37, 0.34), (0.26, 0.27, 0.30)),  # Ironwood
    55: ((0.42, 0.58, 0.26), (0.95, 0.76, 0.30)),  # Livewood
    56: ((0.93, 0.90, 0.83), (0.66, 0.08, 0.08)),  # Bloodwood
}
BOW_STRING = (0.86, 0.82, 0.70)
BOW_TILT = float(os.environ.get("BOW_TILT", "45"))
BOW_OUT = float(os.environ.get("BOW_OUT", "0.07"))  # metres out from the hand, away from the body
BOW_HAND = float(os.environ.get("BOW_HAND", "0"))  # (testing: the bow hand's turn while aiming)  # degrees about the hand slot's z


def load_bow(path, weapon_scale, tex=512):
    """The bow, decimated, laid out afresh (xatlas) and its colours baked from the original onto that layout;
    a string added; in the left hand slot's units: the grip at the origin, up the bow -> slot +x, forward
    (the bow's -x) -> slot +y. Its texture has 16 extra rows at the bottom: the string's colour."""
    import xatlas
    from scipy.spatial import cKDTree
    from scipy import ndimage
    sc = trimesh.load(path)
    g = list(sc.geometry.values())[0]
    orig = trimesh.Trimesh(np.asarray(g.vertices, float), np.asarray(g.faces), process=False)
    ouv = np.asarray(g.visual.uv, float)
    img = np.asarray(g.visual.material.baseColorTexture.convert("RGB"), np.float32) / 255.0
    # the original's surface, sampled with its colours
    pts, fi = trimesh.sample.sample_surface_even(orig, 400000) if hasattr(trimesh.sample, "sample_surface_even") else trimesh.sample.sample_surface(orig, 400000)
    bary = trimesh.triangles.points_to_barycentric(orig.triangles[fi], pts)
    puv = np.einsum("ij,ijk->ik", bary, ouv[orig.faces[fi]])
    H, W = img.shape[:2]
    pcol = img[np.clip(((1 - puv[:, 1] % 1.0) * H).astype(int), 0, H - 1), np.clip(((puv[:, 0] % 1.0) * W).astype(int), 0, W - 1)]
    surf = cKDTree(pts)
    m = orig.simplify_quadric_decimation(face_count=9000)
    m = trimesh.Trimesh(np.asarray(m.vertices), np.asarray(m.faces), process=True)
    vmap, fidx, uvs = xatlas.parametrize(np.asarray(m.vertices, np.float32), np.asarray(m.faces, np.uint32))
    Vm, Fm = np.asarray(m.vertices)[vmap], fidx.astype(int)
    # bake: every texel the layout covers -> where it is -> the original's colour there
    tri_uv = uvs[Fm] * tex
    tp, tix = [], []
    for f in range(len(Fm)):
        t = tri_uv[f]
        x0, y0 = np.floor(t.min(axis=0)).astype(int)
        x1, y1 = np.ceil(t.max(axis=0)).astype(int)
        gxx, gyy = np.meshgrid(np.arange(max(x0, 0), min(x1, tex - 1) + 1) + 0.5, np.arange(max(y0, 0), min(y1, tex - 1) + 1) + 0.5)
        P2 = np.stack([gxx.ravel(), gyy.ravel()], axis=1)
        a_, b_, c_ = t
        den = (b_[1] - c_[1]) * (a_[0] - c_[0]) + (c_[0] - b_[0]) * (a_[1] - c_[1])
        if abs(den) < 1e-12:
            continue
        w0 = ((b_[1] - c_[1]) * (P2[:, 0] - c_[0]) + (c_[0] - b_[0]) * (P2[:, 1] - c_[1])) / den
        w1 = ((c_[1] - a_[1]) * (P2[:, 0] - c_[0]) + (a_[0] - c_[0]) * (P2[:, 1] - c_[1])) / den
        w2 = 1 - w0 - w1
        ins = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if ins.any():
            tp.append(np.stack([w0[ins], w1[ins], w2[ins]], axis=1) @ Vm[Fm[f]])
            tix.append(P2[ins].astype(int))
    tp, tix = np.concatenate(tp), np.concatenate(tix)
    _, nb = surf.query(tp, k=4, workers=-1)
    albedo = np.zeros((tex, tex, 3), np.float32)
    filled = np.zeros((tex, tex), bool)
    albedo[tix[:, 1], tix[:, 0]] = pcol[nb].mean(axis=1)
    filled[tix[:, 1], tix[:, 0]] = True
    _, (iy, ix) = ndimage.distance_transform_edt(~filled, return_indices=True)
    albedo = albedo[iy, ix]
    rows = tex + 16
    uv = np.stack([uvs[:, 0], uvs[:, 1] * tex / rows], axis=1)  # (glTF: v down the image, from the top)
    # the string: a thin tube between the nocks (just short of each tip, on the string side)
    top, bot = Vm[Vm[:, 1].argmax()], Vm[Vm[:, 1].argmin()]
    tube = trimesh.creation.cylinder(radius=0.0028, segment=[[bot[0], bot[1] + 0.035, 0.0], [top[0], top[1] - 0.035, 0.0]], sections=6)
    V = np.concatenate([Vm, tube.vertices])
    F = np.concatenate([Fm, tube.faces + len(Vm)])
    uv = np.concatenate([uv, np.tile([0.5, (tex + 8) / rows], (len(tube.vertices), 1))])
    grip = Vm[np.abs(Vm[:, 1] - (Vm[:, 1].min() + Vm[:, 1].max()) / 2) < 0.08]
    gx, gy = grip[:, 0].min() + 0.03, (Vm[:, 1].min() + Vm[:, 1].max()) / 2
    k = 1.0 / weapon_scale
    P = np.stack([(V[:, 1] - gy) * k, -(V[:, 0] - gx) * k, V[:, 2] * k], axis=1)
    c, s_ = np.cos(np.radians(BOW_TILT)), np.sin(np.radians(BOW_TILT))
    P = P @ np.array([[c, s_, 0], [-s_, c, 0], [0, 0, 1]])  # (stood upright in the hand as it hangs)
    P[:, 2] += BOW_OUT / weapon_scale  # (out from the leg)
    print(f"bow: {len(orig.faces)} -> {len(F)} tris, {np.ptp(Vm[:, 1]):.2f} m, {filled.mean() * 100:.0f}% of its texture used")
    return trimesh.Trimesh(P, F, process=False), uv, albedo


def bow_png(albedo, wood, fit):
    """The bow's texture for one wood: the reddish wood recoloured (its light and grain kept), the grey wraps
    and fittings tinted to the fitting colour; then the string's rows."""
    lum = albedo @ np.array([0.3, 0.55, 0.15])
    sat = albedo.max(axis=2) - albedo.min(axis=2)
    is_wood = np.clip((sat - 0.05) / 0.08, 0, 1)[..., None]
    rel = (lum / max(np.median(lum), 1e-3))[..., None]
    out = is_wood * np.clip(rel * np.array(wood), 0, 1) + (1 - is_wood) * np.clip(rel * np.array(fit), 0, 1)
    out = np.concatenate([out, np.tile(np.array(BOW_STRING), (16, out.shape[1], 1))])
    buf = io.BytesIO()
    Image.fromarray((out * 255).astype(np.uint8)).save(buf, "PNG")
    return buf.getvalue()


def build(body_path, garments, head_gear=(), feet_gear=(), sword_path=None, bow_path=None):
    src = trimesh.load(body_path, force="mesh")
    V0 = np.asarray(src.vertices, dtype=np.float64)
    height = V0[:, 1].max() - V0[:, 1].min()
    V0 = (V0 - [0, V0[:, 1].min(), 0]) * (1.8 / height)
    V0 = make_fists(V0)
    body = trimesh.Trimesh(V0, src.faces, process=True)
    if len(body.faces) > TARGET_FACES:
        body = body.simplify_quadric_decimation(face_count=TARGET_FACES)
    body.merge_vertices()
    # the curled fingers come out of the decimation lumpy: smooth the hands into clean clay fists
    hand = np.abs(np.asarray(body.vertices)[:, 0]) > 0.80
    smoothed = body.copy()
    trimesh.smoothing.filter_taubin(smoothed, lamb=0.5, nu=-0.53, iterations=12)
    V = np.asarray(body.vertices).copy()
    blend = smooth01((np.abs(V[:, 0]) - 0.79) / 0.03)[:, None]
    dv = (np.asarray(smoothed.vertices) - V) * blend
    dv[np.linalg.norm(dv, axis=1) > 0.006] = 0.0  # (a stray vertex the smoothing flung away stays put)
    V = V + dv
    body = trimesh.Trimesh(V, np.asarray(body.faces), process=False)
    Vb = np.asarray(body.vertices)
    Fb = np.asarray(body.faces)
    print(f"body {len(Fb)} tris, {len(Vb)} verts")

    J, ends = fit_joints()
    joints, weights, label, gnames = skin_weights(Vb, Fb, J, ends)
    for g in gnames:
        print(f"  {g}: {(label == gnames.index(g)).sum()} verts")
    mask_mesh, mask_uv, chin = make_mask(body)
    fitted_gear = [(item_id, fit_head_gear(g, body)) for item_id, g in head_gear]
    # The mask is fixed to the head bone; the face under it must be too, or the chin and cheeks (which
    # the smoothing gave a share of the neck) swing out through it. From just under the chin up: all head.
    head_j = DEFORM.index("head")
    Vw = np.asarray(body.vertices)
    t = smooth01((Vw[:, 1] - (chin - 0.045)) / 0.04)
    Wd = np.zeros((len(Vw), len(DEFORM)))
    np.put_along_axis(Wd, joints.astype(int), weights, axis=1)
    Wd *= (1 - t)[:, None]
    Wd[:, head_j] += t
    top4 = np.argsort(-Wd, axis=1)[:, :4]
    weights = np.take_along_axis(Wd, top4, axis=1)
    weights = (weights / weights.sum(axis=1, keepdims=True)).astype(np.float32)
    joints = top4.astype(np.uint16)
    worn = []  # (name, garment, fitted mesh, joints, weights), from the inside out
    under = body
    for name, g, kind in garments:
        arm_verts = np.isin(label, [gnames.index("arm.l"), gnames.index("arm.r")])
        fm, fj, fw = fit_garment(g, kind, body, under, joints, weights, arm_verts)
        worn.append((name, g, fm, fj, fw))
        under = trimesh.util.concatenate([under, fm])
        print(f"  {name} fitted: {len(fm.faces)} tris")
    for item_id, g in feet_gear:  # (over the pants; nothing goes over them)
        fm, fj, fw = fit_boots(g, body, under, joints, weights)
        worn.append((f"Gear_Feet_{item_id}", g, fm, fj, fw))
        print(f"  boots {item_id} fitted: {len(fm.faces)} tris")
    # texture coordinates: the pelvis (torso and thighs between MAP_Y0 and MAP_Y1) reads the front or back
    # map, by which side each face lies on; everything else reads the skin block. Vertices are split
    # where faces of different kinds meet.
    N0 = np.asarray(body.vertex_normals)
    lower_v = np.isin(label, [gnames.index(g) for g in ("torso", "leg.l", "leg.r")])
    FV = Vb[Fb]
    inside = (P.briefs and True) & lower_v[Fb].all(axis=1) & (FV[:, :, 1].min(axis=1) > MAP_Y0 + 0.01) & (FV[:, :, 1].max(axis=1) < MAP_Y1 - 0.01) \
        & (np.abs(FV[:, :, 0]).max(axis=1) < MAP_X - 0.01)
    back = FV[:, :, 2].mean(axis=1) < -0.03
    kind = np.where(inside, np.where(back, 2, 1), 0)  # 0 skin block, 1 front map, 2 back map
    key = Fb * 4 + kind[:, None]
    uniq, inv = np.unique(key.reshape(-1), return_inverse=True)
    src_v, vk = uniq // 4, uniq % 4
    Vb, N, joints, weights = Vb[src_v], N0[src_v], joints[src_v], weights[src_v]
    UV = np.where((vk == 0)[:, None], np.array(block_uv(SKIN))[None, :], map_uv(Vb, vk == 2))
    Fb = inv.reshape(-1, 3)
    tex_png = texture_png(regions if P.briefs else (lambda Q, lower=None: np.full(len(Q), SKIN)))
    # --- the skeleton: KayKit's rest rotations turned onto this body's bones ---
    kk = KayKit(os.path.join(ASSETS, "characters", "Knight.glb"))
    Rkk = {b: kk.world_rot(b) for b in DEFORM + SLOTS}
    Rbind = {}
    for b in DEFORM:
        if b == "root":
            Rbind[b] = np.eye(3)
            continue
        kdir = Rkk[b] @ np.array([0, 1, 0])
        if b in CHILD:
            mdir = J[CHILD[b]] - J[b]
        elif b in ends:
            mdir = ends[b] - J[b]
        else:
            mdir = kdir
        Rbind[b] = rot_between(kdir, mdir) @ Rkk[b]
    for s in SLOTS:
        Rbind[s] = Rbind[PARENT[s]] @ kk.local_rot(kk.by_name[s])
    heel_back = abs(float(np.asarray(body.vertices)[np.asarray(body.vertices)[:, 1] < 0.05][:, 2].min()) - J["foot.l"][2])
    gaits = {name: gait_clip(name, J, ends, Rbind, PARENT, heel_back) for name in GAIT_SPEED}
    gaits["Bow_Shoot"] = shoot_clip(J, Rbind, PARENT)
    local_t = {"root": np.zeros(3)}
    for b in DEFORM[1:] + SLOTS:
        local_t[b] = Rbind[PARENT[b]].T @ (J[b] - J[PARENT[b]])

    leg_ours = J["upperleg.l"][1]
    leg_kk = kk.world_pos("upperleg.l")[1]
    motion_scale = leg_ours / leg_kk
    kk_hips_rest = np.array(kk.nodes[kk.by_name["hips"]].translation)
    print(f"leg length: ours {leg_ours:.3f} m, KayKit {leg_kk:.3f} -> motion x{motion_scale:.2f}")

    os.makedirs(OUT_DIR, exist_ok=True)
    kk_height = 2.0
    try:
        km = trimesh.load(os.path.join(ASSETS, "characters", "Knight.glb"), force="mesh")
        kk_height = float(km.bounds[1][1] - km.bounds[0][1])
    except Exception:
        pass
    weapon_scale = 1.8 / kk_height * 1.12
    print(f"KayKit hero height {kk_height:.2f} -> weapons x{weapon_scale:.2f}")
    sword = load_sword(sword_path, weapon_scale) if sword_path and os.path.exists(sword_path) else None
    kk_sword = kk.nodes[kk.by_name["1H_Sword"]]  # (how KayKit holds a sword in the right hand)
    bow = load_bow(bow_path, weapon_scale) if bow_path and os.path.exists(bow_path) else None

    for cls, kfile in CLASSES:
        if os.environ.get("HERO_ONLY") and f"{P.name}_{cls}" != os.environ["HERO_ONLY"]:
            continue  # (testing one hero)
        kc = KayKit(os.path.join(ASSETS, "characters", kfile))
        w = Writer()
        palette_tex = w.image(tex_png)
        body_mat = w.material("HeroBody", texture=palette_tex, rough=0.9)
        idx = {}
        for b in DEFORM + SLOTS:
            q = kc.nodes[kc.by_name[b]].rotation or [0, 0, 0, 1]
            idx[b] = w.node(name=b, translation=local_t[b].tolist(), rotation=list(q), children=[])
        for b in DEFORM[1:] + SLOTS:
            w.g.nodes[idx[PARENT[b]]].children.append(idx[b])
        ibm = []
        for b in DEFORM:
            Mb = np.eye(4)
            Mb[:3, :3] = Rbind[b]
            Mb[:3, 3] = J[b]
            ibm.append(np.linalg.inv(Mb).T.reshape(-1))
        ibm_acc = w.accessor(np.array(ibm, dtype=np.float32), "MAT4", 5126)
        w.g.skins.append(gl.Skin(name="Hero", joints=[idx[b] for b in DEFORM], inverseBindMatrices=ibm_acc, skeleton=idx["root"]))
        body_mesh = w.mesh("Hero_Body", Vb, N, UV, Fb, body_mat, joints, weights)
        body_node = w.node(name="Hero_Body", mesh=body_mesh, skin=0)
        cloth_nodes = []
        for name, g, fm, fj, fw in worn:
            alb = w.image(g.albedo)
            nrm = w.image(g.normal)
            tmat = w.material(name, texture=alb, rough=0.95)
            w.g.materials[tmat].doubleSided = True
            w.g.materials[tmat].normalTexture = gl.NormalMaterialTexture(index=nrm, scale=0.8)
            mi = w.mesh(name, np.asarray(fm.vertices), np.asarray(fm.vertex_normals), g.uv, np.asarray(fm.faces), tmat, fj, fw)
            cloth_nodes.append(w.node(name=name, mesh=mi, skin=0))
        # the mask (the game shows it, painted, when the hero wears one); all on the head bone
        mtex = w.image(mask_png())
        w.g.samplers.append(gl.Sampler(magFilter=9728, minFilter=9728, wrapS=33071, wrapT=33071))
        w.g.textures[mtex].sampler = len(w.g.samplers) - 1
        mmat = w.material("Mask", texture=mtex, rough=0.6)
        w.g.materials[mmat].doubleSided = True
        nv = len(mask_mesh.vertices)
        mj = np.tile([DEFORM.index("head"), 0, 0, 0], (nv, 1)).astype(np.uint16)
        mw = np.tile([1.0, 0, 0, 0], (nv, 1)).astype(np.float32)
        mi = w.mesh("Mask", np.asarray(mask_mesh.vertices), np.asarray(mask_mesh.vertex_normals), mask_uv, np.asarray(mask_mesh.faces), mmat, mj, mw)
        cloth_nodes.append(w.node(name="Mask", mesh=mi, skin=0))
        # head gear: on the head bone, hidden until worn
        for item_id, (gm, guv, gpng) in fitted_gear:
            gtex = w.image(gpng)
            gmat = w.material(f"Gear_Head_{item_id}", texture=gtex, rough=0.55)
            nv = len(gm.vertices)
            gj = np.tile([DEFORM.index("head"), 0, 0, 0], (nv, 1)).astype(np.uint16)
            gw = np.tile([1.0, 0, 0, 0], (nv, 1)).astype(np.float32)
            gi_ = w.mesh(f"Gear_Head_{item_id}", np.asarray(gm.vertices), np.asarray(gm.vertex_normals), guv, np.asarray(gm.faces), gmat, gj, gw)
            cloth_nodes.append(w.node(name=f"Gear_Head_{item_id}", mesh=gi_, skin=0))
        # the class's weapons, in the hand slots
        tex_map = {}
        for i, n in enumerate(kc.nodes):
            if n.mesh is None or n.skin is not None:
                continue
            parent = kc.nodes[kc.parent.get(i)].name if kc.parent.get(i) is not None else None
            if parent not in SLOTS:
                continue
            km_ = kc.g.meshes[n.mesh]
            prims = []
            for pr in km_.primitives:
                pos = kc.accessor(pr.attributes.POSITION)
                nrm = kc.accessor(pr.attributes.NORMAL)
                uv = kc.accessor(pr.attributes.TEXCOORD_0) if pr.attributes.TEXCOORD_0 is not None else None
                ind = kc.accessor(pr.indices).reshape(-1)
                mat = kc.g.materials[pr.material] if pr.material is not None else None
                tex = None
                if mat and mat.pbrMetallicRoughness and mat.pbrMetallicRoughness.baseColorTexture:
                    ti = mat.pbrMetallicRoughness.baseColorTexture.index
                    if ti not in tex_map:
                        im = kc.g.images[kc.g.textures[ti].source]
                        bv = kc.g.bufferViews[im.bufferView]
                        tex_map[ti] = w.image(bytes(kc.blob[(bv.byteOffset or 0):(bv.byteOffset or 0) + bv.byteLength]))
                    tex = tex_map[ti]
                mi_ = w.material(n.name, texture=tex, rough=0.7)
                prims.append(w.mesh(n.name, pos, nrm, uv, ind, mi_))
            wn = w.node(name=n.name, mesh=prims[0], translation=(np.array(n.translation or [0, 0, 0]) * weapon_scale).tolist(),
                        rotation=list(n.rotation or [0, 0, 0, 1]), scale=[weapon_scale] * 3)
            w.g.nodes[idx[parent]].children.append(wn)
        # the swords, by metal: one mesh's data, a palette each; in the right hand, hidden until held
        if sword is not None:
            sm, suv = sword
            first = None
            for item_id, colors in SWORD_METALS.items():
                stex = w.image(palette_png(colors))
                smat = w.material(f"Gear_Main_{item_id}", texture=stex, rough=0.4)
                w.g.materials[smat].pbrMetallicRoughness.metallicFactor = 0.35
                if first is None:
                    first = w.mesh(f"Gear_Main_{item_id}", np.asarray(sm.vertices), np.asarray(sm.vertex_normals), suv, np.asarray(sm.faces), smat)
                    mesh_i = first
                else:  # (the same vertices; another palette)
                    src = w.g.meshes[first].primitives[0]
                    w.g.meshes.append(gl.Mesh(name=f"Gear_Main_{item_id}", primitives=[gl.Primitive(attributes=src.attributes, indices=src.indices, material=smat)]))
                    mesh_i = len(w.g.meshes) - 1
                sn = w.node(name=f"Gear_Main_{item_id}", mesh=mesh_i, translation=(np.array(kk_sword.translation or [0, 0, 0]) * weapon_scale).tolist(),
                            rotation=list(kk_sword.rotation or [0, 0, 0, 1]), scale=[weapon_scale] * 3)
                w.g.nodes[idx["handslot.r"]].children.append(sn)
        # the bows, by wood: one mesh's data, a texture each; in the left hand, hidden until held
        if bow is not None:
            bm, buv, balbedo = bow
            first = None
            for item_id, (wood, fit) in BOW_WOODS.items():
                btex = w.image(bow_png(balbedo, wood, fit))
                bmat = w.material(f"Gear_Main_{item_id}", texture=btex, rough=0.7)
                if first is None:
                    first = w.mesh(f"Gear_Main_{item_id}", np.asarray(bm.vertices), np.asarray(bm.vertex_normals), buv, np.asarray(bm.faces), bmat)
                    mesh_i = first
                else:
                    src = w.g.meshes[first].primitives[0]
                    w.g.meshes.append(gl.Mesh(name=f"Gear_Main_{item_id}", primitives=[gl.Primitive(attributes=src.attributes, indices=src.indices, material=bmat)]))
                    mesh_i = len(w.g.meshes) - 1
                bn = w.node(name=f"Gear_Main_{item_id}", mesh=mesh_i, scale=[weapon_scale] * 3)
                w.g.nodes[idx["handslot.l"]].children.append(bn)
        rig = w.node(name="Rig", children=[idx["root"], body_node] + cloth_nodes)
        w.g.scenes[0].nodes = [rig]
        # animations: rotations as authored; hips and root travel as far as these legs carry them
        for name in gaits:
            _, rots, hips_t, times = gaits[name]
            samplers, channels = [], []
            ti = w.accessor(times.reshape(-1, 1), "SCALAR", 5126, minmax=True)
            for b, qs in rots.items():
                vi = w.accessor(qs, "VEC4", 5126)
                samplers.append(gl.AnimationSampler(input=ti, output=vi, interpolation="LINEAR"))
                channels.append(gl.AnimationChannel(sampler=len(samplers) - 1, target=gl.AnimationChannelTarget(node=idx[b], path="rotation")))
            vi = w.accessor(hips_t, "VEC3", 5126)
            samplers.append(gl.AnimationSampler(input=ti, output=vi, interpolation="LINEAR"))
            channels.append(gl.AnimationChannel(sampler=len(samplers) - 1, target=gl.AnimationChannelTarget(node=idx["hips"], path="translation")))
            w.g.animations.append(gl.Animation(name=name, samplers=samplers, channels=channels))
        for a in kc.g.animations:
            if a.name in GAIT_SPEED:
                continue
            samplers, channels = [], []
            for ch in a.channels:
                tname = kc.nodes[ch.target.node].name
                if tname not in idx:
                    continue
                path = ch.target.path
                if path == "scale" or (path == "translation" and tname not in ("hips", "root")):
                    continue
                s = a.samplers[ch.sampler]
                times = kc.accessor(s.input).astype(np.float32)
                vals = kc.accessor(s.output).astype(np.float32)
                if path == "rotation" and tname in ("upperarm.l", "upperarm.r") and tname[-1] in arms_turned(a.name):
                    free = tname[-1] in FREE_HAND[cls]
                    vals = settle_arm(vals.astype(np.float64), tname[-1], Rkk["chest"], extra=math.radians(12.0) if free else 0.0).astype(np.float32)
                if path == "rotation" and tname[-1:] in FREE_HAND[cls] and tname[-1] in arms_turned(a.name):
                    rest = kc.nodes[kc.by_name[tname]].rotation or [0, 0, 0, 1]
                    if tname[:-2] in ("wrist", "hand"):
                        vals = relax(vals.astype(np.float64), rest, 0.33).astype(np.float32)
                    elif tname[:-2] == "lowerarm" and a.name.startswith(("Walking", "Running")):
                        vals = relax(vals.astype(np.float64), rest, 0.55).astype(np.float32)
                if path == "translation":
                    if tname == "hips":
                        vals = (local_t["hips"] + (vals - kk_hips_rest) * motion_scale).astype(np.float32)
                    else:
                        vals = (vals * motion_scale).astype(np.float32)
                ti = w.accessor(times.reshape(-1, 1), "SCALAR", 5126, minmax=True)
                vi = w.accessor(vals, "VEC4" if path == "rotation" else "VEC3", 5126)
                samplers.append(gl.AnimationSampler(input=ti, output=vi, interpolation=s.interpolation or "LINEAR"))
                channels.append(gl.AnimationChannel(sampler=len(samplers) - 1, target=gl.AnimationChannelTarget(node=idx[tname], path=path)))
            w.g.animations.append(gl.Animation(name=a.name, samplers=samplers, channels=channels))
        out = os.path.join(OUT_DIR, f"{P.name}_{cls}.glb")
        w.save(out)
        print(f"wrote {out} ({os.path.getsize(out) // 1024} KB)")


if __name__ == "__main__":
    # build_mannequin.py <male body.glb> <female body.glb> <garment folder>   (files named as in GARMENTS)
    for prof, path in ((MALE, sys.argv[1]), (FEMALE, sys.argv[2])):
        P = prof
        if os.environ.get("HERO_ONLY") and not os.environ["HERO_ONLY"].startswith(P.name):
            continue
        print(f"=== {P.name} ===")
        garments = [(name, cached_garment(os.path.join(sys.argv[3], f), h), kind) for name, f, kind, h in GARMENTS[P.name]]
        head_gear = [(i, load_rigid(os.path.join(sys.argv[3], f))) for i, f in HEAD_GEAR]
        feet_gear = [(i, cached_garment(os.path.join(sys.argv[3], f), h, 2)) for i, f, h in FEET_GEAR[P.name]]
        build(path, garments, head_gear, feet_gear, os.path.join(sys.argv[3], SWORD_FILE), os.path.join(sys.argv[3], BOW_FILE))
