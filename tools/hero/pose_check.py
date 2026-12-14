"""Poses a hero .glb with one of its animations (CPU skinning) and renders it, to check rigging without the game.

python3 pose_check.py hero.glb out.png "Idle@0.5,Walking_A@0.3,..." [show=Hair_Short,Beard_Full_beard] [yaw]
"""

import io
import math
import os
import sys

import numpy as np
import pygltflib as gl
from PIL import Image


def qmat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def slerp(a, b, t):
    a, b = np.array(a), np.array(b)
    d = np.dot(a, b)
    if d < 0:
        b, d = -b, -d
    if d > 0.9995:
        r = a + (b - a) * t
        return r / np.linalg.norm(r)
    th = math.acos(d)
    return (math.sin((1 - t) * th) * a + math.sin(t * th) * b) / math.sin(th)


class Scene:
    def __init__(self, path):
        self.g = gl.GLTF2().load(path)
        self.blob = self.g.binary_blob()
        self.parent = {}
        for i, n in enumerate(self.g.nodes):
            for c in n.children or []:
                self.parent[c] = i
        self.images = {}

    def acc(self, i):
        a = self.g.accessors[i]
        bv = self.g.bufferViews[a.bufferView]
        comps = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a.type]
        dt = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[a.componentType]
        off = (bv.byteOffset or 0) + (a.byteOffset or 0)
        return np.frombuffer(self.blob, dtype=dt, count=a.count * comps, offset=off).reshape(a.count, comps).astype(np.float64)

    def texture(self, ti):
        if ti not in self.images:
            im = self.g.images[self.g.textures[ti].source]
            bv = self.g.bufferViews[im.bufferView]
            data = bytes(self.blob[(bv.byteOffset or 0):(bv.byteOffset or 0) + bv.byteLength])
            self.images[ti] = np.asarray(Image.open(io.BytesIO(data)).convert("RGB"), dtype=np.float64) / 255.0
        return self.images[ti]

    def local(self, i, pose):
        n = self.g.nodes[i]
        t, r, s = pose.get(i, (None, None, None))
        t = np.array(t if t is not None else (n.translation or [0, 0, 0]))
        r = np.array(r if r is not None else (n.rotation or [0, 0, 0, 1]))
        s = np.array(s if s is not None else (n.scale or [1, 1, 1]))
        m = np.eye(4)
        m[:3, :3] = qmat(r) * s
        m[:3, 3] = t
        return m

    def world(self, i, pose, cache):
        if i in cache:
            return cache[i]
        m = self.local(i, pose)
        p = self.parent.get(i)
        if p is not None:
            m = self.world(p, pose, cache) @ m
        cache[i] = m
        return m

    def sample(self, name, t):
        pose = {}
        for a in self.g.animations:
            if a.name != name:
                continue
            for ch in a.channels:
                s = a.samplers[ch.sampler]
                times = self.acc(s.input).ravel()
                vals = self.acc(s.output)
                tt = min(t * times[-1], times[-1])
                k = np.searchsorted(times, tt)
                k1 = min(k, len(times) - 1)
                k0 = max(k1 - 1, 0)
                f = 0.0 if k1 == k0 else (tt - times[k0]) / (times[k1] - times[k0])
                f = min(max(f, 0.0), 1.0)
                cur = list(pose.get(ch.target.node, (None, None, None)))
                if ch.target.path == "rotation":
                    cur[1] = slerp(vals[k0], vals[k1], f)
                elif ch.target.path == "translation":
                    cur[0] = vals[k0] * (1 - f) + vals[k1] * f
                else:
                    cur[2] = vals[k0] * (1 - f) + vals[k1] * f
                pose[ch.target.node] = tuple(cur)
        return pose

    def triangles(self, pose, show):
        cache = {}
        tris, cols = [], []
        for i, n in enumerate(self.g.nodes):
            if n.mesh is None:
                continue
            nm = n.name or ""
            if (nm.startswith("Hair_") or nm.startswith("Beard_")) and nm not in show:
                continue
            if nm.startswith(("1H_", "2H_", "Badge", "Rectangle", "Spike", "Round_Shield", "Barbarian_Round", "Mug", "Spellbook", "Knife", "Throwable")) and nm not in show:
                continue
            for pr in self.g.meshes[n.mesh].primitives:
                P = self.acc(pr.attributes.POSITION)
                I = self.acc(pr.indices).astype(int).reshape(-1, 3)
                if n.skin is not None:
                    sk = self.g.skins[n.skin]
                    ibm = self.acc(sk.inverseBindMatrices).reshape(-1, 4, 4).transpose(0, 2, 1)
                    mats = np.array([self.world(j, pose, cache) @ ibm[k] for k, j in enumerate(sk.joints)])
                    Jn = self.acc(pr.attributes.JOINTS_0).astype(int)
                    Wn = self.acc(pr.attributes.WEIGHTS_0)
                    Ph = np.c_[P, np.ones(len(P))]
                    out = np.zeros((len(P), 3))
                    for c in range(4):
                        out += Wn[:, c:c + 1] * np.einsum("nij,nj->ni", mats[Jn[:, c]], Ph)[:, :3]
                    P = out
                else:
                    M = self.world(i, pose, cache)
                    P = (M @ np.c_[P, np.ones(len(P))].T).T[:, :3]
                mat = self.g.materials[pr.material]
                pbr = mat.pbrMetallicRoughness
                if pbr.baseColorTexture is not None and pr.attributes.TEXCOORD_0 is not None:
                    img = self.texture(pbr.baseColorTexture.index)
                    uv = self.acc(pr.attributes.TEXCOORD_0)
                    h, w, _ = img.shape
                    c = img[np.clip((uv[:, 1] * h).astype(int), 0, h - 1), np.clip((uv[:, 0] * w).astype(int), 0, w - 1)]
                    fc = c[I].mean(axis=1)
                else:
                    fc = np.tile(np.array(pbr.baseColorFactor[:3]), (len(I), 1))
                tris.append(P[I])
                cols.append(fc)
        return np.concatenate(tris), np.concatenate(cols)


