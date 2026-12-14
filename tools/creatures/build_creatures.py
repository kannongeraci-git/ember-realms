"""Ember Realms: the Darkwood's creatures, built for the game (python3 build_creatures.py).

Wolf.glb   the Khronos sample Fox (model CC0 by PixelMannen; rig and animation CC-BY 4.0 by @tomkranis; glTF by
           @AsoboStudio and @scurest), coloured grey, its clips renamed to the names the game plays for a monster
           (Idle, Walking_D_Skeletons, Running_A) and three clips added: Bite, Hit_A and Death_C_Skeletons.
Spider.glb made here from scratch (CC0): a body, an abdomen and eight two-part legs, skinned to a small rig, with
           the same six clips, the legs stepping in the alternating gait real spiders use.
Scorpion.glb (the Sunscar's) made here from scratch (CC0): a flat body, two pincers, eight legs and a five-part tail
           curled over its back with a sting; the same six clips (its "Bite" is the tail striking over its head).

Both face +Z (as KayKit's characters do), with Y up.
"""

import io
import math
import os
import sys

import numpy as np
import pygltflib as gl
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "games", "realms", "assets", "creatures")
FPS = 30

FLOAT, USHORT, UBYTE = 5126, 5123, 5121


# --- small quaternion helpers (x, y, z, w) ---
def q_axis(axis, angle):
    axis = np.asarray(axis, float)
    axis = axis / np.linalg.norm(axis)
    s = math.sin(angle / 2)
    return np.array([axis[0] * s, axis[1] * s, axis[2] * s, math.cos(angle / 2)])


def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([aw * bx + ax * bw + ay * bz - az * by,
                     aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw,
                     aw * bw - ax * bx - ay * by - az * bz])


def q_rotate(q, v):
    qv = np.array([v[0], v[1], v[2], 0.0])
    conj = np.array([-q[0], -q[1], -q[2], q[3]])
    return q_mul(q_mul(q, qv), conj)[:3]


def smooth(x):
    x = min(max(x, 0.0), 1.0)
    return x * x * (3 - 2 * x)


def keys(t, points):
    """Piecewise smooth interpolation through (time, value) points."""
    if t <= points[0][0]:
        return points[0][1]
    for (t0, v0), (t1, v1) in zip(points, points[1:]):
        if t <= t1:
            f = smooth((t - t0) / (t1 - t0))
            return v0 + (v1 - v0) * f
    return points[-1][1]


class Blob:
    """Appends data to a glTF's binary buffer and makes accessors for it."""

    def __init__(self, g, data=b""):
        self.g = g
        self.data = bytearray(data)

    def view(self, raw, target=None):
        while len(self.data) % 4:
            self.data += b"\0"
        off = len(self.data)
        self.data += raw
        self.g.bufferViews.append(gl.BufferView(buffer=0, byteOffset=off, byteLength=len(raw), target=target))
        return len(self.g.bufferViews) - 1

    def accessor(self, arr, kind, comp=FLOAT, target=None, minmax=False):
        arr = np.ascontiguousarray(arr)
        v = self.view(arr.tobytes(), target)
        a = gl.Accessor(bufferView=v, componentType=comp, count=int(arr.shape[0]), type=kind)
        if minmax:
            a.min = arr.min(axis=0).astype(float).tolist()
            a.max = arr.max(axis=0).astype(float).tolist()
        self.g.accessors.append(a)
        return len(self.g.accessors) - 1

    def finish(self):
        while len(self.data) % 4:
            self.data += b"\0"
        self.g.buffers = [gl.Buffer(byteLength=len(self.data))]
        self.g.set_binary_blob(bytes(self.data))


def add_clip(g, blob, name, seconds, tracks):
    """tracks: {node index: (path, fn(t) -> value)}; sampled at FPS."""
    times = np.arange(0.0, seconds + 1e-6, 1.0 / FPS, dtype=np.float32)
    anim = gl.Animation(name=name, channels=[], samplers=[])
    t_acc = blob.accessor(times.reshape(-1, 1), "SCALAR", minmax=True)
    for node, (path, fn) in tracks.items():
        vals = np.array([fn(float(t)) for t in times], dtype=np.float32)
        kind = "VEC4" if path == "rotation" else "VEC3"
        out = blob.accessor(vals, kind)
        anim.samplers.append(gl.AnimationSampler(input=t_acc, output=out, interpolation="LINEAR"))
        anim.channels.append(gl.AnimationChannel(sampler=len(anim.samplers) - 1, target=gl.AnimationChannelTarget(node=node, path=path)))
    g.animations.append(anim)


