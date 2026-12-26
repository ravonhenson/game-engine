"""Generate the original gatehouse glTF fixture and its tileable material channels."""
import json
import math
import random
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "assets" / "gatehouse"
ROOT.mkdir(exist_ok=True)
rng = random.Random(28)
N = 256


def png(name, sample):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    raw = bytearray()
    for y in range(N):
        raw.append(0)
        for x in range(N):
            raw.extend(max(0, min(255, round(c))) for c in sample(x, y))
    header = struct.pack(">IIBBBBB", N, N, 8, 2, 0, 0, 0)
    (ROOT / name).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                              + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def stone():
    heights, colors, orm = {}, {}, {}
    for y in range(N):
        for x in range(N):
            u, v = (x + 32 * (y // 32 % 2)) % N, y % 32
            edge = min(u % 64, 63 - u % 64, v, 31-v)
            bevel = min(1, max(0, (edge + rng.uniform(-.7, .7)) / 3))
            grain = rng.gauss(0, 1)
            heights[x, y] = 2.9 * bevel + grain*.22
            tone = 157 + 17*math.sin(7*(u//64)+2*(y//32)) + grain*10
            colors[x, y] = tuple((tone + offset)*(.59+.41*bevel) for offset in (20, 8, -10))
            orm[x, y] = (110+145*bevel, 205+grain*10, 0)

    def normal(x, y):
        dx = heights[(x-1) % N, y] - heights[(x+1) % N, y]
        dy = heights[x, (y-1) % N] - heights[x, (y+1) % N]
        return [127.5*(1+t/math.sqrt(dx*dx+dy*dy+4)) for t in (dx, dy, 2)]

    png("ashlar.png", lambda x, y: colors[x, y])
    png("relief.png", normal)
    png("orm.png", lambda x, y: orm[x, y])


stone()
materials = [
    ("Limestone", [1, .94, .82], 0, 1),
    ("Sandstone", [.72, .54, .34], 0, .78),
    ("Iron", [.074, .085, .10], .83, .4),
    ("Oak", [.12, .048, .021], 0, .7),
    ("Vermilion", [.52, .021, .014], 0, .84),
    ("Gilt", [1, .59, .16], .86, .29),
    ("Slate", [.06, .09, .13], .05, .6),
]
groups = [[] for _ in materials]


def quad(mat, a, b, c, d, scale=3.2):
    u, v = [[p[i]-a[i] for i in range(3)] for p in (b, d)]
    n = [u[i-2]*v[i-1]-u[i-1]*v[i-2] for i in range(3)]
    n = [t/math.hypot(*n) for t in n]
    w, h = math.hypot(*u)/scale, math.hypot(*v)/scale
    for p, uv in zip((a,b,c,d), ((0,0),(w,0),(w,h),(0,h))):
        groups[mat].append((*p, *n, *uv))


def box(mat, x, y, z, w, h, depth):
    for axis in range(3):
        for sign in (-1, 1):
            corners = []
            for a,b in ((-1,-1),(1,-1),(1,1),(-1,1)):
                p = [0]*3
                p[axis],p[(axis+1)%3],p[(axis+2)%3] = sign, a*sign, b
                corners.append(tuple(c+d*t/2 for c,d,t in zip((x,y,z),(w,h,depth),p)))
            quad(mat,*corners)


def face(mat, points, z):
    quad(mat,*[(x,y,z) for x,y in points])


# Courtyard, castle curtain and recessed timber doors.
box(0,0,-.1,0,26,.2,24)
box(0,0,2.65,-5.7,24,5.3,1.2)
for x in range(-11,12):
    box(0,x,5.68,-5.7,.63,.82,1.15)
box(1,0,5.21,-5.7,24,.23,1.55)
for i in range(18):
    x = (i-8.5)*.2
    h = 2.2+math.sqrt(1.8**2-x*x)
    box(3,x,h/2,-5,.194,h,.25)
for y in (.5,1.6,2.7):
    box(2,0,y,-4.85,3.55,.12,.09)
    for i in range(-5,6):
        box(5,i*.31,y,-4.79,.044,.044,.045)
for x in (-.06,.06):
    box(2,x,1.96,-4.83,.075,3.9,.11)

for i in range(25):
    a,b = (i+.015)*math.pi/25,(i+.985)*math.pi/25
    def arc(r, t):
        return r*math.cos(t), 2.2+r*math.sin(t)
    for r,R,m,z in [(1.78,2.28,1,-4.67),(2.28,2.39,6,-4.71),(2.39,2.53,1,-4.63)]:
        face(m,[arc(r,a),arc(R,a),arc(R,b),arc(r,b)],z)

for side in (-1,1):
    x=side*4.55
    box(1,side*2.15,1.1,-4.95,.75,2.2,.68)
    box(0,x,3.25,-5,3.35,6.5,3.3)
    for y,h,w in ((.33,.66,3.83),(.73,.2,3.6),(5.83,.22,3.62),(6.24,.5,3.82),(6.55,.14,4)):
        box(1,x,y,-5,w,h,w)
    for j in range(-2,3):
        for f in (-1,1):
            box(0,x+j*.82,7.05,-5+1.63*f,.53,.87,.55)
            if abs(j)<2:
                box(0,x+f*1.63,7.05,-5+j*.82,.55,.87,.53)
    for j in (-1,1):
        box(2,x+1.09*j,4.45,-3.344,.14,.86,.04)
        box(1,x+1.09*j,3.98,-3.31,.34,.075,.15)
    # Split-tail pennants with gold borders and a diamond heraldic device.
    box(5,x,5.67,-3.19,1.69,.07,.1)
    box(4,x,4.31,-3.23,1.17,2.66,.06)
    for f in (-1,1):
        box(5,x+f*.52,4.31,-3.19,.026,2.66,.02)
        face(4,[(x,3.02),(x+f*.585,3.02),(x+f*.585,2.48),(x+f*.02,2.96)],-3.23)
    for m,r,z in ((5,.39,-3.17),(4,.27,-3.16),(5,.13,-3.15)):
        face(m,[(x-r,4.32),(x,4.32-1.7*r),(x+r,4.32),(x,4.32+1.7*r)],z)
    for j in range(4):
        box(0,side*7.65,1.2,1.7*j-2,1,2.4,1.68)
        box(1,side*7.65,2.45,1.7*j-2,1.14,.17,1.7)
for j in range(-2,3):
    x=j*1.78
    for y,h,w,m in ((.09,.18,1.45,6),(.22,.08,1.27,5),(.39,.26,1.16,6),(.55,.06,1.29,5)):
        box(m,x,y,0,w,h,w)


data = bytearray()
views, accessors, primitives, definitions = [], [], [], []
for i,(name,tint,metal,roughness) in enumerate(materials):
    pbr = dict(baseColorFactor=tint+[1],metallicFactor=metal,roughnessFactor=roughness)
    definition = dict(name=name,pbrMetallicRoughness=pbr)
    if i==0:
        pbr.update(baseColorTexture=dict(index=0),metallicRoughnessTexture=dict(index=2))
        definition.update(normalTexture=dict(index=1,scale=.8),occlusionTexture=dict(index=2))
    definitions.append(definition)
    vertices=groups[i]
    indices=[j+k for j in range(0,len(vertices),4) for k in (0,1,2,0,2,3)]
    start=len(accessors)
    for offset,kind in [(0,'VEC3'),(12,'VEC3'),(24,'VEC2')]:
        accessors.append(dict(bufferView=len(views),byteOffset=offset,componentType=5126,
                              count=len(vertices),type=kind))
    accessors[start].update(min=list(map(min,zip(*vertices)))[:3],max=list(map(max,zip(*vertices)))[:3])
    views.append(dict(buffer=0,byteOffset=len(data),byteLength=len(vertices)*32,byteStride=32))
    for vertex in vertices:
        data.extend(struct.pack('<8f',*vertex))
    accessors.append(dict(bufferView=len(views),componentType=5123,count=len(indices),type='SCALAR'))
    views.append(dict(buffer=0,byteOffset=len(data),byteLength=len(indices)*2))
    data.extend(struct.pack(f'<{len(indices)}H',*indices))
    primitives.append(dict(attributes=dict(POSITION=start,NORMAL=start+1,TEXCOORD_0=start+2),
                           material=i,indices=start+3))
scene=dict(asset=dict(version="2.0"),scene=0,scenes=[dict(nodes=[0])],nodes=[dict(mesh=0)],
           meshes=[dict(primitives=primitives)],materials=definitions,
           textures=[dict(source=i) for i in range(3)],
           images=[dict(uri=name+".png") for name in ("ashlar","relief","orm")],
           buffers=[dict(uri="gate.bin",byteLength=len(data))],bufferViews=views,accessors=accessors)
(ROOT/"gate.bin").write_bytes(data)
(ROOT/"gate.gltf").write_text(json.dumps(scene,indent=2)+"\n")
