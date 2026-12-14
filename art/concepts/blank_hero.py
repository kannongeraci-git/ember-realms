"""Concept turnaround for Ember Realms' blank-slate hero: a chunky clay figure, bald, in briefs, A-pose.

Writes clean views for image-to-3D (front, back, left, right: plain background, no text) and a labelled
sheet for looking at. Run: python3 blank_hero.py  (needs rsvg-convert)."""

import math
import os
import subprocess

OUT = os.path.dirname(os.path.abspath(__file__))
W = H = 1024
BG = "#ECE8E1"  # a plain, light background: easy for the generator to cut away

# Clay palette: warm skin, soft shadow; briefs in a muted blue.
SKIN_LIGHT, SKIN, SKIN_DARK, SKIN_LINE = "#F6CBA6", "#E6A985", "#C8835F", "#B06E4E"
CLOTH_LIGHT, CLOTH, CLOTH_DARK, CLOTH_LINE = "#7FA0C8", "#5E80AA", "#46658C", "#3B5677"
EYE = "#2B2320"

DEFS = f"""
<defs>
  <radialGradient id="skin" cx="0.38" cy="0.32" r="0.8">
    <stop offset="0" stop-color="{SKIN_LIGHT}"/><stop offset="0.6" stop-color="{SKIN}"/><stop offset="1" stop-color="{SKIN_DARK}"/>
  </radialGradient>
  <radialGradient id="skinBack" cx="0.62" cy="0.32" r="0.8">
    <stop offset="0" stop-color="{SKIN_LIGHT}"/><stop offset="0.6" stop-color="{SKIN}"/><stop offset="1" stop-color="{SKIN_DARK}"/>
  </radialGradient>
  <radialGradient id="cloth" cx="0.4" cy="0.3" r="0.85">
    <stop offset="0" stop-color="{CLOTH_LIGHT}"/><stop offset="0.6" stop-color="{CLOTH}"/><stop offset="1" stop-color="{CLOTH_DARK}"/>
  </radialGradient>
  <radialGradient id="shadow" cx="0.5" cy="0.5" r="0.5">
    <stop offset="0" stop-color="#000" stop-opacity="0.22"/><stop offset="1" stop-color="#000" stop-opacity="0"/>
  </radialGradient>
  <!-- a faint lumpy surface, like modelling clay -->
  <filter id="clay" x="-5%" y="-5%" width="110%" height="110%">
    <feTurbulence type="fractalNoise" baseFrequency="0.035" numOctaves="2" seed="7" result="n"/>
    <feDisplacementMap in="SourceGraphic" in2="n" scale="5" xChannelSelector="R" yChannelSelector="G" result="d"/>
    <feTurbulence type="fractalNoise" baseFrequency="0.9" numOctaves="1" seed="3" result="grain"/>
    <feColorMatrix in="grain" type="matrix" values="0 0 0 0 0  0 0 0 0 0  0 0 0 0 0  0 0 0 0.10 0" result="g"/>
    <feComposite in="g" in2="d" operator="in" result="gg"/>
    <feMerge><feMergeNode in="d"/><feMergeNode in="gg"/></feMerge>
  </filter>
</defs>"""


def skin(d, fill="url(#skin)", w=3):
    return f'<path d="{d}" fill="{fill}" stroke="{SKIN_LINE}" stroke-width="{w}" stroke-linejoin="round"/>'


def ellipse(cx, cy, rx, ry, fill="url(#skin)", stroke=SKIN_LINE, w=3, rot=0):
    t = f' transform="rotate({rot} {cx} {cy})"' if rot else ""
    return f'<ellipse cx="{cx}" cy="{cy}" rx="{rx}" ry="{ry}" fill="{fill}" stroke="{stroke}" stroke-width="{w}"{t}/>'


