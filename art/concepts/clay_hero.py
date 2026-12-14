"""Ember Realms - blank-slate hero, rendered as a clay figure.

The figure is "sculpted" from smoothly blended shapes (a signed distance field, like pressing lumps of clay
together), then ray-marched and lit like a studio photo of a plasticine model: soft warm key light, cool
fill, rim light, light glowing through thin parts, soft shadows, a matte waxy sheen, and small lumps and
thumbprints in the surface.

Writes front / back / left / right views (orthographic, plain background: for image-to-3D) and a sheet.
Run: python3 clay_hero.py [size]      (numpy, Pillow)
"""

import math
import os
import sys
import time

import numpy as np
from PIL import Image, ImageDraw, ImageFont

OUT = os.path.dirname(os.path.abspath(__file__))
F = np.float32

# ------------------------------------------------------------------------------------------
# Shapes (p: (N, 3) points; everything returns (N,) distances)
# ------------------------------------------------------------------------------------------


def v(x, y, z):
    return np.array([x, y, z], dtype=F)


def length(a):
    return np.sqrt(np.sum(a * a, axis=-1))


def sphere(p, c, r):
    return length(p - c) - r


def ellipsoid(p, c, r):
    q = (p - c) / r
    k0 = length(q)
    k1 = length(q / r)
    return k0 * (k0 - 1.0) / np.maximum(k1, 1e-6)


def round_cone(p, a, b, r1, r2):
    """A tapered capsule from a (radius r1) to b (radius r2)."""
    ba = b - a
    l2 = float(np.dot(ba, ba))
    rr = r1 - r2
    a2 = l2 - rr * rr
    il2 = 1.0 / l2
    pa = p - a
    y = pa @ ba
    z = y - l2
    w = pa * l2 - y[:, None] * ba
    x2 = np.sum(w * w, axis=-1)
    y2 = y * y * l2
    z2 = z * z * l2
    k = math.copysign(1.0, rr) * rr * rr * x2
    d_end = np.sqrt(x2 + z2) * il2 - r2
    d_start = np.sqrt(x2 + y2) * il2 - r1
    d_mid = (np.sqrt(np.maximum(x2 * a2 * il2, 0.0)) + y * rr) * il2 - r1
    return np.where(np.sign(z) * a2 * z2 > k, d_end, np.where(np.sign(y) * a2 * y2 < k, d_start, d_mid))


def smin(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0.0, 1.0)
    return b + (a - b) * h - k * h * (1.0 - h)


def smax(a, b, k):
    return -smin(-a, -b, k)


def mirror_x(p):
    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    return q


# ------------------------------------------------------------------------------------------
# The figure: about 2 units tall, facing +z, y up, feet on y = 0. Chunky, big-headed, friendly.
# ------------------------------------------------------------------------------------------

SHOULDER, ELBOW, WRIST = v(0.31, 1.02, 0.0), v(0.50, 0.80, 0.035), v(0.625, 0.615, 0.06)


def hand_frame():
    u = WRIST - ELBOW
    u /= np.linalg.norm(u)                       # down the arm
    s = v(-1.0, 0.25, 0.0)
    s -= u * np.dot(s, u)
    s /= np.linalg.norm(s)                       # towards the body (the palm side)
    f = np.cross(u, s)
    if f[2] < 0:
        f = -f                                   # towards the front
    return u, s, f


HU, HS, HF = hand_frame()
PALM = WRIST + HU * 0.075 + HS * 0.005


def hand(p):
    d = ellipsoid(p, PALM, v(0.078, 0.1, 0.095))
    for i, o in enumerate((-0.045, -0.015, 0.015, 0.045)):           # four stubby fingers, slightly curled in
        n = (0.06, 0.072, 0.068, 0.052)[i]
        base = PALM + HU * 0.05 + HF * o
        tip = PALM + HU * (0.05 + n) + HF * o * 1.08 + HS * 0.03
        d = smin(d, round_cone(p, base, tip, 0.031, 0.027), 0.02)
    thumb0 = PALM + HF * 0.05 + HS * 0.02 - HU * 0.01
    thumb1 = PALM + HF * 0.11 + HS * 0.045 + HU * 0.04
    d = smin(d, round_cone(p, thumb0, thumb1, 0.032, 0.027), 0.025)
    d = smin(d, sphere(p, WRIST, 0.062), 0.03)                        # wrist
    return d


