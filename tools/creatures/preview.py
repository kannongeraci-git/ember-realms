"""Preview a skinned glb's clips as pictures (python3 preview.py Model.glb out.png clip:t clip:t ...)."""
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pygltflib as gl
from mpl_toolkits.mplot3d.art3d import Poly3DCollection


def quat_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def main():
    path, out = sys.argv[1], sys.argv[2]
    shots = [a.split(":") for a in sys.argv[3:]]
    g = gl.GLTF2().load(path)
    raw = g.binary_blob()

    def read(i, dtype=np.float32):
        a = g.accessors[i]
        v = g.bufferViews[a.bufferView]
        n = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a.type]
        dt = {5126: np.float32, 5123: np.uint16, 5121: np.uint8, 5125: np.uint32}[a.componentType]
        stride = v.byteStride or np.dtype(dt).itemsize * n
        base = v.byteOffset + (a.byteOffset or 0)
        if stride == np.dtype(dt).itemsize * n:
            return np.frombuffer(raw, dtype=dt, count=a.count * n, offset=base).reshape(a.count, n).astype(np.float64)
        rows = [np.frombuffer(raw, dtype=dt, count=n, offset=base + k * stride) for k in range(a.count)]
        return np.array(rows, np.float64)

    parent = {}
    for i, n in enumerate(g.nodes):
        for c in n.children or []:
            parent[c] = i

    def local(i, over):
        n = g.nodes[i]
        t = np.array(over.get((i, "translation"), n.translation or [0, 0, 0]), float)
        r = np.array(over.get((i, "rotation"), n.rotation or [0, 0, 0, 1]), float)
        s = np.array(over.get((i, "scale"), n.scale or [1, 1, 1]), float)
        m = np.eye(4)
        m[:3, :3] = quat_mat(r) * s
        m[:3, 3] = t
        return m

    def world(i, over, cache):
        if i in cache:
            return cache[i]
        m = local(i, over)
        if i in parent:
            m = world(parent[i], over, cache) @ m
        cache[i] = m
        return m

    def sample(anim, t):
        over = {}
        for ch in anim.channels:
            s = anim.samplers[ch.sampler]
            times = read(s.input)[:, 0]
            vals = read(s.output)
            t2 = min(t, times[-1])
            k = np.searchsorted(times, t2)
            k = min(max(k, 1), len(times) - 1)
            f = (t2 - times[k - 1]) / max(times[k] - times[k - 1], 1e-6)
            v = vals[k - 1] * (1 - f) + vals[k] * f
            if ch.target.path == "rotation":
                v = v / np.linalg.norm(v)
            over[(ch.target.node, ch.target.path)] = v
        return over

    mesh_node = next(i for i, n in enumerate(g.nodes) if n.mesh is not None)
    skin = g.skins[g.nodes[mesh_node].skin]
    ibm = read(skin.inverseBindMatrices).reshape(-1, 4, 4).transpose(0, 2, 1)
    fig = plt.figure(figsize=(4 * len(shots), 4.2))
    for si, (clip, t) in enumerate(shots):
        anim = next(a for a in g.animations if a.name == clip)
        over = sample(anim, float(t))
        cache = {}
        joint_m = [world(j, over, cache) @ ibm[k] for k, j in enumerate(skin.joints)]
        ax = fig.add_subplot(1, len(shots), si + 1, projection="3d")
        allv = []
        for prim in g.meshes[g.nodes[mesh_node].mesh].primitives:
            P = read(prim.attributes.POSITION)
            J = read(prim.attributes.JOINTS_0).astype(int)
            W = read(prim.attributes.WEIGHTS_0)
            if W.max() > 1.5:
                W = W / 255.0
            I = read(prim.indices).astype(int).reshape(-1, 3) if prim.indices is not None else np.arange(len(P)).reshape(-1, 3)
            Ph = np.c_[P, np.ones(len(P))]
            V = np.zeros((len(P), 3))
            for c in range(4):
                M = np.array(joint_m)[J[:, c]]
                V += W[:, c:c + 1] * np.einsum("nij,nj->ni", M, Ph)[:, :3]
            col = g.materials[prim.material].pbrMetallicRoughness.baseColorFactor if prim.material is not None else [0.6, 0.6, 0.6, 1]
            if prim.material is not None and g.materials[prim.material].pbrMetallicRoughness.baseColorTexture is not None:
                col = [0.55, 0.55, 0.58, 1]
            tris = V[I][:, :, [2, 0, 1]]  # (z forward -> plot x)
            ax.add_collection3d(Poly3DCollection(tris, facecolor=np.clip(np.array(col[:3]) * 1.6 + 0.1, 0, 1), edgecolor=(0, 0, 0, 0.15), linewidths=0.2))
            allv.append(V)
        A = np.concatenate(allv)
        c = (A.max(0) + A.min(0)) / 2
        r = (A.max(0) - A.min(0)).max() / 2
        ax.set_xlim(c[2] - r, c[2] + r)
        ax.set_ylim(c[0] - r, c[0] + r)
        ax.set_zlim(c[1] - r * 0.3, c[1] + r * 1.7)
        ax.view_init(elev=15, azim=-60)
        ax.set_title(f"{clip} {t}s", fontsize=9)
        ax.set_axis_off()
    plt.tight_layout()
    plt.savefig(out, dpi=80)


main()