# ------------------------------------------------------------------------------------------
# The wolf
# ------------------------------------------------------------------------------------------
def build_wolf():
    g = gl.GLTF2().load(os.path.join(HERE, "Fox.glb"))
    raw = g.binary_blob()

    def read(i):
        a = g.accessors[i]
        v = g.bufferViews[a.bufferView]
        n = {"SCALAR": 1, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a.type]
        return np.frombuffer(raw, dtype=np.float32, count=a.count * n, offset=v.byteOffset + (a.byteOffset or 0)).reshape(a.count, n).copy()

    names = {"Survey": "Idle", "Walk": "Walking_D_Skeletons", "Run": "Running_A"}
    for a in g.animations:
        a.name = names.get(a.name, a.name)
    # the standing pose: the first frame of Idle, for every bone it moves
    idle = next(a for a in g.animations if a.name == "Idle")
    rest = {}
    for ch in idle.channels:
        rest[(ch.target.node, ch.target.path)] = read(idle.samplers[ch.sampler].output)[0]
    node = {n.name: i for i, n in enumerate(g.nodes)}
    root, neck, head = node["b_Root_00"], node["b_Neck_04"], node["b_Head_05"]
    root_rot = np.array(g.nodes[root].rotation or [0, 0, 0, 1], float)

    # the grey coat: the fox's colours, by brightness, onto a wolf's greys
    img_view = g.bufferViews[g.images[0].bufferView]
    png = bytes(raw[img_view.byteOffset:img_view.byteOffset + img_view.byteLength])
    im = np.asarray(Image.open(io.BytesIO(png)).convert("RGB")).astype(np.float32) / 255.0
    lum = (im @ np.array([0.3, 0.55, 0.15], np.float32))
    lum = np.clip((lum - 0.12) / 0.8, 0, 1) ** 0.85
    dark, light = np.array([0.13, 0.14, 0.16]), np.array([0.70, 0.70, 0.72])
    grey = dark + (light - dark) * lum[..., None]
    out = io.BytesIO()
    Image.fromarray((grey * 255).clip(0, 255).astype(np.uint8)).save(out, "PNG")

    blob = Blob(g, raw)
    g.images[0].bufferView = blob.view(out.getvalue())

    def constant_tracks():
        tr = {}
        for (n, path), v in rest.items():
            tr[n] = tr.get(n, {})
            tr[n][path] = v
        return tr

    def clip(name, seconds, root_fn, neck_fn=None):
        """root_fn(t) -> (pitch, roll, forward, up); neck_fn(t) -> extra nod (radians, about the neck's own z)."""
        tracks = {}
        base = constant_tracks()
        # every bone holds its standing pose, except those moved below
        flat = []
        for n, paths in base.items():
            for path, v in paths.items():
                flat.append((n, path, v))
        anim_tracks = []
        for n, path, v in flat:
            if n in (root, neck):
                continue
            anim_tracks.append((n, path, (lambda vv: (lambda t: vv))(v)))

        def root_rot_fn(t):
            pitch, roll, _, _ = root_fn(t)
            d = q_mul(q_axis((0, 0, 1), roll), q_axis((1, 0, 0), pitch))
            return q_mul(d, root_rot)

        def root_pos_fn(t):
            _, _, fwd, up = root_fn(t)
            return np.array([0.0, up, fwd])

        anim_tracks.append((root, "rotation", root_rot_fn))
        anim_tracks.append((root, "translation", root_pos_fn))
        neck_rest = rest.get((neck, "rotation"), np.array(g.nodes[neck].rotation or [0, 0, 0, 1]))
        anim_tracks.append((neck, "rotation", lambda t: q_mul(neck_rest, q_axis((0, 0, 1), neck_fn(t) if neck_fn else 0.0))))
        times = np.arange(0.0, seconds + 1e-6, 1.0 / FPS, dtype=np.float32)
        anim = gl.Animation(name=name, channels=[], samplers=[])
        t_acc = blob.accessor(times.reshape(-1, 1), "SCALAR", minmax=True)
        for n, path, fn in anim_tracks:
            vals = np.array([fn(float(t)) for t in times], dtype=np.float32)
            out_acc = blob.accessor(vals, "VEC4" if path == "rotation" else "VEC3")
            anim.samplers.append(gl.AnimationSampler(input=t_acc, output=out_acc, interpolation="LINEAR"))
            anim.channels.append(gl.AnimationChannel(sampler=len(anim.samplers) - 1, target=gl.AnimationChannelTarget(node=n, path=path)))
        g.animations.append(anim)

    # units here: the fox's own (about 79 tall)
    clip("Bite", 0.9, lambda t: (keys(t, [(0, 0), (0.25, -0.18), (0.45, 0.22), (0.9, 0)]), 0.0,
                                 keys(t, [(0, 0), (0.25, -9), (0.45, 22), (0.9, 0)]), keys(t, [(0, 0), (0.25, 2), (0.45, 4), (0.9, 0)])),
         lambda t: keys(t, [(0, 0), (0.25, 0.35), (0.45, -0.45), (0.65, -0.2), (0.9, 0)]))
    clip("Hit_A", 0.6, lambda t: (keys(t, [(0, 0), (0.1, -0.2), (0.6, 0)]), keys(t, [(0, 0), (0.1, 0.08), (0.6, 0)]),
                                  keys(t, [(0, 0), (0.1, -12), (0.6, 0)]), 0.0),
         lambda t: keys(t, [(0, 0), (0.1, 0.3), (0.6, 0)]))
    clip("Death_C_Skeletons", 1.3, lambda t: (keys(t, [(0, 0), (0.3, -0.15), (0.9, 0.05)]), keys(t, [(0, 0), (0.3, 0.2), (0.9, 1.5), (1.3, 1.5)]),
                                              keys(t, [(0, 0), (0.3, -4), (1.3, -6)]), keys(t, [(0, 0), (0.3, 5), (0.9, 9), (1.3, 9)])),
         lambda t: keys(t, [(0, 0), (0.5, 0.3), (1.3, -0.25)]))
    blob.finish()
    os.makedirs(OUT, exist_ok=True)
    g.save_binary(os.path.join(OUT, "Wolf.glb"))
    print("Wolf.glb:", [a.name for a in g.animations])