def arm(p):
    d = round_cone(p, SHOULDER, ELBOW, 0.108, 0.092)
    d = smin(d, ellipsoid(p, (SHOULDER + ELBOW) * 0.5 + v(0.0, 0.0, 0.035), v(0.07, 0.085, 0.06)), 0.04)  # a soft bicep
    d = smin(d, round_cone(p, ELBOW, WRIST, 0.092, 0.072), 0.03)
    d = smin(d, sphere(p, ELBOW + v(0.01, 0.0, -0.035), 0.06), 0.03)  # elbow
    return smin(d, hand(p), 0.03)


def leg(p):
    hip, knee, ankle = v(0.13, 0.58, 0.0), v(0.14, 0.31, 0.02), v(0.145, 0.10, 0.0)
    d = round_cone(p, hip, knee, 0.118, 0.092)
    d = smin(d, sphere(p, knee + v(0.0, 0.0, 0.055), 0.052), 0.03)   # knee cap
    d = smin(d, round_cone(p, knee, ankle, 0.09, 0.064), 0.03)
    d = smin(d, ellipsoid(p, v(0.145, 0.22, -0.035), v(0.075, 0.08, 0.065)), 0.04)  # calf
    foot = smax(ellipsoid(p, v(0.15, 0.05, 0.07), v(0.088, 0.058, 0.155)), -p[:, 1] + 0.004, 0.01)  # flat sole
    toes = None
    for i, (dx, dz, r) in enumerate(((-0.055, 0.205, 0.031), (-0.022, 0.212, 0.025), (0.008, 0.207, 0.023), (0.036, 0.197, 0.021), (0.06, 0.183, 0.019))):
        t = sphere(p, v(0.15 + dx, 0.034, dz), r)
        toes = t if toes is None else np.minimum(toes, t)
    foot = smin(foot, toes, 0.015)
    d = smin(d, foot, 0.04)
    return d


def torso(p):
    d = ellipsoid(p, v(0.0, 0.96, 0.0), v(0.30, 0.21, 0.215))                    # chest
    d = smin(d, ellipsoid(p, v(0.0, 0.79, 0.045), v(0.29, 0.23, 0.245)), 0.08)   # round belly
    d = smin(d, ellipsoid(p, v(0.0, 0.62, -0.005), v(0.275, 0.15, 0.205)), 0.08) # hips
    q = mirror_x(p)
    d = smin(d, sphere(q, v(0.265, 1.035, 0.0), 0.112), 0.07)                   # shoulders
    d = smin(d, ellipsoid(q, v(0.11, 0.985, 0.165), v(0.105, 0.075, 0.06)), 0.05)  # chest
    d = smin(d, ellipsoid(q, v(0.105, 0.6, -0.125), v(0.13, 0.115, 0.1)), 0.06)    # seat
    d = smin(d, round_cone(p, v(0.0, 1.10, -0.01), v(0.0, 1.24, 0.0), 0.115, 0.105), 0.06)  # neck
    d = smax(d, -sphere(p, v(0.0, 0.775, 0.3), 0.017), 0.01)                     # belly button
    return d


EYE_C = v(0.135, 1.555, 0.305)


def head(p):
    d = ellipsoid(p, v(0.0, 1.57, 0.0), v(0.40, 0.405, 0.37))                   # skull
    d = smin(d, ellipsoid(p, v(0.0, 1.43, 0.065), v(0.335, 0.245, 0.31)), 0.09)  # cheeks and jaw
    d = smin(d, ellipsoid(p, v(0.0, 1.335, 0.215), v(0.105, 0.07, 0.08)), 0.05)  # chin
    d = smin(d, ellipsoid(p, v(0.0, 1.475, 0.39), v(0.062, 0.055, 0.062)), 0.03) # nose
    q = mirror_x(p)
    d = smin(d, ellipsoid(q, v(0.175, 1.445, 0.27), v(0.08, 0.065, 0.06)), 0.05)  # cheeks, a little puffed (a smile pushes them up)
    # ears: a flattened lump with a hollow pressed in
    ear = ellipsoid(q, v(0.395, 1.52, -0.02), v(0.055, 0.105, 0.072))
    ear = smax(ear, -ellipsoid(q, v(0.435, 1.52, -0.005), v(0.03, 0.068, 0.042)), 0.012)
    d = smin(d, ear, 0.03)
    # sockets for the eyes, upper lids over them
    d = smax(d, -sphere(q, EYE_C + v(0.0, 0.0, 0.01), 0.074), 0.02)
    lid = smax(sphere(q, EYE_C, 0.081), -(q[:, 1] - (EYE_C[1] + 0.058)), 0.012)  # (lids high: wide-awake, friendly)
    d = smin(d, lid, 0.012)
    # the mouth: a little smile pressed in with a tool
    mouth = round_cone(p, v(-0.1, 1.412, 0.36), v(-0.042, 1.382, 0.383), 0.012, 0.015)
    mouth = np.minimum(mouth, round_cone(p, v(-0.042, 1.382, 0.383), v(0.042, 1.382, 0.383), 0.015, 0.015))
    mouth = np.minimum(mouth, round_cone(p, v(0.042, 1.382, 0.383), v(0.1, 1.412, 0.36), 0.015, 0.012))
    d = smax(d, -mouth, 0.012)
    return d


