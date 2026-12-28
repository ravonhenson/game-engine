"""Generate the breach terrain, infantry skins and shared movement clips."""
from pathlib import Path
import json
import math
import random
import struct
import zlib

import courtyard as c

root = Path(__file__).resolve().parents[1] / "assets" / "battlefield"
root.mkdir(parents=True, exist_ok=True)
colors = ["steel", "silver", "iron", "boot", "brass", "linen", "coat", "dark", "plume"]
joints = ["torso", "helmet", "left arm", "shield", "right arm", "sword",
          "left thigh", "left boot", "right thigh", "right boot"]
parents = [-1, 0, 0, 2, 0, 4, 0, 6, 0, 8]
pivots = [(0, 0), (0, 1.32), (-.226, 1.19), (-.27, .96), (.226, 1.19),
          (.27, .96), (-.103, .68), (-.103, .34), (.103, .68), (.103, .34)]


def influences(key, joint, x, y):
    """Attach cloth at the seams. The shield, weapon and armor stay rigid."""
    if joint in (2, 4) and key == "dark":
        if y > 1.08:
            return joint, 0, .38
        return joint, joint+1, .45
    if joint in (6, 8) and y > .6:
        return joint, 0, .35
    if joint == 0 and key in ("coat", "dark") and y < .66:
        return 0, 6 if x < 0 else 8, min(.42, abs(x)*2.4)
    return joint, 0, 0


def add_rig(scene, data, include_clips):
    def floats(kind, values):
        start = len(data)
        for value in values:
            data.extend(struct.pack(f"<{len(value)}f", *value))
        scene["bufferViews"].append(dict(buffer=0, byteOffset=start, byteLength=len(data)-start))
        scene["accessors"].append(dict(bufferView=len(scene["bufferViews"])-1, componentType=5126,
                                       count=len(values), type=kind))
        return len(scene["accessors"])-1

    nodes = scene["nodes"]
    for i, (x, y) in enumerate(pivots):
        parent = parents[i]
        if parent < 0:
            continue
        px, py = pivots[parent]
        nodes[i+1]["translation"] = [x-px, y-py, 0]
        nodes[parent+1].setdefault("children", []).append(i+1)
    inverse = [(1,0,0,0, 0,1,0,0, 0,0,1,0, -x,-y,0,1) for x, y in pivots]
    scene["skins"][0]["inverseBindMatrices"] = floats("MAT4", inverse)
    if include_clips:
        # One source for all three roles and both LODs. Phase repeats at t=1.
        times = floats("SCALAR", [(i/32,) for i in range(33)])
        scene["accessors"][times].update(min=[0], max=[1])
        scene["animations"] = []
        for idle in (False, True):
            curves = [[] for _ in joints]
            for frame in range(33):
                wave = math.sin(math.tau*(frame%32)/32)
                arm, elbow = wave*(.025 if idle else .19), .035*wave
                thigh = 0 if idle else wave*.43
                lift = .008*wave if idle else .023*abs(wave)
                curves[0].append((0, lift, 0))
                angles = (wave*(.045 if idle else .06), -arm, elbow, arm, elbow, thigh,
                          max(0, -thigh), -thigh, max(0, thigh))
                for curve, angle in zip(curves[1:], angles):
                    curve.append((math.sin(angle/2), 0, 0, math.cos(angle/2)))
            samplers, channels = [], []
            for i, curve in enumerate(curves):
                output = floats("VEC4" if i else "VEC3", curve)
                samplers.append(dict(input=times, output=output, interpolation="LINEAR"))
                channels.append(dict(sampler=i, target=dict(node=i+1, path="rotation" if i else "translation")))
            scene["animations"].append(dict(name="idle" if idle else "walk", samplers=samplers, channels=channels))
    scene["buffers"][0]["byteLength"] = len(data)


def swatches(file, team):
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name+data))
    row = b"".join(bytes.fromhex(team.get(k, c.palette.get(k))) for k in colors)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", len(colors), 1, 8, 2, 0, 0, 0))
    (root/file).write_bytes(png + chunk(b"IDAT", zlib.compress(b"\0"+row)) + chunk(b"IEND", b""))


def standard(far):
    """A folded company standard attached to the weapon hand in both LODs."""
    pole = .272
    c.beam(("boot", 5), (pole, .23, .22), (pole, 3.28, .22), .029, count=4 if far else 7)
    c.beam(("brass", 5), (pole, 3.19, .22), (pole, 3.41, .22), .078, 0, 5)
    c.beam(("brass", 5), (-.13, 3.12, .22), (.69, 3.12, .22), .027, count=4)

    def p(u, v, lift=0):
        return pole+u, 3.1-v, .157+.18*u+.08*max(0, v-.49)+lift

    for lo, hi, mat in ((-.36,-.314,"brass"), (-.314,.314,"coat"), (.314,.36,"brass")):
        c.face((mat, 5), p(lo, 0), p(hi, 0), p(hi, .49), p(lo, .49))
        c.face((mat, 5), p(lo, .49), p(hi, .49), p(hi, 1.-.62*abs(hi)), p(lo, 1.-.62*abs(lo)))
    c.face(("coat", 5), p(-.314, .805), p(.314, .805), p(0, 1.))
    # Straddle the fold and offset the device on both faces.
    for side in (-1, 1):
        for mat, k, shift in (("linen", .219, .006), ("dark", .118, .012), ("brass", .063, .018)):
            lift = side*shift
            for sign in (-1, 1):
                c.face((mat, 5), p(-k, .49, lift), p(k, .49, lift), p(0, .49+sign*1.52*k, lift))