# ------------------------------------------------------------------------------------------
# The spider (metres; it stands about 0.6 high and 1.5 across)
# ------------------------------------------------------------------------------------------
def ellipsoid(center, radii, segs=14, rings=10):
    vs, ns, idx = [], [], []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        for s in range(segs + 1):
            th = 2 * math.pi * s / segs
            n = np.array([math.sin(phi) * math.cos(th), math.cos(phi), math.sin(phi) * math.sin(th)])
            vs.append(np.asarray(center) + n * radii)
            nn = n / np.asarray(radii)
            ns.append(nn / np.linalg.norm(nn))
    for r in range(rings):
        for s in range(segs):
            a, b = r * (segs + 1) + s, (r + 1) * (segs + 1) + s
            idx += [a, b, a + 1, a + 1, b, b + 1]
    return np.array(vs), np.array(ns), np.array(idx)


def tube(p0, p1, r0, r1, segs=8):
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    axis = p1 - p0
    axis /= np.linalg.norm(axis)
    side = np.cross(axis, [0, 1, 0])
    if np.linalg.norm(side) < 1e-3:
        side = np.cross(axis, [1, 0, 0])
    side /= np.linalg.norm(side)
    up = np.cross(side, axis)
    vs, ns, idx = [], [], []
    for end, (p, r) in enumerate(((p0, r0), (p1, r1))):
        for s in range(segs + 1):
            th = 2 * math.pi * s / segs
            n = side * math.cos(th) + up * math.sin(th)
            vs.append(p + n * r)
            ns.append(n)
    for s in range(segs):
        a, b = s, segs + 1 + s
        idx += [a, b, a + 1, a + 1, b, b + 1]
    # caps (a point at each end)
    vs += [p0 - axis * r0 * 0.6, p1 + axis * r1 * 0.6]
    ns += [-axis, axis]
    c0, c1 = len(vs) - 2, len(vs) - 1
    for s in range(segs):
        idx += [c0, s + 1, s, c1, segs + 1 + s, segs + 2 + s]
    return np.array(vs), np.array(ns), np.array(idx)