def capsule(x0, y0, x1, y1, r0, r1, fill="url(#skin)"):
    """A tapered, round-ended limb from (x0,y0) radius r0 to (x1,y1) radius r1."""
    a = math.atan2(y1 - y0, x1 - x0)
    nx, ny = -math.sin(a), math.cos(a)
    p = lambda x, y, r, s: (x + nx * r * s, y + ny * r * s)
    a0, b0 = p(x0, y0, r0, 1), p(x0, y0, r0, -1)
    a1, b1 = p(x1, y1, r1, 1), p(x1, y1, r1, -1)
    d = (f"M{a0[0]:.1f},{a0[1]:.1f} L{a1[0]:.1f},{a1[1]:.1f} A{r1},{r1} 0 0 0 {b1[0]:.1f},{b1[1]:.1f} "
         f"L{b0[0]:.1f},{b0[1]:.1f} A{r0},{r0} 0 0 0 {a0[0]:.1f},{a0[1]:.1f} Z")
    return skin(d, fill)


def arm(side, back=False):
    """A-pose arm: shoulder out and down at about 40 degrees, a round mitten hand with a thumb."""
    s = -1 if side == "left" else 1  # on screen
    sx, sy = 512 + s * 112, 458
    ex, ey = 512 + s * 192, 548   # elbow
    hx, hy = 512 + s * 250, 642   # wrist
    out = [capsule(sx, sy, ex, ey, 46, 40), capsule(ex, ey, hx, hy, 40, 34)]
    # the hand: a soft mitten, palm facing the leg, thumb forward
    out.append(ellipse(hx + s * 8, hy + 34, 40, 46, rot=-s * 24))
    if not back:
        out.append(ellipse(hx - s * 20, hy + 16, 16, 24, rot=s * 30))
    for i in range(3):  # a hint of fingers
        fx = hx + s * (2 + i * 9)
        out.append(f'<path d="M{fx:.0f},{hy + 58 + i * 4} q{s * 6},10 {s * 2},20" fill="none" stroke="{SKIN_LINE}" stroke-width="2" opacity="0.5"/>')
    return "".join(out)


def legs(back=False):
    out = []
    for s in (-1, 1):
        cx = 512 + s * 56
        d = (f"M{cx - 52},{652} C{cx - 56},{760} {cx - 50},{850} {cx - 44},{900} "
             f"L{cx + 44},{900} C{cx + 50},{850} {cx + 56},{760} {cx + 52},{652} Z")
        out.append(skin(d, "url(#skinBack)" if back else "url(#skin)"))
        out.append(f'<path d="M{cx - 18},{790} q18,10 36,0" fill="none" stroke="{SKIN_LINE}" stroke-width="2" opacity="0.45"/>')  # knee
        out.append(ellipse(cx + s * 10, 914, 64, 32, "url(#skinBack)" if back else "url(#skin)"))  # foot
        if not back:
            for t in range(4):  # toes
                tx = cx + s * 10 - 36 + t * 22
                out.append(f'<path d="M{tx},{930} q6,10 12,0" fill="none" stroke="{SKIN_LINE}" stroke-width="2" opacity="0.5"/>')
    return "".join(out)


def torso(back=False):
    g = "url(#skinBack)" if back else "url(#skin)"
    d = ("M402,452 C396,432 430,418 470,416 L554,416 C594,418 628,432 622,452 "
         "C640,520 650,580 640,640 C628,676 596,690 512,690 C428,690 396,676 384,640 C374,580 384,520 402,452 Z")
    out = [skin(d, g)]
    if not back:
        out.append(f'<path d="M452,506 q30,16 50,4 M522,510 q20,12 50,-4" fill="none" stroke="{SKIN_LINE}" stroke-width="2.5" opacity="0.45"/>')  # chest
        out.append(ellipse(512, 594, 6, 8, SKIN_DARK, SKIN_LINE, 1.5))  # belly button
    else:
        out.append(f'<path d="M512,450 C510,520 514,570 512,620" fill="none" stroke="{SKIN_LINE}" stroke-width="2.5" opacity="0.4"/>')  # spine
        out.append(f'<path d="M448,478 q22,30 42,18 M576,478 q-22,30 -42,18" fill="none" stroke="{SKIN_LINE}" stroke-width="2.5" opacity="0.4"/>')  # shoulder blades
    # briefs
    b = ("M386,622 C400,632 460,640 512,640 C564,640 624,632 638,622 "
         "C644,660 634,700 612,716 C588,700 560,698 540,722 C528,736 496,736 484,722 "
         "C464,698 436,700 412,716 C390,700 380,660 386,622 Z")
    out.append(f'<path d="{b}" fill="url(#cloth)" stroke="{CLOTH_LINE}" stroke-width="3" stroke-linejoin="round"/>')
    out.append(f'<path d="M390,640 C440,654 584,654 634,640" fill="none" stroke="{CLOTH_DARK}" stroke-width="7" stroke-linecap="round"/>')  # waistband
    if back:
        out.append(f'<path d="M512,656 C512,690 512,712 512,726" fill="none" stroke="{CLOTH_LINE}" stroke-width="2.5" opacity="0.6"/>')
    return "".join(out)


