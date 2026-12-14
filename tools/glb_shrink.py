#!/usr/bin/env python3
"""Shrink the textures inside a .glb (Meshy ships 4K-8K PNGs) without touching mesh, skin or animations.

    python3 glb_shrink.py in.glb out.glb [--tex 1024]

Base colour becomes JPEG; normal / metallic-roughness maps stay PNG (they need exact values).
Also prints the skeleton and the animation clips it found.
"""
import argparse, io, json, struct
from PIL import Image

Image.MAX_IMAGE_PIXELS = None


def pad4(b, fill=b"\0"):
    return b + fill * ((4 - len(b) % 4) % 4)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src"); ap.add_argument("dst"); ap.add_argument("--tex", type=int, default=1024)
    a = ap.parse_args()
    data = open(a.src, "rb").read()
    jlen = struct.unpack("<I", data[12:16])[0]
    gltf = json.loads(data[20:20 + jlen])
    bin_start = 20 + jlen + 8
    binary = data[bin_start:bin_start + struct.unpack("<I", data[20 + jlen:24 + jlen])[0]]

    color_images = {t["source"] for m in gltf.get("materials", []) for key in ["baseColorTexture"]
                    for t in [gltf["textures"][m.get("pbrMetallicRoughness", {}).get(key, {}).get("index", -1)]]
                    if m.get("pbrMetallicRoughness", {}).get(key)}
    replace = {}
    for i, img in enumerate(gltf.get("images", [])):
        bv = gltf["bufferViews"][img["bufferView"]]
        raw = binary[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]]
        im = Image.open(io.BytesIO(raw))
        im = im.convert("RGB")
        if max(im.size) > a.tex:
            im = im.resize((a.tex, a.tex), Image.LANCZOS)
        out = io.BytesIO()
        if i in color_images:
            im.save(out, "JPEG", quality=90); img["mimeType"] = "image/jpeg"
        else:
            im.save(out, "PNG"); img["mimeType"] = "image/png"
        replace[img["bufferView"]] = out.getvalue()

    blobs, off = [], 0
    for vi, bv in enumerate(gltf["bufferViews"]):
        chunk = replace.get(vi, binary[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]])
        bv["byteOffset"], bv["byteLength"] = off, len(chunk)
        chunk = pad4(chunk); blobs.append(chunk); off += len(chunk)
    newbin = b"".join(blobs)
    gltf["buffers"] = [{"byteLength": len(newbin)}]
    js = pad4(json.dumps(gltf, separators=(",", ":")).encode(), b" ")
    with open(a.dst, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(newbin)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A)); f.write(js)
        f.write(struct.pack("<II", len(newbin), 0x004E4942)); f.write(newbin)

    print(f"{a.dst}: {len(open(a.dst, 'rb').read()) / 1e6:.1f} MB (was {len(data) / 1e6:.1f} MB)")
    for s in gltf.get("skins", []):
        print(f"  skeleton: {len(s['joints'])} bones")
    for an in gltf.get("animations", []):
        dur = max(gltf["accessors"][s["input"]].get("max", [0])[0] for s in an["samplers"])
        print(f"  clip {an.get('name')!r}: {dur:.2f} s")


if __name__ == "__main__":
    main()