def build_spider():
    g = gl.GLTF2(asset=gl.Asset(version="2.0", generator="Ember Realms creature builder"))
    g.scenes = [gl.Scene(nodes=[])]
    g.scene = 0
    blob = Blob(g)

    # --- the rig: root (on the ground), body (its middle), abdomen, eight legs of two bones ---
    bones = []  # (name, parent index or -1, global position)

    def bone(name, parent, pos):
        bones.append((name, parent, np.asarray(pos, float)))
        return len(bones) - 1

    ROOT = bone("root", -1, (0, 0, 0))
    BODY = bone("body", ROOT, (0, 0.36, 0.05))
    ABD = bone("abdomen", BODY, (0, 0.4, -0.12))
    legs = []  # (upper bone, lower bone, outward direction, side)
    hip_z = [0.25, 0.14, 0.03, -0.08]
    fan = [0.95, 0.35, -0.25, -0.85]  # forward lean of each pair (radians from straight out)
    for side, sx in (("l", 1.0), ("r", -1.0)):
        for k in range(4):
            out = np.array([sx * math.cos(fan[k]), 0.0, math.sin(fan[k])])
            hip = np.array([sx * 0.13, 0.36, hip_z[k]])
            knee = hip + out * 0.34 + np.array([0, 0.24, 0])
            foot = hip + out * 0.78
            foot[1] = 0.0
            up = bone(f"leg{k}{side}.upper", BODY, hip)
            low = bone(f"leg{k}{side}.lower", up, knee)
            legs.append((up, low, out, sx, k, hip, knee, foot))

    # --- the mesh, each piece skinned wholly to one bone ---
    parts = {"shell": [], "abdomen": [], "leg": [], "eye": []}

    def add(group, mesh, b):
        parts[group].append((mesh, b))

    add("shell", ellipsoid((0, 0.36, 0.12), (0.17, 0.12, 0.2)), BODY)
    add("abdomen", ellipsoid((0, 0.42, -0.3), (0.27, 0.23, 0.34)), ABD)
    add("abdomen", ellipsoid((0, 0.6, -0.28), (0.12, 0.05, 0.2), 10, 6), ABD)  # the marking on its back
    for sx in (1, -1):  # fangs and eyes
        add("shell", tube((sx * 0.05, 0.3, 0.3), (sx * 0.035, 0.18, 0.36), 0.03, 0.008, 6), BODY)
        add("eye", ellipsoid((sx * 0.05, 0.43, 0.3), (0.028, 0.028, 0.028), 8, 6), BODY)
        add("eye", ellipsoid((sx * 0.09, 0.41, 0.27), (0.02, 0.02, 0.02), 8, 6), BODY)
    for up, low, out, sx, k, hip, knee, foot in legs:
        add("leg", tube(hip, knee, 0.035, 0.03), up)
        add("leg", tube(knee, foot, 0.03, 0.012), low)

    mats = {"shell": ([0.11, 0.08, 0.07, 1], 0.55), "abdomen": ([0.09, 0.07, 0.07, 1], 0.6), "leg": ([0.14, 0.1, 0.08, 1], 0.7),
            "eye": ([0.9, 0.08, 0.05, 1], 0.2)}
    # the abdomen's marking: a dull red; drawn with the abdomen's material but its own colour would need a second
    # material, so the marking piece goes in a group of its own
    parts["mark"] = [parts["abdomen"].pop()]
    mats["mark"] = ([0.45, 0.06, 0.04, 1], 0.5)

    prims = []
    for gname, pieces in parts.items():
        if not pieces:
            continue
        V, N, J, I = [], [], [], []
        base = 0
        for (v, n, i), b in pieces:
            V.append(v)
            N.append(n)
            J.append(np.full(len(v), b))
            I.append(i + base)
            base += len(v)
        V = np.concatenate(V).astype(np.float32)
        N = np.concatenate(N).astype(np.float32)
        joints = np.zeros((len(V), 4), np.uint16)
        joints[:, 0] = np.concatenate(J)
        weights = np.zeros((len(V), 4), np.float32)
        weights[:, 0] = 1.0
        I = np.concatenate(I).astype(np.uint32)
        color, rough = mats[gname]
        g.materials.append(gl.Material(name=gname, pbrMetallicRoughness=gl.PbrMetallicRoughness(baseColorFactor=color, metallicFactor=0.0, roughnessFactor=rough)))
        attrs = gl.Attributes(POSITION=blob.accessor(V, "VEC3", target=34962, minmax=True), NORMAL=blob.accessor(N, "VEC3", target=34962),
                              JOINTS_0=blob.accessor(joints, "VEC4", USHORT, target=34962), WEIGHTS_0=blob.accessor(weights, "VEC4", target=34962))
        prims.append(gl.Primitive(attributes=attrs, indices=blob.accessor(I.reshape(-1, 1), "SCALAR", 5125, target=34963), material=len(g.materials) - 1))
    g.meshes.append(gl.Mesh(name="Spider", primitives=prims))

    # nodes: the bones (local translation = from the parent; rest rotation none), then the mesh
    node_of = []
    for i, (name, parent, pos) in enumerate(bones):
        local = pos - (bones[parent][2] if parent >= 0 else 0)
        g.nodes.append(gl.Node(name=name, translation=local.tolist()))
        node_of.append(len(g.nodes) - 1)
    for i, (name, parent, pos) in enumerate(bones):
        if parent >= 0:
            g.nodes[node_of[parent]].children = (g.nodes[node_of[parent]].children or []) + [node_of[i]]
    ibm = np.array([np.linalg.inv(np.array([[1, 0, 0, p[0]], [0, 1, 0, p[1]], [0, 0, 1, p[2]], [0, 0, 0, 1]])).T.reshape(-1) for _, _, p in bones], np.float32)
    g.skins.append(gl.Skin(joints=node_of, skeleton=node_of[ROOT], inverseBindMatrices=blob.accessor(ibm, "MAT4")))
    g.nodes.append(gl.Node(name="Spider", mesh=0, skin=0))
    mesh_node = len(g.nodes) - 1
    g.nodes.append(gl.Node(name="Spider_Rig", children=[node_of[ROOT], mesh_node]))
    g.scenes[0].nodes = [len(g.nodes) - 1]

    # --- the clips ---
    def leg_rot(out, lift, swing, curl=0.0):
        """Upper-leg rotation: lift it (up from the ground, about the horizontal axis across the leg) and swing it
        forward or back (about Y). Lower leg: curl (folds toward the body)."""
        across = np.cross([0, 1, 0], out)  # horizontal, at right angles to the leg
        # positive lift raises the knee: check on the leg's own direction
        test = q_rotate(q_axis(across, 0.3), out)
        sign = 1.0 if test[1] > 0 else -1.0
        return q_mul(q_axis((0, 1, 0), swing), q_axis(across, sign * lift)), q_axis(across, -sign * curl)

    def make(name, seconds, body_fn, leg_fn):
        """body_fn(t) -> (height offset, pitch, roll, forward, abdomen bob); leg_fn(t, leg) -> (lift, swing, curl)."""
        tracks = []
        root_rest = np.zeros(3)

        def root_rot(t):
            _, pitch, roll, _, _ = body_fn(t)
            return q_mul(q_axis((0, 0, 1), roll), q_axis((1, 0, 0), pitch))

        def root_pos(t):
            h, _, _, fwd, _ = body_fn(t)
            return root_rest + np.array([0, h, fwd])

        def abd_rot(t):
            return q_axis((1, 0, 0), body_fn(t)[4])

        tracks.append((node_of[ROOT], "rotation", root_rot))
        tracks.append((node_of[ROOT], "translation", root_pos))
        tracks.append((node_of[ABD], "rotation", abd_rot))
        for li, (up, low, out, sx, k, hip, knee, foot) in enumerate(legs):
            def up_fn(t, li=li, out=out):
                lift, swing, curl = leg_fn(t, li)
                return leg_rot(out, lift, swing, curl)[0]

            def low_fn(t, li=li, out=out):
                lift, swing, curl = leg_fn(t, li)
                return leg_rot(out, lift, swing, curl)[1]
            tracks.append((node_of[up], "rotation", up_fn))
            tracks.append((node_of[low], "rotation", low_fn))
        times = np.arange(0.0, seconds + 1e-6, 1.0 / FPS, dtype=np.float32)
        anim = gl.Animation(name=name, channels=[], samplers=[])
        t_acc = blob.accessor(times.reshape(-1, 1), "SCALAR", minmax=True)
        for n, path, fn in tracks:
            vals = np.array([fn(float(t)) for t in times], dtype=np.float32)
            out_acc = blob.accessor(vals, "VEC4" if path == "rotation" else "VEC3")
            anim.samplers.append(gl.AnimationSampler(input=t_acc, output=out_acc, interpolation="LINEAR"))
            anim.channels.append(gl.AnimationChannel(sampler=len(anim.samplers) - 1, target=gl.AnimationChannelTarget(node=n, path=path)))
        g.animations.append(anim)

    group = [(l[4] % 2 == 0) == (l[3] > 0) for l in legs]  # the alternating gait: L1 R2 L3 R4 together, then the others

    def gait(period, stride, lift):
        def body(t):
            ph = 2 * math.pi * t / period
            return (0.015 * math.sin(2 * ph), 0.0, 0.0, 0.0, 0.05 * math.sin(2 * ph + 1))

        def leg(t, li):
            ph = 2 * math.pi * t / period + (0.0 if group[li] else math.pi)
            # forward while up (the first half), back along the ground (the second)
            swing = stride * math.cos(ph) * (1 if legs[li][3] > 0 else -1)
            return (lift * max(0.0, math.sin(ph)), swing, 0.0)
        return body, leg

    body, leg = gait(1.2, 0.05, 0.03)
    make("Idle", 2.4, lambda t: (0.01 * math.sin(2 * math.pi * t / 2.4), 0.0, 0.0, 0.0, 0.06 * math.sin(2 * math.pi * t / 1.2)),
         lambda t, li: (0.04 * max(0.0, math.sin(2 * math.pi * t / 2.4 + li)), 0.0, 0.0))
    body, leg = gait(0.8, 0.22, 0.28)
    make("Walking_D_Skeletons", 0.8, body, leg)
    body, leg = gait(0.45, 0.3, 0.35)
    make("Running_A", 0.45, body, leg)
    # Bite: rear up on the back legs, front legs high, then strike down and forward
    make("Bite", 0.9, lambda t: (keys(t, [(0, 0), (0.3, 0.12), (0.5, -0.02), (0.9, 0)]), keys(t, [(0, 0), (0.3, -0.5), (0.5, 0.25), (0.9, 0)]), 0.0,
                                 keys(t, [(0, 0), (0.3, -0.05), (0.5, 0.18), (0.9, 0)]), 0.0),
         lambda t, li: (keys(t, [(0, 0), (0.3, 0.9), (0.5, 0.2), (0.9, 0)]) if legs[li][4] == 0 else 0.0, 0.0, 0.0))
    make("Hit_A", 0.6, lambda t: (keys(t, [(0, 0), (0.1, 0.03), (0.6, 0)]), keys(t, [(0, 0), (0.1, -0.25), (0.6, 0)]), 0.0,
                                  keys(t, [(0, 0), (0.1, -0.08), (0.6, 0)]), keys(t, [(0, 0), (0.1, 0.3), (0.6, 0)])),
         lambda t, li: (keys(t, [(0, 0), (0.1, 0.25), (0.6, 0)]), 0.0, 0.0))
    # Death: over onto its back, the legs folding in
    make("Death_C_Skeletons", 1.4, lambda t: (keys(t, [(0, 0), (0.4, 0.25), (0.9, 0.74), (1.4, 0.7)]), 0.0, keys(t, [(0, 0), (0.4, 0.6), (0.9, 3.1), (1.4, 3.1)]),
                                              0.0, 0.0),
         lambda t, li: (keys(t, [(0, 0), (0.5, 0.8), (1.4, 1.0)]), 0.0, keys(t, [(0, 0), (0.6, 0.9), (1.4, 1.5)])))

    blob.finish()
    os.makedirs(OUT, exist_ok=True)
    g.save_binary(os.path.join(OUT, "Spider.glb"))
    print("Spider.glb:", [a.name for a in g.animations], len(bones), "bones")