def head_front():
    out = [f'<rect x="474" y="376" width="76" height="60" rx="20" fill="url(#skin)" stroke="{SKIN_LINE}" stroke-width="3"/>']  # neck
    out.append(ellipse(358, 280, 24, 36))  # ears
    out.append(ellipse(666, 280, 24, 36))
    out.append(ellipse(512, 258, 154, 162))  # head: big and round, bald
    out.append(f'<ellipse cx="470" cy="190" rx="56" ry="34" fill="#FFF" opacity="0.18"/>')  # soft shine on the scalp
    for x in (458, 566):  # eyes: dark ovals with a glint
        out.append(f'<ellipse cx="{x}" cy="290" rx="14" ry="19" fill="{EYE}"/><circle cx="{x - 4}" cy="283" r="4.5" fill="#FFF"/>')
        out.append(f'<path d="M{x - 22},{254} q22,-10 44,0" fill="none" stroke="{SKIN_DARK}" stroke-width="5" stroke-linecap="round" opacity="0.7"/>')  # brows
    out.append(ellipse(512, 324, 19, 14, "url(#skin)", SKIN_LINE, 2.5))  # nose
    out.append(f'<path d="M486,362 q26,16 52,0" fill="none" stroke="{SKIN_LINE}" stroke-width="3.5" stroke-linecap="round"/>')  # a small smile
    for x in (430, 594):
        out.append(f'<ellipse cx="{x}" cy="332" rx="22" ry="13" fill="#E88E7A" opacity="0.35"/>')  # cheeks
    return "".join(out)


def head_back():
    out = [f'<rect x="474" y="376" width="76" height="60" rx="20" fill="url(#skinBack)" stroke="{SKIN_LINE}" stroke-width="3"/>']
    out.append(ellipse(358, 280, 24, 36, "url(#skinBack)"))
    out.append(ellipse(666, 280, 24, 36, "url(#skinBack)"))
    out.append(ellipse(512, 258, 154, 162, "url(#skinBack)"))
    out.append(f'<ellipse cx="554" cy="190" rx="56" ry="34" fill="#FFF" opacity="0.18"/>')
    out.append(f'<path d="M470,392 q42,12 84,0" fill="none" stroke="{SKIN_LINE}" stroke-width="2.5" opacity="0.5"/>')  # nape
    return "".join(out)


def view_front():
    return head_front() + arm("left") + arm("right") + legs() + torso()


def view_back():
    return head_back() + arm("left", True) + arm("right", True) + legs(True) + torso(True)


