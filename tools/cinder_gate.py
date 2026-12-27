"""Bake the dusk battlefield as one opaque, material-batched glTF model."""
from math import cos, sin, tau
from pathlib import Path
from random import Random

import courtyard as c
from battlefield import warrior
from courtyard import beam, box, face, gem, tower_ring as ring


def pennant(x, y, z, size):
    beam("wood", (x, y, z), (x, y + 1.7*size, z), .045*size, count=5)
    gem("gold", x, y + 1.7*size, z, .08*size, .13*size, .08*size, 5)

    def edge(t, v):
        return (x - t*size, y + size*(1.54 - v*(.61 - .19*t) + .13*sin(t*4)),
                z + size*.14*sin(t*5))

    for i in range(6):
        a, b = i*.35, (i+1)*.35
        for lo, hi in ((0, .5), (.5, 1)):
            # Forked tail, with a narrow stripe at the hoist.
            u = b-.65 if i == 5 and lo == .5 else b
            v = b-.65 if i == 5 and hi == .5 else b
            face("gold" if i == 0 else "lake", edge(a, lo), edge(u, lo), edge(v, hi), edge(a, hi))


def standard(x, y, z, side, width, torn):
    """The hems and shield device follow the same folds as the cloth."""
    box("wood", x, y, z, width*1.29, .085, .09)
    for sign in (-1, 1):
        gem("gold", x+sign*.64*width, y, z, .087, .087, .087, 5)

    def point(u, v, lift=0):
        fold = .052*sin(u*11 + v*.6) + .02*cos(u*17 - v)
        return x + width*u, y-width*v, z + side*width*(.10 + fold + lift)

    for j in range(16):
        a, b = j/16-.5, (j+1)/16-.5

        def hem(u):
            cut = (.03, .24, .11, .68, .09, .29, .10)[int(16*u) % 7] if torn else 0
            return 2.28 - abs(u)*.96 - cut

        mat = "gold" if j in (1, 14) else "deep" if j in (0, 15) else "lake"
        face(mat, point(a, 0), point(b, 0), point(b, hem(b)), point(a, hem(a)))
    for size, mat, lift in ((.294, "gold", .09), (.219, "deep", .10), (.12, "linen", .11)):
        face(mat, point(-size, .83, lift), point(0, .83+size*1.56, lift),
             point(size, .83, lift), point(0, .83-size*1.56, lift))
    for v in (.19, 1.46):
        face("gold", point(-.05, v, .09), point(0, v+.11, .09),
             point(.05, v, .09), point(0, v-.11, .09))


def roof(x, y, z, radius, height):
    # Two pitches and a bright ridge under the overhanging upper roof.
    for material, start, end, a, b in (
            ("wood", 0, .06, 1.25, 1.25), ("tile", .06, .33, 1.31, .80),
            ("brass", .33, .35, .84, .84), ("slate", .35, 1, .90, .04)):
        ring(material, x, y+start*height, z, (end-start)*height, a*radius, b*radius, 8)
    pennant(x, y+height, z, min(radius*.68, 1.35))


def bastion(x, high, damaged=False):
    # The overhanging galleries start above head height. The wall beneath
    # them stays inside the two colliders, including at the broken ends.
    r = 1.58
    box("rock", x, 2.26, 0, 2.8, 4.52, 1.08)
    for s in (-1, 1):
        for dx in (-1.19, -.43, .43, 1.19):
            box("stone", x+dx, 1.6, s*.55, .67, 3.2, .08)
            beam("wood", (x+dx, 2.51, s*.5), (x+dx, 4.17, s*(1.63-.33*abs(dx))),
                 .14, .18, 4)
        box("trim", x, 2.49, s*.57, 2.96, .16, .19)
        box("wood", x, 4.07, s*1.27, 2.71, .22, .24)
    ring("rock", x, 3.34, 0, .93, .56, r, 8)
    ring("stone", x, 4.27, 0, high-4.27, r, r-.11, 8)
    for y, radius, height, mat in ((4.15, 1.66, .19, "trim"), (high-.84, 1.55, .2, "rock"),
                                   (high-.35, 1.87, .20, "rock"), (high-.15, 1.9, .28, "trim")):
        ring(mat, x, y, 0, height, radius, radius, 8)
    for i in range(8):
        a = (i+.5)*tau/8
        dx, dz = cos(a), sin(a)
        box("rock", x+dx*1.51, high-.60, dz*1.51, .34, .55, .34)
        box("wood", x+dx*1.38, high-1.61, dz*1.38, .17, .92, .17)
        if damaged and i not in (3, 4, 5):
            h = (.86, .64, .3, .45)[i % 4]
            box("stone", x+dx*1.41, high+.13+h/2, dz*1.41, .72, h, .65)
    if damaged:
        for i in range(4):
            beam("wood", (x-.74+i*.48, high, -.15), (x+.15+i*.62, high+1.8-i*.31, .4),
                 .14, .065, 4)
    else:
        roof(x, high+.13, 0, r, 3.32)
    for side in (-1, 1):
        standard(x, high-.25, side*1.9, side, 1.5, damaged)


