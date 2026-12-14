#!/usr/bin/env python3
"""Copy animation clips from one rigged .glb into another with the same skeleton (bones matched by name).

    python3 glb_merge_anims.py base.glb donor.glb out.glb [--only Clip1,Clip2]

Meshy exports only the clips added in that session, so this lets clips from earlier exports live in
one file. Clips already in base (same name) are kept as they are.
"""
import argparse, json, struct


def read(path):
    d = open(path, "rb").read()
    n = struct.unpack("<I", d[12:16])[0]
    j = json.loads(d[20:20 + n])
    bl = struct.unpack("<I", d[20 + n:24 + n])[0]
    return j, bytearray(d[28 + n:28 + n + bl])


def pad4(b, fill=b"\0"):
    return b + fill * ((4 - len(b) % 4) % 4)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base"); ap.add_argument("donor"); ap.add_argument("out"); ap.add_argument("--only", default="")
    a = ap.parse_args()
    base, bbin = read(a.base)
    donor, dbin = read(a.donor)
    only = set(filter(None, a.only.split(",")))
    by_name = {n.get("name"): i for i, n in enumerate(base["nodes"])}
    # Meshy's two skeleton templates have the same bones with different names (and the spine
    # numbered the other way round). Map Mixamo names to Meshy names and back.
    mix2meshy = {"Spine": "Spine02", "Spine1": "Spine01", "Spine2": "Spine", "Neck": "neck",
                 "HeadTop_End": "head_end", "LeftHandMiddle4": "LeftHand_End", "RightHandMiddle4": "RightHand_End",
                 "LeftToe_End": "LeftToe_end", "RightToe_End": "RightToe_end"}
    meshy2mix = {v: k for k, v in mix2meshy.items()}

    def resolve(name):
        if name in by_name: return name
        if name and name.startswith("mixamorig:"):
            short = name.split(":", 1)[1]
            cand = mix2meshy.get(short, short)
            if cand in by_name: return cand
        else:
            cand = "mixamorig:" + meshy2mix.get(name, name)
            if cand in by_name: return cand
        return None
    have = {an.get("name") for an in base.get("animations", [])}
    base.setdefault("animations", [])

    def copy_accessor(ai):
        acc = dict(donor["accessors"][ai])
        bv = donor["bufferViews"][acc["bufferView"]]
        start = bv.get("byteOffset", 0)
        chunk = bytes(dbin[start:start + bv["byteLength"]])
        while len(bbin) % 4: bbin.append(0)
        nbv = {"buffer": 0, "byteOffset": len(bbin), "byteLength": len(chunk)}
        if "byteStride" in bv: nbv["byteStride"] = bv["byteStride"]
        bbin.extend(chunk)
        base["bufferViews"].append(nbv)
        acc["bufferView"] = len(base["bufferViews"]) - 1
        base["accessors"].append(acc)
        return len(base["accessors"]) - 1

    for an in donor.get("animations", []):
        name = an.get("name")
        if name in have or (only and name not in only):
            continue
        new = {"name": name, "samplers": [], "channels": []}
        missing = 0
        for ch in an["channels"]:
            node_name = resolve(donor["nodes"][ch["target"]["node"]].get("name"))
            if node_name is None:
                missing += 1
                continue
            s = an["samplers"][ch["sampler"]]
            new["samplers"].append({"input": copy_accessor(s["input"]), "output": copy_accessor(s["output"]),
                                    "interpolation": s.get("interpolation", "LINEAR")})
            new["channels"].append({"sampler": len(new["samplers"]) - 1,
                                    "target": {"node": by_name[node_name], "path": ch["target"]["path"]}})
        base["animations"].append(new)
        print(f"  + {name} ({len(new['channels'])} channels{', %d bones not found' % missing if missing else ''})")

    base["buffers"] = [{"byteLength": len(bbin)}]
    js = pad4(json.dumps(base, separators=(",", ":")).encode(), b" ")
    binary = pad4(bytes(bbin))
    with open(a.out, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A)); f.write(js)
        f.write(struct.pack("<II", len(binary), 0x004E4942)); f.write(binary)
    print("clips:", ", ".join(an.get("name") for an in base["animations"]))


if __name__ == "__main__":
    main()