# ------------------------------------------------------------------------------------------
# The scorpion (metres: about 1.7 long with its claws, its sting held about 1.1 up)
# ------------------------------------------------------------------------------------------
def assemble(g, blob, name, bones, parts, mats):
    """Meshes (each piece skinned wholly to one bone) and the rig's nodes; returns node index per bone."""
    prims = []
    for gname, pieces in parts.items():
        if not pieces:
            continue
        V, N, J, I = [], [], [], []
        base = 0
        for (v, n, i), b in pieces:
            V.append(v)
            N.append(n)
            J.append(np.full(len(v), b))
            I.append(i + base)
            base += len(v)
        V = np.concatenate(V).astype(np.float32)
        N = np.concatenate(N).astype(np.float32)
        joints = np.zeros((len(V), 4), np.uint16)
        joints[:, 0] = np.concatenate(J)
        weights = np.zeros((len(V), 4), np.float32)
        weights[:, 0] = 1.0
        I = np.concatenate(I).astype(np.uint32)
        color, rough = mats[gname]
        g.materials.append(gl.Material(name=gname, pbrMetallicRoughness=gl.PbrMetallicRoughness(baseColorFactor=color, metallicFactor=0.0, roughnessFactor=rough)))
        attrs = gl.Attributes(POSITION=blob.accessor(V, "VEC3", target=34962, minmax=True), NORMAL=blob.accessor(N, "VEC3", target=34962),
                              JOINTS_0=blob.accessor(joints, "VEC4", USHORT, target=34962), WEIGHTS_0=blob.accessor(weights, "VEC4", target=34962))
        prims.append(gl.Primitive(attributes=attrs, indices=blob.accessor(I.reshape(-1, 1), "SCALAR", 5125, target=34963), material=len(g.materials) - 1))
    g.meshes.append(gl.Mesh(name=name, primitives=prims))
    node_of = []
    for i, (bname, parent, pos) in enumerate(bones):
        local = pos - (bones[parent][2] if parent >= 0 else 0)
        g.nodes.append(gl.Node(name=bname, translation=local.tolist()))
        node_of.append(len(g.nodes) - 1)
    for i, (bname, parent, pos) in enumerate(bones):
        if parent >= 0:
            g.nodes[node_of[parent]].children = (g.nodes[node_of[parent]].children or []) + [node_of[i]]
    ibm = np.array([np.linalg.inv(np.array([[1, 0, 0, p[0]], [0, 1, 0, p[1]], [0, 0, 1, p[2]], [0, 0, 0, 1]])).T.reshape(-1) for _, _, p in bones], np.float32)
    g.skins.append(gl.Skin(joints=node_of, skeleton=node_of[0], inverseBindMatrices=blob.accessor(ibm, "MAT4")))
    g.nodes.append(gl.Node(name=name, mesh=len(g.meshes) - 1, skin=len(g.skins) - 1))
    mesh_node = len(g.nodes) - 1
    g.nodes.append(gl.Node(name=name + "_Rig", children=[node_of[0], mesh_node]))
    g.scenes[0].nodes = [len(g.nodes) - 1]
    return node_of