def sconce(x, side):
    z = 1.13*side
    beam("wood", (x, 2.54, side*.49), (x, 3.04, z), .075, .094, 6)
    ring("iron", x, 2.95, z, .30, .12, .27, 8)
    ring("brass", x, 3.21, z, .055, .29, .29, 8)
    for i in range(6):
        a = i*tau/6
        beam("iron", (x+.19*cos(a), 3.1, z+.19*sin(a)),
             (x+.33*cos(a), 3.46, z+.33*sin(a)), .032, .012, 4)


def flame(rng):
    # A single faceted flame cluster, pivoted at the top of the basket.
    c.groups.clear()
    gem("lamp", 0, .105, 0, .24, .21, .23, 7)
    for i in range(7):
        a = i*tau/7
        x, z = .135*cos(a), .135*sin(a)
        beam("lamp", (x, .12, z), (x*.67, rng.uniform(.32, .66), z*1.32), .11, 0, 5)
    beam("lamp", (0, .15, 0), (.084, .87, -.07), .17, 0, 6)
    for i in range(14):
        x, y, z = rng.uniform(-.35, .35), rng.uniform(.56, 1.72), rng.uniform(-.29, .29)
        beam("lamp", (x, y, z), (x+.017, y+.055, z+.01), .018, 0, 3)
    c.export("flame", c.groups)


def curtain(rng):
    for s in (-1, 1):
        box("stone", s*34, 2.3, 0, 60, 4.6, 1)
        for side in (-1, 1):
            # Uneven courses, narrow arrow loops and contrasting capstones.
            for row in range(10):
                x = 4
                while x < 64:
                    w = min(64-x, rng.uniform(.65, 1.6))
                    if w > .15 and (x < 5.6 or rng.random() < .35):
                        mat = rng.choice(("rock", "trim", "stone"))
                        box(mat, s*(x+w/2), .221+row*.46, side*.50, w-.04, .426, .044)
                    x += w
            for i in range(9, 62, 3):
                box("wood", s*i, 3.45, side*.524, .14, .82, .04)
                box("wood", s*i, 3.52, side*.524, .41, .12, .04)
                box("trim", s*i, 3, side*.54, .52, .10, .15)
            sconce(4.56*s, side)
            for i in range(9, 64, 2):
                beam("wood", (s*i, 3.86, side*.48), (s*i, 4.66, side*.84), .112, count=4)
        box("rock", s*35.5, 4.47, 0, 57, .29, 1.25)
        box("trim", s*35.5, 4.71, 0, 57, .19, 1.35)
        for i in range(39):
            x = s*(7.65+i*1.45)
            box("stone", x, 5.20, 0, .82, .8, 1.2)
            box("trim", x, 5.63, 0, .91, .1, 1.31)
        for x, h in ((6.33, 7.72), (17, 6.76), (31, 7.35), (49, 6.9)):
            bastion(s*x, h, (x == 6.33 and s < 0) or x == 31)

        # Broken bridge teeth, splintered timbers and rubble at the breach.
        for i in range(6):
            x = 4.2 + .38*i
            h = rng.uniform(.045, .31)+i*.12
            box("rock", s*x, 4.6+h/2, 0, .37, h, rng.uniform(.61, 1.02))
        for y, end, z in ((4.37, 3.32, .24), (4.56, 2.79, -.39), (4.83, 3.44, .27)):
            beam("wood", (s*4.72, y, z), (s*end, y+rng.uniform(-.52, .47), z-.12), .14, .07, 4)
        beam("wood", (s*4.2, 3.28, -.25), (s*3.27, 4.52, -.25), .17, .11, 4)
        for i in range(4):
            box("wood", s*(3.52+i*.25), 4.61, 0, .22, .14, 1.45-i*.08)
        for side in (-1, 1):
            for i in range(4):
                box("trim", s*4.12, .42+i*.96, side*.29, .23, .65, .51)
        for i in range(21):
            size = rng.uniform(.11, .59)
            gem(rng.choice(("rock", "stone", "trim")), s*rng.uniform(4.02+size, 5.18),
                rng.uniform(.025, .26), rng.uniform(-.35, .35), size, size*.86, size*.73, 5)