def brows(p):
    q = mirror_x(p)
    mid = v(0.14, 1.692, 0.33)
    return np.minimum(round_cone(q, v(0.068, 1.674, 0.343), mid, 0.019, 0.02),
                      round_cone(q, mid, v(0.208, 1.668, 0.3), 0.02, 0.015))  # (a gentle arch: calm, friendly)


def eyes(p):
    return sphere(mirror_x(p), EYE_C, 0.07)


def pupils(p):
    q = mirror_x(p)
    return sphere(q, EYE_C + v(-0.006, 0.004, 0.058), 0.03)


def body(p):
    q = mirror_x(p)
    d = torso(p)
    d = smin(d, arm(q), 0.06)
    d = smin(d, leg(q), 0.07)
    d = smin(d, head(p), 0.06)
    return d


def briefs(p, d_body):
    x, y = np.abs(p[:, 0]), p[:, 1]
    shell = d_body - 0.017
    d = np.maximum(shell, y - 0.695)                          # waist
    d = np.maximum(d, (0.468 + 1.75 * x * x) - y)              # leg openings, high on the hip
    d = np.maximum(d, x - 0.37)                                # (not the hands)
    return d


def waistband(p, d_body):
    x, y = np.abs(p[:, 0]), p[:, 1]
    d = np.maximum(d_body - 0.025, y - 0.695)
    d = np.maximum(d, 0.648 - y)
    return np.maximum(d, x - 0.37)


# Clay surface: small lumps everywhere, and thumbprints pressed in here and there.
_rng = np.random.default_rng(11)
_LUMP_K = (_rng.normal(size=(9, 3)) * 18.0).astype(F)
_LUMP_P = (_rng.uniform(0, 6.283, size=9)).astype(F)
_PRINTS = np.array([[0.18, 1.82, 0.22], [-0.3, 1.78, 0.12], [0.0, 0.84, 0.29], [-0.2, 0.98, 0.18], [0.36, 1.62, -0.05],
                    [0.08, 0.3, 0.1], [-0.15, 0.68, -0.2], [0.0, 1.75, -0.3], [0.52, 0.85, 0.0], [-0.12, 1.1, -0.22],
                    [0.2, 0.92, -0.2], [-0.32, 1.5, -0.15]], dtype=F)


def clay_detail(p):
    lumps = np.sin(p @ _LUMP_K.T + _LUMP_P).sum(axis=-1) * (0.0024 / 3.0)
    prints = np.zeros(len(p), dtype=F)
    for c in _PRINTS:
        r = length(p - c)
        mask = np.clip(1.0 - r / 0.06, 0.0, 1.0)
        prints += np.sin(r * 340.0) * mask * mask * 0.0013
    return lumps + prints


SKIN, CLOTH, BAND, EYEWHITE, PUPIL, BROW = range(6)


def scene(p, detail=True):
    db = body(p)
    d = np.minimum(db, briefs(p, db))
    d = np.minimum(d, waistband(p, db))
    d = np.minimum(d, eyes(p))
    d = np.minimum(d, pupils(p))
    d = smin(d, brows(p), 0.012)
    if detail:
        d = d + clay_detail(p)
    return d


def material(p):
    db = body(p)
    parts = np.stack([db, briefs(p, db), waistband(p, db), eyes(p), pupils(p), brows(p) + 0.004])
    m = np.argmin(parts, axis=0)
    m[(m == SKIN) & (parts[BROW] < db + 0.002)] = BROW
    return m