def segment(p0, p1, r, segs=12, rings=8):
    """An ellipsoid stretched from p0 to p1 (a tail or claw segment)."""
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    mid = (p0 + p1) / 2
    axis = p1 - p0
    length = np.linalg.norm(axis)
    v, n, i = ellipsoid((0, 0, 0), (r, r * 0.85, length * 0.6), segs, rings)
    # turn +Z onto the axis
    z = axis / length
    x = np.cross([0, 1, 0], z)
    if np.linalg.norm(x) < 1e-3:
        x = np.array([1.0, 0, 0])
    x /= np.linalg.norm(x)
    y = np.cross(z, x)
    m = np.stack([x, y, z], axis=1)
    return v @ m.T + mid, n @ m.T, i


def build_scorpion():
    g = gl.GLTF2(asset=gl.Asset(version="2.0", generator="Ember Realms creature builder"))
    g.scenes = [gl.Scene(nodes=[])]
    g.scene = 0
    blob = Blob(g)
    bones = []

    def bone(bname, parent, pos):
        bones.append((bname, parent, np.asarray(pos, float)))
        return len(bones) - 1

    ROOT = bone("root", -1, (0, 0, 0))
    BODY = bone("body", ROOT, (0, 0.3, 0.05))
    tail_pts = [(0, 0.3, -0.34), (0, 0.42, -0.58), (0, 0.66, -0.74), (0, 0.94, -0.7), (0, 1.13, -0.5), (0, 1.12, -0.22)]
    tail = []
    parent = BODY
    for k in range(5):
        parent = bone(f"tail{k}", parent, tail_pts[k])
        tail.append(parent)
    STING = bone("sting", tail[-1], tail_pts[5])
    claws = []  # (upper, lower, pincer, side)
    for sx in (1.0, -1.0):
        up = bone(f"arm{'l' if sx > 0 else 'r'}.upper", BODY, (sx * 0.12, 0.3, 0.26))
        low = bone(f"arm{'l' if sx > 0 else 'r'}.lower", up, (sx * 0.34, 0.32, 0.44))
        pin = bone(f"arm{'l' if sx > 0 else 'r'}.pincer", low, (sx * 0.27, 0.3, 0.72))
        claws.append((up, low, pin, sx))
    legs = []
    hip_z = [0.14, 0.04, -0.06, -0.16]
    fan = [0.55, 0.15, -0.25, -0.65]
    for side, sx in (("l", 1.0), ("r", -1.0)):
        for k in range(4):
            out = np.array([sx * math.cos(fan[k]), 0.0, math.sin(fan[k])])
            hip = np.array([sx * 0.16, 0.28, hip_z[k]])
            knee = hip + out * 0.25 + np.array([0, 0.16, 0])
            foot = hip + out * 0.58
            foot[1] = 0.0
            up = bone(f"leg{k}{side}.upper", BODY, hip)
            low = bone(f"leg{k}{side}.lower", up, knee)
            legs.append((up, low, out, sx, k, hip, knee, foot))

    parts = {"shell": [], "tail": [], "leg": [], "sting": [], "eye": []}
    parts["shell"].append((ellipsoid((0, 0.3, 0.02), (0.24, 0.1, 0.38)), BODY))
    parts["shell"].append((ellipsoid((0, 0.36, 0.0), (0.16, 0.05, 0.3), 10, 6), BODY))  # its ridged back
    for k in range(5):
        parts["tail"].append((segment(tail_pts[k], tail_pts[k + 1], 0.1 - 0.012 * k), tail[k]))
    parts["sting"].append((ellipsoid(tail_pts[5], (0.08, 0.08, 0.08), 10, 8), STING))
    parts["sting"].append((tube(tail_pts[5], np.array(tail_pts[5]) + np.array([0, -0.18, 0.12]), 0.045, 0.006, 6), STING))
    for up, low, pin, sx in claws:
        parts["leg"].append((tube((sx * 0.12, 0.3, 0.26), (sx * 0.34, 0.32, 0.44), 0.045, 0.04), up))
        parts["leg"].append((tube((sx * 0.34, 0.32, 0.44), (sx * 0.27, 0.3, 0.62), 0.045, 0.05), low))
        parts["shell"].append((segment((sx * 0.27, 0.3, 0.6), (sx * 0.24, 0.3, 0.86), 0.09), pin))  # the pincer's palm
        parts["shell"].append((tube((sx * 0.22, 0.3, 0.84), (sx * 0.18, 0.3, 0.98), 0.035, 0.008, 6), pin))  # its two fingers
        parts["shell"].append((tube((sx * 0.3, 0.3, 0.84), (sx * 0.26, 0.3, 0.97), 0.03, 0.008, 6), pin))
        parts["eye"].append((ellipsoid((sx * 0.05, 0.39, 0.3), (0.022, 0.022, 0.022), 8, 6), BODY))
    for up, low, out, sx, k, hip, knee, foot in legs:
        parts["leg"].append((tube(hip, knee, 0.028, 0.024), up))
        parts["leg"].append((tube(knee, foot, 0.024, 0.01), low))
    mats = {"shell": ([0.56, 0.37, 0.15, 1], 0.45), "tail": ([0.5, 0.32, 0.12, 1], 0.45), "leg": ([0.36, 0.23, 0.1, 1], 0.6),
            "sting": ([0.16, 0.06, 0.05, 1], 0.3), "eye": ([0.05, 0.04, 0.03, 1], 0.2)}
    node_of = assemble(g, blob, "Scorpion", bones, parts, mats)

    def leg_rot(out, lift, swing):
        across = np.cross([0, 1, 0], out)
        test = q_rotate(q_axis(across, 0.3), out)
        sign = 1.0 if test[1] > 0 else -1.0
        return q_mul(q_axis((0, 1, 0), swing), q_axis(across, sign * lift))

    group = [(l[4] % 2 == 0) == (l[3] > 0) for l in legs]

    def make(name, seconds, body_fn, leg_fn, tail_fn, claw_fn):
        """body_fn(t) -> (height, pitch, roll, forward); leg_fn(t, i) -> (lift, swing); tail_fn(t) -> bend per segment
        (radians, + = forward over its head); claw_fn(t) -> (reach, pinch)."""
        tracks = [(node_of[ROOT], "rotation", lambda t: q_mul(q_axis((0, 0, 1), body_fn(t)[2]), q_axis((1, 0, 0), body_fn(t)[1]))),
                  (node_of[ROOT], "translation", lambda t: np.array([0, body_fn(t)[0], body_fn(t)[3]]))]
        for k, b in enumerate(tail):
            tracks.append((node_of[b], "rotation", lambda t, k=k: q_axis((1, 0, 0), tail_fn(t) * (0.6 + 0.2 * k))))
        for up, low, pin, sx in claws:
            tracks.append((node_of[up], "rotation", lambda t, sx=sx: q_axis((0, 1, 0), -sx * claw_fn(t)[0])))
            tracks.append((node_of[low], "rotation", lambda t, sx=sx: q_axis((0, 1, 0), sx * claw_fn(t)[0] * 1.4)))
            tracks.append((node_of[pin], "rotation", lambda t, sx=sx: q_axis((0, 1, 0), sx * claw_fn(t)[1])))
        for li, (up, low, out, sx, k, hip, knee, foot) in enumerate(legs):
            tracks.append((node_of[up], "rotation", lambda t, li=li, out=out: leg_rot(out, *leg_fn(t, li))))
        times = np.arange(0.0, seconds + 1e-6, 1.0 / FPS, dtype=np.float32)
        anim = gl.Animation(name=name, channels=[], samplers=[])
        t_acc = blob.accessor(times.reshape(-1, 1), "SCALAR", minmax=True)
        for n, path, fn in tracks:
            vals = np.array([fn(float(t)) for t in times], dtype=np.float32)
            out_acc = blob.accessor(vals, "VEC4" if path == "rotation" else "VEC3")
            anim.samplers.append(gl.AnimationSampler(input=t_acc, output=out_acc, interpolation="LINEAR"))
            anim.channels.append(gl.AnimationChannel(sampler=len(anim.samplers) - 1, target=gl.AnimationChannelTarget(node=n, path=path)))
        g.animations.append(anim)

    def gait(period, stride, lift):
        def leg(t, li):
            ph = 2 * math.pi * t / period + (0.0 if group[li] else math.pi)
            return (lift * max(0.0, math.sin(ph)), stride * math.cos(ph) * (1 if legs[li][3] > 0 else -1))
        return leg

    still = lambda t, li: (0.0, 0.0)
    make("Idle", 2.4, lambda t: (0.008 * math.sin(2 * math.pi * t / 2.4), 0.0, 0.0, 0.0), still,
         lambda t: 0.06 * math.sin(2 * math.pi * t / 2.4), lambda t: (0.05 * math.sin(2 * math.pi * t / 1.2), 0.1 + 0.1 * math.sin(2 * math.pi * t / 0.8)))
    make("Walking_D_Skeletons", 0.8, lambda t: (0.01 * math.sin(4 * math.pi * t / 0.8), 0.0, 0.0, 0.0), gait(0.8, 0.2, 0.22),
         lambda t: 0.04 * math.sin(2 * math.pi * t / 0.8), lambda t: (0.1, 0.05))
    make("Running_A", 0.45, lambda t: (0.015 * math.sin(4 * math.pi * t / 0.45), 0.05, 0.0, 0.0), gait(0.45, 0.28, 0.3),
         lambda t: -0.08, lambda t: (0.2, 0.0))
    # Bite: the tail draws back, then strikes down over its head; the claws open wide
    make("Bite", 0.9, lambda t: (0.0, keys(t, [(0, 0), (0.35, -0.12), (0.5, 0.12), (0.9, 0)]), 0.0, keys(t, [(0, 0), (0.5, 0.1), (0.9, 0)])), still,
         lambda t: keys(t, [(0, 0), (0.35, -0.35), (0.52, 0.75), (0.9, 0)]), lambda t: (keys(t, [(0, 0), (0.35, 0.35), (0.6, 0.1), (0.9, 0)]), keys(t, [(0, 0.1), (0.35, 0.45), (0.5, 0.0), (0.9, 0.1)])))
    make("Hit_A", 0.6, lambda t: (keys(t, [(0, 0), (0.1, 0.03), (0.6, 0)]), keys(t, [(0, 0), (0.1, -0.2), (0.6, 0)]), 0.0, keys(t, [(0, 0), (0.1, -0.08), (0.6, 0)])),
         lambda t, li: (keys(t, [(0, 0), (0.1, 0.2), (0.6, 0)]), 0.0), lambda t: keys(t, [(0, 0), (0.1, -0.3), (0.6, 0)]), lambda t: (keys(t, [(0, 0), (0.1, -0.2), (0.6, 0)]), 0.3))
    # Death: it slumps flat, the tail falling slack behind it and the legs folding in
    make("Death_C_Skeletons", 1.4, lambda t: (keys(t, [(0, 0), (0.5, 0.05), (1.0, -0.12), (1.4, -0.14)]), keys(t, [(0, 0), (0.5, -0.2), (1.0, 0.05)]),
                                              keys(t, [(0, 0), (1.0, 0.25)]), 0.0),
         lambda t, li: (keys(t, [(0, 0), (0.6, 0.25), (1.4, 0.35)]), 0.0), lambda t: keys(t, [(0, 0), (0.5, 0.2), (1.2, -0.75)]),
         lambda t: (keys(t, [(0, 0), (1.2, -0.3)]), 0.4))

    blob.finish()
    os.makedirs(OUT, exist_ok=True)
    g.save_binary(os.path.join(OUT, "Scorpion.glb"))
    print("Scorpion.glb:", [a.name for a in g.animations], len(bones), "bones")


if __name__ == "__main__":
    which = sys.argv[1:] or ["wolf", "spider", "scorpion"]
    if "wolf" in which:
        build_wolf()
    if "spider" in which:
        build_spider()
    if "scorpion" in which:
        build_scorpion()
