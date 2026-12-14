#!/usr/bin/env python3
"""Convert a Meshy FBX (static, textured) into a game-ready .glb for the Ember engine.

    python3 meshy2glb.py model.fbx basecolor.png normal.png out.glb [--tex 1024] [--height 1.0]

- assimp turns the FBX into OBJ (positions, UVs, normals); this script builds the glTF itself.
- The model is scaled to the given height (metres), its feet put on y = 0 and centred on x/z,
  so in game code `scale` is simply the character's height.
- Textures are resized (Meshy ships 4K) and embedded: base colour as JPEG, normal map as PNG.
"""
import argparse, io, os, struct, subprocess, sys, tempfile

import numpy as np
from PIL import Image


def load_obj(path):
    v, vt, vn = [], [], []
    tris = []
    with open(path) as f:
        for line in f:
            if line.startswith("v "):
                v.append([float(x) for x in line.split()[1:4]])
            elif line.startswith("vt "):
                vt.append([float(x) for x in line.split()[1:3]])
            elif line.startswith("vn "):
                vn.append([float(x) for x in line.split()[1:4]])
            elif line.startswith("f "):
                c = [tuple(int(i) - 1 if i else -1 for i in p.split("/")) for p in line.split()[1:]]
                for k in range(1, len(c) - 1):
                    tris.append((c[0], c[k], c[k + 1]))
    v, vt, vn = np.array(v, np.float32), np.array(vt, np.float32), np.array(vn, np.float32)
    corners = np.array([corner for tri in tris for corner in tri], np.int64)  # (n*3, 3): v/vt/vn
    keys, inverse = np.unique(corners, axis=0, return_inverse=True)
    pos = v[keys[:, 0]]
    uv = vt[keys[:, 1]] if len(vt) else np.zeros((len(keys), 2), np.float32)
    nrm = vn[keys[:, 2]] if len(vn) else None
    return pos, uv, nrm, inverse.reshape(-1).astype(np.uint32)


def image_bytes(path, size, fmt):
    im = Image.open(path).convert("RGB")
    if max(im.size) > size:
        im = im.resize((size, size), Image.LANCZOS)
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=90) if fmt == "jpeg" else im.save(buf, "PNG")
    return buf.getvalue()


def pad4(b, fill=b"\0"):
    return b + fill * ((4 - len(b) % 4) % 4)


def write_glb(out, name, pos, uv, nrm, idx, color_img, normal_img):
    import json
    blobs, views, accessors = [], [], []

    def add_view(data, target=None):
        off = sum(len(b) for b in blobs)
        blobs.append(pad4(data))
        view = {"buffer": 0, "byteOffset": off, "byteLength": len(data)}
        if target: view["target"] = target
        views.append(view)
        return len(views) - 1

    def add_acc(arr, typ, ctype, target, minmax=False):
        a = {"bufferView": add_view(arr.tobytes(), target), "componentType": ctype, "count": int(arr.shape[0]), "type": typ}
        if minmax:
            a["min"], a["max"] = arr.min(0).tolist(), arr.max(0).tolist()
        accessors.append(a)
        return len(accessors) - 1

    attrs = {"POSITION": add_acc(pos, "VEC3", 5126, 34962, True), "TEXCOORD_0": add_acc(uv, "VEC2", 5126, 34962)}
    if nrm is not None: attrs["NORMAL"] = add_acc(nrm, "VEC3", 5126, 34962)
    ind = add_acc(idx, "SCALAR", 5125, 34963)
    images = [{"bufferView": add_view(color_img), "mimeType": "image/jpeg"}]
    mat = {"name": name, "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 0.8}}
    if normal_img:
        images.append({"bufferView": add_view(normal_img), "mimeType": "image/png"})
        mat["normalTexture"] = {"index": 1}
    gltf = {
        "asset": {"version": "2.0", "generator": "meshy2glb (Ember)"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [{"attributes": attrs, "indices": ind, "material": 0}]}],
        "materials": [mat],
        "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 33071, "wrapT": 33071}],
        "images": images, "textures": [{"source": i, "sampler": 0} for i in range(len(images))],
        "accessors": accessors, "bufferViews": views,
    }
    binary = b"".join(blobs)
    gltf["buffers"] = [{"byteLength": len(binary)}]
    js = pad4(json.dumps(gltf, separators=(",", ":")).encode(), b" ")
    total = 12 + 8 + len(js) + 8 + len(binary)
    with open(out, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, total))
        f.write(struct.pack("<II", len(js), 0x4E4F534A)); f.write(js)
        f.write(struct.pack("<II", len(binary), 0x004E4942)); f.write(binary)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("fbx"); ap.add_argument("color"); ap.add_argument("normal"); ap.add_argument("out")
    ap.add_argument("--tex", type=int, default=1024)
    ap.add_argument("--height", type=float, default=1.0)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        obj = os.path.join(tmp, "m.obj")
        subprocess.run(["assimp", "export", a.fbx, obj, "-ptv", "-jiv"], check=True, stdout=subprocess.DEVNULL)
        pos, uv, nrm, idx = load_obj(obj)
    lo, hi = pos.min(0), pos.max(0)
    s = a.height / (hi[1] - lo[1])
    pos = ((pos - np.array([(lo[0] + hi[0]) / 2, lo[1], (lo[2] + hi[2]) / 2], np.float32)) * s).astype(np.float32)
    if nrm is not None:
        nrm = nrm / np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-8)
        nrm = nrm.astype(np.float32)
    uv = uv.copy(); uv[:, 1] = 1.0 - uv[:, 1]  # OBJ (0,0) bottom-left -> glTF top-left
    name = os.path.splitext(os.path.basename(a.out))[0]
    normal_img = image_bytes(a.normal, a.tex, "png") if a.normal and a.normal != "-" else None
    write_glb(a.out, name, pos, uv.astype(np.float32), nrm, idx, image_bytes(a.color, a.tex, "jpeg"), normal_img)
    ext = pos.max(0) - pos.min(0)
    print(f"{a.out}: {len(pos)} verts, {len(idx)//3} tris, size {ext[0]:.2f} x {ext[1]:.2f} x {ext[2]:.2f} m, "
          f"{os.path.getsize(a.out)/1e6:.1f} MB")


if __name__ == "__main__":
    main()