ALBEDO = np.array([
    [0.86, 0.62, 0.50],   # skin
    [0.30, 0.46, 0.68],   # briefs
    [0.22, 0.33, 0.52],   # waistband
    [0.96, 0.95, 0.91],   # eye whites
    [0.05, 0.045, 0.045], # pupils
    [0.50, 0.30, 0.22],   # brows
], dtype=F)

# ------------------------------------------------------------------------------------------
# Rendering
# ------------------------------------------------------------------------------------------

BG_TOP, BG_BOTTOM = np.array([0.94, 0.925, 0.90], F), np.array([0.90, 0.885, 0.86], F)


def normals(p):
    e = 0.0015
    n = np.stack([scene(p + v(e, 0, 0)) - scene(p - v(e, 0, 0)),
                  scene(p + v(0, e, 0)) - scene(p - v(0, e, 0)),
                  scene(p + v(0, 0, e)) - scene(p - v(0, 0, e))], axis=-1)
    return n / np.maximum(length(n)[:, None], 1e-6)


def march(ro, rd, t0, t1, steps=160, eps=0.0008):
    t = t0.copy()
    hit = np.zeros(len(ro), bool)
    alive = np.ones(len(ro), bool)
    for _ in range(steps):
        idx = np.nonzero(alive)[0]
        if len(idx) == 0:
            break
        d = scene(ro[idx] + rd[idx] * t[idx, None])
        t[idx] += d * 0.9
        done = d < eps
        hit[idx[done]] = True
        far = t[idx] > t1[idx]
        alive[idx[done | far]] = False
    return t, hit


def soft_shadow(p, l, k=10.0, steps=40):
    res = np.ones(len(p), F)
    t = np.full(len(p), 0.02, F)
    for _ in range(steps):
        h = scene(p + l * t[:, None], detail=False)
        res = np.minimum(res, np.clip(k * h / t, 0.0, 1.0))
        t += np.clip(h, 0.01, 0.12)
    return np.clip(res, 0.0, 1.0)


def ambient_occlusion(p, n):
    occ = np.zeros(len(p), F)
    w = 1.0
    for i in range(1, 6):
        h = 0.03 * i
        d = scene(p + n * h, detail=False)
        occ += (h - d) * w
        w *= 0.7
    return np.clip(1.0 - occ * 2.2, 0.0, 1.0)


def normalize(a):
    return a / np.linalg.norm(a)