def render(tris, cols, yaw, size=420, focus=None, span=2.3):
    a = math.radians(yaw)
    R = np.array([[math.cos(a), 0, math.sin(a)], [0, 1, 0], [-math.sin(a), 0, math.cos(a)]])
    T = tris @ R.T
    cy, cx0 = 0.95, 0.0
    if focus is not None:
        f = R @ focus
        cx0, cy = f[0], f[1]
    sx = ((T[..., 0] - cx0) / span + 0.5) * size
    sy = (0.5 - (T[..., 1] - cy) / span) * size
    sz = T[..., 2]
    n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0])
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
    L = np.array([-0.35, 0.55, 0.75])
    L /= np.linalg.norm(L)
    shade = np.clip(n @ L, 0, 1) * 0.7 + 0.3
    img = np.full((size, size, 3), 0.93)
    zb = np.full((size, size), -1e9)
    for f in np.argsort(sz.mean(axis=1)):
        xs, ys = sx[f], sy[f]
        x0, x1 = int(max(0, xs.min())), int(min(size - 1, xs.max()) + 1)
        y0, y1 = int(max(0, ys.min())), int(min(size - 1, ys.max()) + 1)
        if x1 <= x0 or y1 <= y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
        (ax, bx, cx), (ay, by, cyy) = xs, ys
        den = (by - cyy) * (ax - cx) + (cx - bx) * (ay - cyy)
        if abs(den) < 1e-12:
            continue
        w0 = ((by - cyy) * (gx - cx) + (cx - bx) * (gy - cyy)) / den
        w1 = ((cyy - ay) * (gx - cx) + (ax - cx) * (gy - cyy)) / den
        w2 = 1 - w0 - w1
        ins = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        z = w0 * sz[f, 0] + w1 * sz[f, 1] + w2 * sz[f, 2]
        sub = zb[y0:y1, x0:x1]
        up = ins & (z > sub)
        sub[up] = z[up]
        img[y0:y1, x0:x1][up] = cols[f] * shade[f]
    return Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))


if __name__ == "__main__":
    sc = Scene(sys.argv[1])
    clips = sys.argv[3].split(",")
    show = set(sys.argv[4].split(",")) if len(sys.argv) > 4 and sys.argv[4] else set()
    yaw = float(sys.argv[5]) if len(sys.argv) > 5 else 0.0
    tiles = []
    for c in clips:
        name, _, t = c.partition("@")
        pose = sc.sample(name, float(t or 0)) if name != "bind" else {}
        tris, cols = sc.triangles(pose, show)
        if name == "bind":  # (the bind pose: skinning matrices from the bind, i.e. no deformation)
            pass
        foc = os.environ.get("FOCUS")
        if foc:
            ix = [i for i, n in enumerate(sc.g.nodes) if n.name == foc][0]
            tiles.append(render(tris, cols, yaw, focus=sc.world(ix, pose, {})[:3, 3], span=float(os.environ.get("SPAN", "0.45"))))
        else:
            tiles.append(render(tris, cols, yaw))
    out = Image.new("RGB", (420 * len(tiles), 420))
    for k, t in enumerate(tiles):
        out.paste(t, (420 * k, 0))
    out.save(sys.argv[2])