def warrior(far, role="footman"):
    c.groups.clear()
    box, beam, ring = c.box, c.beam, c.tower_ring
    # Legs and boots, with distinct knee pivots.
    for i, side in enumerate((-1, 1)):
        hip = 6 + 2*i
        x = side*.103
        if not far:
            box(("iron", hip), x,.485,0, .14,.36,.15)
            box(("boot", hip+1), x,.20,0, .145,.31,.155)
            box(("boot", hip+1), x,.076,.03, .16,.15,.225)
            box(("steel", hip+1), x,.34,.064, .14,.136,.08)
        else:
            box(("boot", hip), x,.325,0,.14,.64,.16)
        arm = 2 + 2*i
        if not far:
            beam(("dark", arm), (.226*side,1.18,0),(.27*side,.96,0),.088,.078,5)
            beam(("iron", arm+1), (.27*side,.96,0),(.266*side,.956,.19),.076,.063,5)
            ring(("steel", arm), side*.233,1.115,0,.15,.116,.074,6)
            box(("boot",arm+1), .266*side,.953,.203,.122,.14,.108)
        else:
            box(("iron",arm),side*.237,1.05,.047,.11,.31,.18)

    if not far:
        ring(("dark",0),0,.52,0,.11,.257,.232,7)
        ring(("coat",0),0,.58,0,.63,.25,.219,7)
        ring(("boot",0),0,.83,0,.085,.251,.245,7)
        box(("brass",0),0,.87,.24,.084,.075,.024)
        ring(("coat",0),0,1.14,0,.155,.261,.165,7)
        box(("dark",0),0,.925,-.183,.35,.67,.08)
        box(("coat",0),0,.943,-.215,.296,.65,.053)
        y = 1.275
        for key, height, radius, top in [("iron", .195, .193, .202),
                ("steel",.095,.20,.211), ("silver",.052,.228,.225),
                ("steel",.134,.205,.156), ("silver",.05,.156,.061)]:
            ring((key,1),0,y,0,height,radius,top,8)
            y += height
        box(("brass",1),0,1.44,.211,.035,.22,.033)
        for side in (-1,1):
            box(("linen",1),side*.077,1.417,.182,.034,.044,.034)
        if role == "guard":
            ring(("steel",1),0,1.52,0,.09,.302,.185,8)
            ring(("brass",1),0,1.51,0,.026,.302,.301,8)
            ring(("iron",1),0,1.76,0,.095,.083,.008,5)
        else:
            ring(("brass",1),0,1.77,0,.061,.063,.049,5)
            beam(("plume",1),(0,1.81,0),(0,1.925,-.10),.038,.08,5)
            beam(("coat",1),(0,1.925,-.1),(0,1.743,-.365),.081,.022,5)
        # Beveled kite shield and a contrasting lozenge on both shield and surcoat.
        for key, k, z in [("brass",1,.283),("coat",.855,.29)]:
            c.face((key,3), *((-.221+x*k,.956+y*k,z) for x,y in
                   [(-.173,.20),(-.15,-.124),(0,-.30),(.15,-.124),(.173,.20),(0,.25)]))
        for x, z, bone in [(-.221,.301,3),(0,-.249,0)]:
            for key,k in [("linen",.094),("dark",.052),("brass",.024)]:
                c.face((key,bone),(x-k,.96,z),(x,.96-.15*k/.094,z),
                       (x+k,.96,z),(x,.96+.15*k/.094,z))
                z += .005 if bone else -.005
        if role != "bearer":
            beam(("brass",5),(.169,1.037,.22),(.395,1.0,.22),.026,.026,4)
            beam(("silver",5),(.276,1.01,.22),(.389,1.79,.24),.049,.027,4)
            beam(("silver",5),(.389,1.79,.24),(.398,1.884,.246),.027,0,4)
    else:
        box(("coat",0),0,.88,0,.41,.77,.38)
        box(("steel",1),0,1.48,0,.36,.43,.36)
        if role == "guard":
            box(("brass",1),0,1.544,0,.52,.068,.52)
        else:
            c.face(("plume",1),(-.084,1.67,.09),(.084,1.67,.09),(0,1.90,-.18))
        c.face(("coat",3),(-.375,1.18,.29),(-.226,.66,.29),(-.07,1.18,.29))
        if role != "bearer":
            c.face(("silver",5),(.24,1,.22),(.30,1,.22),(.38,1.75,.22))
    if role == "bearer":
        standard(far)

    # One shared geometry per detail level. UV centers index the two team palettes.
    table, indices = {}, []
    for (key, joint), vertices in c.groups.items():
        u = (colors.index(key)+.5)/len(colors)
        for v in vertices:
            vertex = (*v[:6], u, .5, *influences(key, joint, v[0], v[1]))
            indices.append(table.setdefault(vertex, len(table)))
    data = bytearray()
    for v in table:
        weight = v[-1]
        data.extend(struct.pack("<8f4B4f", *v[:-1], 0,0, 1-weight,weight,0,0))
    views = [dict(buffer=0,byteLength=len(data),byteStride=52),
             dict(buffer=0,byteOffset=len(data),byteLength=len(indices)*4)]
    data.extend(struct.pack(f"<{len(indices)}I",*indices))
    accessors = [dict(bufferView=0,byteOffset=o,componentType=t,count=len(table),type=k)
                 for o,t,k in [(0,5126,"VEC3"),(12,5126,"VEC3"),(24,5126,"VEC2"),
                               (32,5121,"VEC4"),(36,5126,"VEC4")]]
    accessors[0].update(min=list(map(min,zip(*table)))[:3],max=list(map(max,zip(*table)))[:3])
    accessors.append(dict(bufferView=1,componentType=5125,count=len(indices),type="SCALAR"))
    name = role + ("_far" if far else "")
    nodes = [dict(mesh=0,skin=0)] + [dict(name=k) for k in joints]
    attributes = dict(POSITION=0,NORMAL=1,TEXCOORD_0=2,JOINTS_0=3,WEIGHTS_0=4)
    scene = dict(asset=dict(version="2.0"),scene=0,scenes=[dict(nodes=[0,1])],nodes=nodes,
                 skins=[dict(skeleton=1,joints=list(range(1,11)))],
                 meshes=[dict(primitives=[dict(attributes=attributes,indices=5)])],
                 buffers=[dict(uri=name+".bin",byteLength=len(data))],bufferViews=views,accessors=accessors)
    add_rig(scene, data, role == "footman" and not far)
    (root/(name+".gltf")).write_text(json.dumps(scene,indent=2)+"\n")
    (root/(name+".bin")).write_bytes(data)
    print(name, len(indices)//3, "triangles")


def field():
    c.groups.clear()
    c.root = root
    r = random.Random(55)
    box = c.box
    box("grass",0,-.22,0,320,.35,320)
    box("sand",0,-.08,0,52,.14,116)
    box("path",0,-.023,0,14,.04,116)
    for i in range(680):
        x,z = r.uniform(-25.9,25.9),r.uniform(-54,54)
        w,d = r.uniform(.08,.31),r.uniform(.05,.15)
        c.face(r.choice(["sand","path","hay"]), (x-w,0,z),(x-w*.4,0,z+d),
               (x+w,0,z+d*.2),(x+w*.5,0,z-d))
    for s in [-1,1]:
        # The opaque core exactly matches the wall used by the occlusion test.
        box("shell",34*s,2.3,0,60,4.6,1)
        box("sandstone",34*s,.24,0,60,.45,1.06)
        box("sandstone",34*s,4.2,0,60,.16,1.12)
        for j in range(48):
            box("chalk",s*(4.5+j*1.25),4.89,0,.7,.62,1.07)
        for j in range(100):
            box("sandstone",s*r.uniform(4.35,31),r.uniform(.65,4),.49,.62,.28,.06)
        for x in (6.1,16,28,41,54):
            c.tower(s*x,0,6.45 if x<10 else 5.75,1.43,x!=16)
            c.banner(s*x,5.95 if x<10 else 5.2,1.78,1.19)
        for i in range(16):
            x,z = s*r.uniform(4.2,5.4), r.uniform(-1.1,1.1)
            c.gem("sandstone",x,.11,z,.31,.31,.34,5)
        for j in range(64):
            x, z = s*r.uniform(28,58),r.uniform(-58,58)
            scale = r.uniform(.55,1.22)
            c.tower_ring("fern",x,-.08,z,.06,2.5*scale,2.5*scale,7)
            c.tower_ring("pine",x,0,z,4*scale,1.7*scale,0,7)
            c.tower_ring("fir",x,2*scale,z,3*scale,1.13*scale,0,7)
            c.tower_ring("needle",x,3.3*scale,z,2*scale,.81*scale,0,7)
    for j in range(-8,9):
        x = j*9
        h = r.uniform(10,25)
        c.tower_ring("ridge",x,-3,-69,h,17,0,8)
        c.tower_ring("snow",x,h*.8-3,-69,h*.2+.1,3.45,0,8)
        if j%3==0:
            for k in range(4):
                c.gem("cloud",x+k*3,20+2*(j%4),-55,5,r.uniform(1.4,3.2),3,8)
    c.export("field",c.groups)


if __name__ == "__main__":
    swatches("coral.png", dict(coat="db3427", dark="801c3b", plume="ff6540"))
    swatches("lagoon.png", dict(coat="067fa4", dark="163561", plume="32f3de"))
    for role in ("footman", "guard", "bearer"):
        for far in (False, True):
            warrior(far, role)
    field()