def render(view, size):
    """Orthographic camera, looking at the figure from `view` (front, back, left, right)."""
    yaw = {"front": 0.0, "right": -90.0, "back": 180.0, "left": 90.0}[view]
    a = math.radians(yaw)
    fwd = v(-math.sin(a), 0.0, -math.cos(a))          # from the camera into the scene
    up = v(0.0, 1.0, 0.0)
    right = np.cross(fwd, up)
    span = 2.42                                        # world units across the image
    cy = 1.03
    xs = (np.arange(size, dtype=F) + 0.5) / size - 0.5
    gx, gy = np.meshgrid(xs, -xs)
    ro = (right[None, :] * (gx.reshape(-1, 1) * span) + up[None, :] * (gy.reshape(-1, 1) * span + cy) - fwd[None, :] * 3.0).astype(F)
    rd = np.broadcast_to(fwd, ro.shape).astype(F)
    n = len(ro)
    # only rays near the figure need marching
    world_y = ro[:, 1]
    lateral = ro @ right
    near = (np.abs(lateral) < 0.86) & (world_y > -0.03) & (world_y < 2.03)
    t0 = np.full(n, 2.1, F)
    t1 = np.full(n, 3.9, F)
    t = np.full(n, 1e9, F)
    hit = np.zeros(n, bool)
    idx = np.nonzero(near)[0]
    th, hh = march(ro[idx], rd[idx], t0[idx], t1[idx])
    t[idx], hit[idx] = th, hh

    # background, with the figure's shadow on the floor
    bgt = (gy.reshape(-1) + 0.5)[:, None]
    color = (BG_BOTTOM * (1 - bgt) + BG_TOP * bgt).astype(F)
    key = normalize(right * -0.42 + up * 0.8 - fwd * 0.95)  # (camera-relative: every view is lit the same way)
    fill = normalize(right * 0.8 + up * 0.25 - fwd * 0.4)
    rim = normalize(-right * 0.3 + up * 0.5 + fwd * 0.9)

    # a soft contact shadow on the floor, under the feet
    sx = gx.reshape(-1) * span
    sy = gy.reshape(-1) * span + cy
    blob = np.exp(-((sx / 0.42) ** 2) - (((sy - 0.0) / 0.035) ** 2))
    color *= (1.0 - 0.28 * blob)[:, None]

    hi = np.nonzero(hit)[0]
    p = ro[hi] + rd[hi] * t[hi, None]
    nrm = normals(p)
    mat = material(p)
    alb = ALBEDO[mat]
    ao = ambient_occlusion(p, nrm)
    shadow = soft_shadow(p + nrm * 0.004, key, k=5.0)
    skinlike = np.isin(mat, (SKIN, BROW)).astype(F)

    ndl = nrm @ key
    wrap = 0.35 + 0.15 * skinlike                       # light wraps round the soft clay
    diff = np.clip((ndl + wrap) / (1 + wrap), 0, 1) * (0.5 + 0.5 * shadow)
    # light glowing through thin parts and at the terminator (a warm, reddish edge)
    sss = np.clip(1.0 - np.abs(ndl), 0, 1) ** 3 * 0.35 * skinlike
    fill_d = np.clip(nrm @ fill, 0, 1)
    rim_d = np.clip(1.0 - (nrm @ -fwd), 0, 1) ** 3 * np.clip(nrm @ rim + 0.3, 0, 1)
    sky = 0.5 + 0.5 * nrm[:, 1]
    half = normalize_rows(key[None, :] - fwd[None, :])
    spec = np.clip(np.sum(nrm * half, axis=-1), 0, 1) ** 10 * 0.06 * shadow   # a broad, waxy sheen
    eye_spec = np.clip(np.sum(nrm * half, axis=-1), 0, 1) ** 120 * 1.4 * np.isin(mat, (EYEWHITE, PUPIL))

    warm, cool = np.array([1.0, 0.93, 0.82], F), np.array([0.62, 0.72, 0.9], F)
    lit = (alb * (diff[:, None] * warm * 1.05 + fill_d[:, None] * cool * 0.22 + sky[:, None] * np.array([0.42, 0.42, 0.45], F) * ao[:, None])
           + sss[:, None] * np.array([1.0, 0.42, 0.3], F) * alb
           + rim_d[:, None] * np.array([1.0, 0.92, 0.85], F) * 0.16
           + (spec + eye_spec)[:, None])
    lit *= (0.55 + 0.45 * ao)[:, None]
    color[hi] = lit
    img = np.clip(color.reshape(size, size, 3), 0, 1) ** (1 / 1.12)
    return Image.fromarray((img * 255 + 0.5).astype(np.uint8))


def normalize_rows(a):
    return a / np.linalg.norm(a, axis=-1, keepdims=True)


if __name__ == "__main__":
    size = int(sys.argv[1]) if len(sys.argv) > 1 else 1024
    views = sys.argv[2].split(",") if len(sys.argv) > 2 else ["front", "left", "back", "right"]
    for view in views:
        t0 = time.time()
        img = render(view, size * 2)                      # rendered big, then shrunk: smooth edges
        img = img.resize((size, size), Image.LANCZOS)
        img.save(os.path.join(OUT, f"clay_hero_{view}.png"))
        print(view, f"{time.time() - t0:.0f}s", flush=True)
    if len(views) == 4:
        tiles = [Image.open(os.path.join(OUT, f"clay_hero_{v_}.png")) for v_ in ("front", "right", "back", "left")]
        w = tiles[0].width
        sheet = Image.new("RGB", (w * 4, w + 70), (236, 232, 225))
        draw = ImageDraw.Draw(sheet)
        try:
            font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", int(w * 0.035))
        except OSError:
            font = ImageFont.load_default()
        for i, (tile, name) in enumerate(zip(tiles, ("FRONT", "RIGHT", "BACK", "LEFT"))):
            sheet.paste(tile, (i * w, 0))
            tw = draw.textlength(name, font=font)
            draw.text((i * w + (w - tw) / 2, w + 12), name, fill=(107, 98, 90), font=font)
        sheet.save(os.path.join(OUT, "clay_hero_sheet.png"))