def citadel():
    # Successive sets of steep roofs step up from the causeway to the high keep.
    gem("basalt", 11, -1, 80, 22, 14, 13, 11)
    box("rock", 11, 10, 78, 23, 6, 9)
    box("stone", 12, 15, 78, 11, 9, 7)
    box("trim", 12, 19.5, 78, 11.4, .55, 7.35)
    for x, z, y, r in ((1, 76, 16, 1.55), (6, 81, 22, 1.8), (19, 80, 20, 1.6),
                       (22, 75, 16, 1.45), (12, 80, 24, 2.55), (15.5, 74, 21, 1.8),
                       (8, 74, 17, 1.65), (13, 72, 14, 1.2), (27, 79, 11, 1.2)):
        ring("stone", x, 5, z, y-5, r*1.08, r, 8)
        ring("trim", x, y-.76, z, .76, r, r*1.25, 8)
        for dx in (-.42, 0, .42):
            box("lamp", x+dx*r, y-2.28, z-r, .21, 1.45, .16)
        roof(x, y, z, r, r*3.1)
    for x in range(-38, 48, 5):
        box("rock", x, 3.6, 71, 1.4, 7.2, 2.2)
        box("stone", x, 7.8, 71, 5, 1.35, 2.25)
        for sign in (-1, 1):
            beam("rock", (x+.53*sign, 5.1, 71), (x+2*sign, 7.53, 71), .68, .64, 4)
        for dx in (-1.7, 0, 1.7):
            box("stone", x+dx, 8.73, 71, .94, .63, 2.0)


def landscape(rng):
    box("grass", 0, -.15, 0, 240, .18, 240)
    box("earth", 0, -.065, 0, 51, .094, 130)
    box("road", 0, -.045, 0, 9.6, .082, 130)
    # Taper patches into the verges to break up the long straight edges from above.
    for side in (-1, 1):
        for edge, spread, y, mats in ((4.8, .64, -.002, (("road", 1), ("earth", -1))),
                                      (25.5, 3.1, -.015, (("grass", -1), ("earth", 1)))):
            for i in range(64):
                x, z = side*edge, i*2-63
                mat, direction = rng.choice(mats)
                w = side*spread*rng.uniform(.22, 1.)*direction
                face(mat, (x, y, z-1), (x+w, y, z-.68), (x+w*.34, y, z+.9), (x, y, z+1))
    for i in range(980):
        x, z = rng.uniform(-24, 24), rng.uniform(-58, 58)
        w, d = rng.uniform(.18, .9), rng.uniform(.06, .28)
        mat = rng.choice(("road", "earth", "dust"))
        face(mat, (x-w, 0, z), (x-w*.42, 0, z+d), (x+w, 0, z+.13*d), (x+w*.64, 0, z-d))
    # Cut a valley around the citadel. All scenery with height is beyond
    # the playable 128 m square. The road and grass stay below the feet.
    for side in (-1, 1):
        for i in range(-8, 9):
            x, z = i*10+rng.uniform(-3, 3), side*rng.uniform(83, 89)
            h = rng.uniform(16, 31)
            if side > 0 and -13 < x < 42:
                h *= .46
            ring("ridge", x, -5, z, h, 18, .16, 6)
            ring("basalt", side*84, -5, x, rng.uniform(14, 23), 17, .3, 7)
        for j in range(-6, 7):
            gem("basalt", j*11, -.5, side*78, 13, rng.uniform(4, 9), 10, 6)
        for j in range(116):
            x, z = rng.uniform(-72, 72), side*rng.uniform(65.5, 72)
            if j % 2:
                x, z = z, x
            h = rng.uniform(3.2, 9.2)
            ring("fir", x, -.2, z, h*.83, h*.21, 0, 5)
            ring("pine", x, h*.41, z, h*.59, h*.141, 0, 5)


def bake():
    rng = Random(613)
    c.root = Path(__file__).resolve().parents[1] / "assets" / "battlefield"
    c.groups.clear()
    c.palette.update(stone="c39b83", trim="ebc394", rock="95766d", wood="382635",
                     tile="30637a", slate="233653", lake="0ca5aa", deep="123451",
                     brass="ae5934", gold="ffb439", lamp="ffc160", road="b37b57",
                     earth="8c5852", dust="cb9e6a", grass="64663c", pine="294451",
                     fir="1b2e42", basalt="594761", ridge="976b7c")
    curtain(rng)
    citadel()
    landscape(rng)
    # Untextured batches tag masonry and lit windows in the first UV component.
    for key in ("stone", "trim", "rock", "lamp"):
        c.groups[key] = [(*v[:6], 1 if key == "lamp" else -1, 0) for v in c.groups[key]]
    c.export("cinder", c.groups)
    flame(rng)
    for role in ("guard", "bearer"):
        warrior(False, role)
        warrior(True, role)


if __name__ == "__main__":
    bake()
