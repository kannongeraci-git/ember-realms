#!/usr/bin/env python3
"""Author a 'Hang_Right_Arm' animation clip and add it to Gearpaw.glb (Meshy skeleton template).

    python3 author_hang.py in.glb out.glb

The pose is built from the rest pose by aiming bones in model space (model faces +Z, his right is -X):
right arm straight up overhead (gripping a ledge), left arm hanging loose, legs dangling with a slight bend.
A 2 s loop adds slow alternating leg kicks and a drifting left arm. The whole-body pendulum swing is done
in the game. Prints where the right hand ends up, relative to the model's feet (model units).
"""
import json, struct, sys
import numpy as np
from scipy.spatial.transform import Rotation as R

src, dst = sys.argv[1], sys.argv[2]
d = open(src, "rb").read()
n = struct.unpack("<I", d[12:16])[0]
j = json.loads(d[20:20 + n])
bl = struct.unpack("<I", d[20 + n:24 + n])[0]
binary = bytearray(d[28 + n:28 + n + bl])

nodes = j["nodes"]
names = [nd.get("name") for nd in nodes]
idx = {nm: i for i, nm in enumerate(names)}
parent = {}
for i, nd in enumerate(nodes):
    for c in nd.get("children", []):
        parent[c] = i
rest_t = {i: np.array(nd.get("translation", [0, 0, 0]), float) for i, nd in enumerate(nodes)}
rest_q = {i: np.array(nd.get("rotation", [0, 0, 0, 1]), float) for i, nd in enumerate(nodes)}
skin_joints = j["skins"][0]["joints"]


def world(local_q):
    """World rotation and position of every node, given local rotations (rest translations)."""
    W = {}

    def g(i):
        if i in W:
            return W[i]
        rot, pos = R.from_quat(local_q[i]), rest_t[i]
        if i in parent:
            prot, ppos = g(parent[i])
            W[i] = (prot * rot, ppos + prot.apply(pos))
        else:
            W[i] = (rot, pos.copy())
        return W[i]

    for i in range(len(nodes)):
        g(i)
    return W


def aim(q, bone, child, direction):
    """Rotate `bone` so the segment bone->child points along `direction` (model space)."""
    W = world(q)
    rot, pos = W[idx[bone]]
    cur = W[idx[child]][1] - pos
    tgt = np.array(direction, float)
    cur, tgt = cur / np.linalg.norm(cur), tgt / np.linalg.norm(tgt)
    axis = np.cross(cur, tgt)
    s = np.linalg.norm(axis)
    if s < 1e-8:
        return
    delta = R.from_rotvec(axis / s * np.arctan2(s, np.dot(cur, tgt)))
    prot = W[parent[idx[bone]]][0] if idx[bone] in parent else R.identity()
    q[idx[bone]] = (prot.inv() * delta * rot).as_quat()


def pose(kick, arm):
    """kick: -1..1 alternating leg swing; arm: -1..1 left-arm drift."""
    q = {i: rest_q[i].copy() for i in rest_q}
    reach = [-0.06, 1.0, 0.45]                    # right arm reaches up and forward, toward the ledge he faces
    aim(q, "RightArm", "RightForeArm", reach)
    aim(q, "RightForeArm", "RightHand", reach)
    aim(q, "RightHand", "RightHand_End", [-0.03, 0.25, 1.0])  # wrist bent: fingers hook over the lip
    aim(q, "neck", "Head", [0.0, 1.0, -0.12])                                     # looks up a little
    aim(q, "LeftArm", "LeftForeArm", [0.22 + 0.04 * arm, -1.0, 0.06 + 0.1 * arm])   # left arm hangs loose
    aim(q, "LeftForeArm", "LeftHand", [0.12, -1.0, 0.22 + 0.12 * arm])
    for side, sx, k in (("Left", 0.06, kick), ("Right", -0.06, -kick)):            # legs dangle and kick slowly
        aim(q, f"{side}UpLeg", f"{side}Leg", [sx, -1.0, 0.22 + 0.2 * k])
        aim(q, f"{side}Leg", f"{side}Foot", [sx * 0.5, -1.0, -0.38 + 0.14 * k])   # knees bent back
        aim(q, f"{side}Foot", f"{side}ToeBase", [sx * 0.3, -1.0, 0.35])           # toes point down
    return q


# Keys over a 2 s loop
times = np.array([0.0, 0.5, 1.0, 1.5, 2.0], np.float32)
phases = [(0.0, 0.0), (1.0, 0.6), (0.0, 1.0), (-1.0, 0.6), (0.0, 0.0)]
keys = [pose(k, a) for k, a in phases]

# Keep each joint's quaternions on one hemisphere so interpolation takes the short way.
for i in skin_joints:
    for k in range(1, len(keys)):
        if np.dot(keys[k][i], keys[k - 1][i]) < 0:
            keys[k][i] = -keys[k][i]

W0 = world(keys[0])
hand = W0[idx["RightHand_End"]][1]
grip = (W0[idx["RightHand"]][1] + hand) / 2
feet = min(W0[idx["LeftToeBase"]][1][1], W0[idx["RightToeBase"]][1][1])
print(f"grip point (model units): x={grip[0]:.3f} y={grip[1]:.3f} z={grip[2]:.3f}; lowest toe y={feet:.3f}")


def add(arr, typ, minmax=False):
    while len(binary) % 4:
        binary.append(0)
    raw = arr.astype(np.float32).tobytes()
    j["bufferViews"].append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(raw)})
    binary.extend(raw)
    a = {"bufferView": len(j["bufferViews"]) - 1, "componentType": 5126, "count": int(arr.shape[0]), "type": typ}
    if minmax:
        a["min"], a["max"] = [float(arr.min())], [float(arr.max())]
    j["accessors"].append(a)
    return len(j["accessors"]) - 1


anim = {"name": "Hang_Right_Arm", "samplers": [], "channels": []}
t_acc = add(times, "SCALAR", True)
for i in skin_joints:
    vals = np.array([keys[k][i] for k in range(len(keys))])
    anim["samplers"].append({"input": t_acc, "output": add(vals, "VEC4"), "interpolation": "LINEAR"})
    anim["channels"].append({"sampler": len(anim["samplers"]) - 1, "target": {"node": i, "path": "rotation"}})
hips = idx["Hips"]
anim["samplers"].append({"input": t_acc, "output": add(np.tile(rest_t[hips], (len(times), 1)), "VEC3"), "interpolation": "LINEAR"})
anim["channels"].append({"sampler": len(anim["samplers"]) - 1, "target": {"node": hips, "path": "translation"}})
j["animations"] = [a for a in j.get("animations", []) if a.get("name") != anim["name"]] + [anim]

j["buffers"] = [{"byteLength": len(binary)}]
js = json.dumps(j, separators=(",", ":")).encode()
js += b" " * ((4 - len(js) % 4) % 4)
while len(binary) % 4:
    binary.append(0)
with open(dst, "wb") as f:
    f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary)))
    f.write(struct.pack("<II", len(js), 0x4E4F534A)); f.write(js)
    f.write(struct.pack("<II", len(binary), 0x004E4942)); f.write(bytes(binary))
print("wrote", dst, "with clips:", ", ".join(a["name"] for a in j["animations"]))