def view_side():
    """Profile, facing right (the figure's left side toward the camera... seen from its right)."""
    out = []
    # back leg (a touch behind), front leg
    for dx, shade in ((-14, 0.82), (10, 1.0)):
        cx = 506 + dx
        d = (f"M{cx - 50},{652} C{cx - 52},{760} {cx - 44},{850} {cx - 40},{900} "
             f"L{cx + 38},{900} C{cx + 46},{850} {cx + 52},{760} {cx + 50},{652} Z")
        out.append(f'<g opacity="{shade}">' + skin(d) + ellipse(cx + 26, 914, 70, 30) + "</g>")
    # torso in profile: chest forward, round belly, flat back, seat
    d = ("M450,440 C448,424 470,416 500,416 L536,418 C566,424 584,446 586,476 "
         "C600,520 610,566 600,616 C592,664 562,688 512,690 C468,690 440,676 432,640 "
         "C424,590 436,540 444,500 C446,476 452,456 450,440 Z")
    out.append(skin(d))
    b = ("M430,624 C470,636 560,636 604,624 C606,664 596,700 572,716 C548,724 520,726 500,724 "
         "C470,722 446,706 434,690 C424,672 424,648 430,624 Z")
    out.append(f'<path d="{b}" fill="url(#cloth)" stroke="{CLOTH_LINE}" stroke-width="3"/>')
    out.append(f'<path d="M432,640 C480,652 560,652 604,640" fill="none" stroke="{CLOTH_DARK}" stroke-width="7" stroke-linecap="round"/>')
    # neck and head: big round skull, nose and brow in front, ear in the middle
    out.append(f'<rect x="478" y="376" width="72" height="60" rx="20" fill="url(#skin)" stroke="{SKIN_LINE}" stroke-width="3"/>')
    out.append(ellipse(510, 258, 156, 162))
    out.append(f'<ellipse cx="480" cy="188" rx="56" ry="34" fill="#FFF" opacity="0.18"/>')
    out.append(skin("M658,300 C680,304 690,320 682,334 C676,344 660,344 650,338 Z", "url(#skin)", 2.5))  # nose
    out.append(f'<ellipse cx="626" cy="290" rx="10" ry="18" fill="{EYE}"/><circle cx="628" cy="283" r="3.5" fill="#FFF"/>')
    out.append(f'<path d="M604,254 q22,-8 40,2" fill="none" stroke="{SKIN_DARK}" stroke-width="5" stroke-linecap="round" opacity="0.7"/>')
    out.append(f'<path d="M640,362 q12,6 24,-2" fill="none" stroke="{SKIN_LINE}" stroke-width="3.5" stroke-linecap="round"/>')
    out.append(f'<ellipse cx="610" cy="332" rx="20" ry="12" fill="#E88E7A" opacity="0.35"/>')
    out.append(ellipse(498, 282, 26, 38))  # ear
    out.append(f'<path d="M492,268 q12,12 2,28" fill="none" stroke="{SKIN_LINE}" stroke-width="2.5" opacity="0.6"/>')
    # the near arm: in A-pose it swings out sideways, so from the side it hangs nearly straight, a little forward
    out.append(capsule(506, 458, 520, 552, 44, 38) + capsule(520, 552, 532, 642, 38, 32))
    out.append(ellipse(538, 680, 34, 46, rot=-8))
    out.append(ellipse(560, 660, 14, 22, rot=-20))  # thumb, forward
    return "".join(out)


def svg(body, mirror=False, labelled=None):
    flip = f' transform="translate({W},0) scale(-1,1)"' if mirror else ""
    label = ""
    if labelled:
        label = (f'<text x="512" y="1000" text-anchor="middle" font-family="DejaVu Sans" font-size="34" '
                 f'font-weight="bold" fill="#6B625A">{labelled}</text>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">{DEFS}'
            f'<rect width="{W}" height="{H}" fill="{BG}"/>'
            f'<ellipse cx="512" cy="948" rx="190" ry="34" fill="url(#shadow)"/>'
            f'<g{flip}><g filter="url(#clay)">{body}</g></g>{label}</svg>')


def render(name, text):
    path = os.path.join(OUT, name + ".svg")
    with open(path, "w") as f:
        f.write(text)
    subprocess.run(["rsvg-convert", "-w", str(W), "-h", str(H), "-o", os.path.join(OUT, name + ".png"), path], check=True)


if __name__ == "__main__":
    views = {"front": (view_front(), False), "back": (view_back(), False), "right": (view_side(), False), "left": (view_side(), True)}
    for name, (body, mirror) in views.items():
        render(f"blank_hero_{name}", svg(body, mirror))
    for name, (body, mirror) in views.items():
        render(f"sheet_{name}", svg(body, mirror, name.upper()))
    subprocess.run(["convert", *[os.path.join(OUT, f"sheet_{n}.png") for n in ("front", "right", "back", "left")], "+append",
                    "-resize", "50%", os.path.join(OUT, "blank_hero_sheet.png")], check=True)
    print("done")
