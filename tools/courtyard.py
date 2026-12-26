"""Bake the original Windward Gate diorama into indexed glTF color batches."""
from collections import defaultdict
from math import cos, sin, pi, tau, sqrt, hypot
import json
from pathlib import Path
import random
import struct

rng = random.Random(37)
root = Path(__file__).resolve().parents[1] / "assets" / "windward"
root.mkdir(exist_ok=True)
groups = defaultdict(list)
palette = dict(
    shell="f6db9c", sandstone="d8a674", chalk="fff2bd", brick="ab7060", slate="384268",
    roof="235282", glaze="34759f", flag="16b7b1", pine="135459", fir="21786a", needle="49a465",
    grass="88ba45", lime="b0d644", fern="549340", hay="e2d24e", cloud="fffffd",
    path="d89553", sand="eab769", rust="b4754c", rock="777580", bark="673642",
    ridge="39829c", hill="4aaf87", snow="def7ee", sun="ffef98",
    iron="242641", mail="566485", steel="a4c6e3", silver="e4f3ff", brass="ffae27",
    red="e43526", wine="952537", blue="008ea6", navy="145174", oak="83402d",
    plume="ff5842", aqua="23e4cb", boot="3f2938", gold="ffcc38", linen="fff4ca")
origin = (0,0,0)
yaw = 0
scale = 1


def transform(v):
    x,y,z = v
    return (origin[0]+scale*(x*cos(yaw)+z*sin(yaw)),origin[1]+y*scale,
            origin[2]+scale*(z*cos(yaw)-x*sin(yaw)))


def sub(a,b):
    return tuple(x-y for x,y in zip(a,b))


def cross(a,b):
    return tuple(a[i-2]*b[i-1]-a[i-1]*b[i-2] for i in range(3))


def unit(a):
    length = hypot(*a)
    return tuple(v/length for v in a)


def face(mat, *points, center=None):
    # Wind the polygons outwards, and give each face a constant normal.
    pts=[transform(p) for p in points]
    for i in range(1,len(pts)-1):
        a,b,c=pts[0],pts[i],pts[i+1]
        n=cross(sub(b,a),sub(c,a))
        if hypot(*n)<1e-8:
            continue
        if center and sum(x*y for x,y in zip(sub(a,transform(center)),n))<0:
            b,c=c,b
            n=tuple(-x for x in n)
        n=unit(n)
        groups[mat].extend([(*p,*n,0,0) for p in (a,b,c)])


def box(mat, x,y,z, w,h,d):
    center=x,y,z
    for axis in range(3):
        for sign in (-1,1):
            corners=[]
            for a,b in ((-1,-1),(1,-1),(1,1),(-1,1)):
                p=[0]*3
                p[axis],p[(axis+1)%3],p[(axis+2)%3]=sign,a*sign,b
                corners.append(tuple(c+v*t/2 for c,v,t in zip(center,(w,h,d),p)))
            face(mat,*corners,center=center)


def beam(mat,a,b,r,R=None,count=7):
    if R is None:
        R=r
    axis=unit(sub(b,a))
    u=unit(cross(axis,(0,0,1) if abs(axis[2])<.98 else (1,0,0)))
    v=cross(axis,u)
    center=tuple((x+y)*.5 for x,y in zip(a,b))
    def ring(p,radius):
        return [tuple(c+radius*(i*cos(t*tau/count)+j*sin(t*tau/count))
                      for c,i,j in zip(p,u,v)) for t in range(count)]
    low,high=ring(a,r),ring(b,R)
    for j in range(count):
        face(mat,low[j-1],low[j],high[j],high[j-1],center=center)
    face(mat,*low,center=center)
    face(mat,*high,center=center)


def tower_ring(m,x,y,z,h,r,R=None,n=12):
    beam(m,(x,y,z),(x,y+h,z),r,R,n)


def gem(m,x,y,z,w,h,d,n=7):
    center=x,y,z
    rings=[]
    for j,lat in enumerate((-pi/2,-.45,.45,pi/2)):
        rings.append([(x+w*cos(lat)*cos(tau*(i+j*.4)/n),y+h*sin(lat),
                       z+d*cos(lat)*sin(tau*(i+j*.4)/n)) for i in range(n)])
    for low,high in zip(rings,rings[1:]):
        for j in range(n):
            face(m,low[j-1],low[j],high[j],high[j-1],center=center)


def pennant(x,y,z,size):
    tower_ring('bark',x,y,z,size*1.25,.035)
    gem('gold',x,y+size*1.25,z,.08,.11,.08)
    for j in range(4):
        def point(u,v):
            return x+size*u,y+size*(1.2-.17*u-v*.55*(1-u/1.45)),z+size*.14*sin(5*u)
        a,b=.35*j,.35*(j+1)
        face('flag',point(a,1),point(b,1),point(b,0),point(a,0))


def banner(x,y,z,w):
    box('gold',x,y,z,1.32*w,.07,.08)
    for j in range(8):
        def p(t,v):
            return x+w*(t-.5),y-w*v,z+.08*sin(t*8)+.03
        a,b=j/8,(j+1)/8
        face('blue',p(a,2.3-abs(a-.5)),p(b,2.3-abs(b-.5)),p(b,0),p(a,0))
    for s in [-1,1]:
        box('gold',x+s*w*.43,y-.9*w,z+.13,.032*w,1.78*w,.028)
    for m,k,off in [('gold',.32,.16),('blue',.2,.17),('linen',.105,.18)]:
        face(m,(x-w*k,y-w,z+off),(x,y-(1+k*1.6)*w,z+off),
             (x+w*k,y-w,z+off),(x,y-(1-k*1.6)*w,z+off))


def tower(x,z,h,r,roof=True):
    tower_ring('shell',x,0,z,h,r*1.1,r)
    for y,k,t,m in [(.02,1.18,.55,'sandstone'),(.57,1.16,.14,'chalk'),
                    (h*.53,1.085,.14,'sandstone'),(h-.8,1.05,.32,'sandstone'),
                    (h-.48,1.24,.18,'chalk'),(h-.31,1.21,.42,'shell')]:
        tower_ring(m,x,y,z,t,r*k)
    for j in range(12):
        a=(j+.5)*tau/12
        X,Z=x+sin(a)*r,z+cos(a)*r
        if j%2==0:
            box('slate',X,h-1.71,Z,.17,.75,.17)
        box('sandstone',X*1.05-x*.05,h-.8,Z*1.05-z*.05,.23,.45,.23)
        if not roof:
            box('shell',X,h+.29,Z,.41,.56,.41)
    if roof:
        tower_ring('slate',x,h+.07,z,.15,r*1.33,r*1.31)
        tower_ring('glaze',x,h+.22,z,.72*r,r*1.36,r*.83)
        tower_ring('roof',x,h+.22+.69*r,z,1.7*r,r*.92,.035)
        tower_ring('gold',x,h+.22+2.22*r,z,.3,.105,.035)
        pennant(x,h+.22+2.39*r,z,.96)


# Compact infantry silhouettes with flared helmets, visors and asymmetric equipment.
def guard(side,pose):
    coat,dark,bright=('red','wine','plume') if side<0 else ('blue','navy','aqua')
    for s in [-1,1]:
        z=s*pose
        beam('iron',(s*.145,.58,0),(s*.21,.15,z),.107)
        box('boot',s*.21,.116,z+.03,.24,.23,.32)
        tower_ring('boot',s*.21,.215,z,.088,.134)
        gem('steel',s*.183,.339,z,.112,.097,.126)
    tower_ring(dark,0,.415,0,.155,.385,.344,8)
    tower_ring(coat,0,.475,0,.48,.385,.28,8)
    tower_ring('boot',0,.7,0,.098,.34,.334,8)
    box('brass',0,.75,.316,.133,.12,.048)
    tower_ring('mail',0,.84,0,.364,.302,.368,8)
    tower_ring(coat,0,1.15,0,.145,.39,.27,8)
    for s in [-1,1]:
        beam(dark,(s*.37,1.094,0),(s*.49,.832,.174),.122)
        gem('steel',s*.37,1.115,0,.215,.18,.23)
        gem('boot',s*.49,.853,.237,.133,.13,.142)
    tower_ring('iron',0,1.277,0,.295,.305,.335,10)
    tower_ring('steel',0,1.3,0,.095,.32,.342,10)
    tower_ring('mail',0,1.48,0,.066,.387,.382,10)
    tower_ring('steel',0,1.536,0,.187,.342,.27,10)
    tower_ring('silver',0,1.723,0,.104,.27,.085,10)
    box('brass',0,1.469,.344,.064,.251,.045)
    for s in [-1,1]:
        box('linen',s*.124,1.444,.318,.047,.061,.03)
    tower_ring('gold',0,1.797,0,.097,.088)
    beam(bright,(0,1.865,0),(0,2.12,-.228),.063,.14,6)
    beam(coat,(0,2.12,-.228),(0,1.80,-.66),.144,.023,6)
    # Shield rim, enamel and heraldry.
    for m,k,z in [('brass',1,.453),(coat,.87,.465)]:
        x=-.395
        pts=[(x+u*k,.89+v*k,z) for u,v in [(-.32,.29),(-.27,-.17),(0,-.445),(.27,-.17),(.32,.29),(0,.392)]]
        face(m,*pts)
    for m,k,z in [('linen',.17,.473),(dark,.094,.481),('gold',.047,.489)]:
        face(m,(x-k,.893,z),(x,.893-1.4*k,z),(x+k,.893,z),(x,.893+1.4*k,z))
    # Turn the weapon outward, clear of the visor.
    beam('brass',(.406,.96,.287),(.81,.826,.287),.042)
    beam('silver',(.603,.887,.287),(.89,1.728,.287),.082,.049,4)
    beam('silver',(.89,1.728,.287),(.954,1.917,.287),.049,0,4)


def export(name, groups):
    data=bytearray()
    views,accessors,primitives,materials=[],[],[],[]
    for m,vertices in groups.items():
        raw=bytes.fromhex(palette[m])
        base=[(c/255)**2.2 for c in raw]+[1.]
        metallic=.82 if m in ('brass','gold','silver','steel','mail','iron') else 0
        materials.append(dict(name=m,pbrMetallicRoughness=dict(baseColorFactor=base,
                              metallicFactor=metallic,roughnessFactor=.32 if metallic else .82)))
        table={}
        indices=[]
        for v in vertices:
            indices.append(table.setdefault(v,len(table)))
        start=len(accessors)
        for offset,kind in [(0,'VEC3'),(12,'VEC3'),(24,'VEC2')]:
            accessors.append(dict(bufferView=len(views),byteOffset=offset,componentType=5126,
                                  count=len(table),type=kind))
        accessors[start].update(min=list(map(min,zip(*table)))[:3],max=list(map(max,zip(*table)))[:3])
        views.append(dict(buffer=0,byteOffset=len(data),byteLength=len(table)*32,byteStride=32))
        for v in table:
            data.extend(struct.pack('<8f',*v))
        accessors.append(dict(bufferView=len(views),componentType=5125,count=len(indices),type='SCALAR'))
        views.append(dict(buffer=0,byteOffset=len(data),byteLength=len(indices)*4))
        data.extend(struct.pack(f'<{len(indices)}I',*indices))
        primitives.append(dict(attributes=dict(POSITION=start,NORMAL=start+1,TEXCOORD_0=start+2),
                               material=len(materials)-1,indices=start+3))
    scene=dict(asset=dict(version="2.0"),scene=0,scenes=[dict(nodes=[0])],nodes=[dict(mesh=0)],
               meshes=[dict(primitives=primitives)],materials=materials,
               buffers=[dict(uri=f"{name}.bin",byteLength=len(data))],bufferViews=views,accessors=accessors)
    (root/f"{name}.bin").write_bytes(data)
    (root/f"{name}.gltf").write_text(json.dumps(scene,indent=2)+"\n")


if __name__ == "__main__":
    # Distant cloud banks and folded ridgelines.
    for j in range(8):
        x=(-1 if j%2 else 1)*rng.uniform(15,44)
        y=rng.uniform(10,22)
        for k in range(5):
            gem('cloud',x+k*2.45,y+rng.uniform(-.4,.4),-29,4.3,1+(2-abs(k-2))*1.45,3,9)
    for j in range(-7,8):
        x=j*5.5
        h=rng.uniform(9,17)
        tower_ring('ridge',x,-3,-24,h,10,0,7)
        tower_ring('snow',x,h*.8-3,-24,h*.2,2.025,0,7)
        gem('hill',x,0,-16,10,rng.uniform(3,7),8)

    # Two staggered curtains, a deep gate recess and blue tiled castle roofs.
    for s in [-1,1]:
        box('shell',s*7.9,1.96,-6.7,11.8,4,1.55)
        box('sandstone',s*7.9,3.68,-6.7,11.9,.19,1.87)
        for i in range(12):
            box('shell',s*(2.4+i),4.23,-6.7,.59,.65,1.6)
        tower(s*4.25,-5.8,6.4,1.18)
        tower(s*9,-7.5,5.25,1.28,False)
        tower(s*2.15,-10.7,7.85,.85)
        box('sandstone',s*2.56,1.64,-5.86,1.45,3.3,1.55)
        banner(s*4.25,5.87,-4.46,1.12)
        banner(s*7.01,3.7,-5.71,.83)
        for j in range(6):
            box('chalk',s*2.07,j*.45+.225,-4.99,.55,.436,.58)
        for i in range(32):
            x=rng.uniform(2.42,11)
            box('sandstone',s*x,rng.uniform(.6,3.4),-5.894,.37,.19,.08)
    # Fill the spandrels up to the parapet, leaving the inner arch unobstructed.
    for i in range(28):
        u,v=pi*i/28,pi*(i+1)/28
        x,y=1.82*cos(u),1.82*cos(v)
        face('shell',(x,2.68+1.82*sin(u),-5.1),(x,5.6,-5.1),
             (y,5.6,-5.1),(y,2.68+1.82*sin(v),-5.1))
    box('shell',0,5.05,-6,6.5,1.14,1.7)
    box('sandstone',0,5.54,-6,6.7,.19,2)
    for j in range(-3,4):
        box('shell',j*.92,6,-6,.54,.58,1.66)
    box('iron',0,2.3,-6.94,4,4.6,.2)
    for i in range(-7,8):
        x=i*.25
        h=2.66+sqrt(1.85**2-x*x)
        box('oak',x,h/2,-6.66,.244,h,.26)
        beam('iron',(x,h+.06,-5.43),(x,h-.68,-5.43),.075,.067,5)
        beam('iron',(x,h-.68,-5.43),(x,h-.92,-5.43),.105,0,5)
    for y in [.53,1.67,2.47]:
        box('iron',0,y,-6.48,3.74,.105,.11)
        for i in range(-5,6):
            box('brass',.31*i,y,-6.413,.05,.05,.025)
    for side in [-1,1]:
        box('iron',side*.055,2.2,-6.457,.09,4.4,.14)
        gem('brass',side*.37,1.34,-6.37,.094,.126,.06)
        for i in range(6):
            box('sandstone',side*2.71,.43+.81*i,-5.07,.39,.205,.047)
    for j in range(19):
        def arch(t,r):
            return (cos(t)*r,2.68+sin(t)*r,-4.66)
        a,b=pi*(j+.012)/19,pi*(j+.988)/19
        face('chalk' if j%3 else 'shell',arch(a,1.8),arch(a,2.36),arch(b,2.36),arch(b,1.8))
        face('sandstone',arch(a,2.36),arch(a,2.49),arch(b,2.49),arch(b,2.36))
    gem('gold',0,4.85,-4.56,.32,.48,.13,5)

    # Meadow, path and evergreen clusters.
    box('grass',0,-.16,0,56,.3,40)
    for i in range(29):
        z=i*.65-7.3
        w=1.98+max(z+5,0)*.13
        box('path',0,-.043,z,w*2+rng.uniform(-.25,.25),.093,.66)
        for s in [-1,1]:
            for j in range(3):
                gem('sand',s*(w-.24+rng.uniform(-.42,.35)),.012,z+rng.uniform(-.3,.3),.32,.016,.14)
    for i in range(135):
        z=rng.uniform(-5,8)
        gem(rng.choice(['sand','rust']),rng.uniform(-2,2),.009,z,rng.uniform(.05,.31),.012,.07,5)
    for s in [-1,1]:
        for j in range(19):
            x=s*rng.uniform(5.75,15)
            z=rng.uniform(-5,3)
            h=rng.uniform(2.2,6.3)
            tower_ring('bark',x,0,z,1.5,.17,.115,6)
            for tier,m in enumerate(['pine','fir','needle']):
                tower_ring(m,x,h*(.12+tier*.21),z,.45*h,h*(.245-.044*tier),0,7)
        for j in range(40):
            x=s*rng.uniform(3.4,10)
            gem('fern',x,.14,rng.uniform(-4,4),.66,.5,.59,5)
        for j in range(540):
            z=rng.uniform(-4.4,7.9)
            x=s*rng.uniform(1.9+(z+5)*.114,7)
            h=rng.uniform(.07,.28)
            for k in [-1,0,1]:
                face(rng.choice(['lime','fern','hay','grass']),(x-.055,0,z),(x+.055,0,z),
                     (x+.122*k,h*rng.uniform(.65,1.25),z+.04))
            if j%7==0:
                gem(rng.choice(['linen','gold','plume']),x,h,z,.065,.06,.05,5)

    # Standard poles and forked silk, each marked with the faction diamond.
    for side in [-1,1]:
        x,z=side*3.52,2.21
        mat,hi=('red','plume') if side<0 else ('blue','aqua')
        beam('boot',(x,0,z),(x,4.41,z),.046)
        beam('gold',(x,4.4,z),(x,4.73,z),.084,0)
        for y in [3.11,4.32]:
            tower_ring('brass',x,y,z,.085,.068)
        def flag(u,v):
            return (x+side*u,4.34-v+.095*sin(4*u),z+.18*sin(3*u))
        for j in range(12):
            a,b=j/8,(j+1)/8
            for low,high,color in [(0,.07,'gold'),(.07,.58,mat),(.58,1.12,mat),(1.12,1.19,'gold')]:
                def edge(t,h):
                    cut=max(0.,t-1.03)*(1.-abs(h-.58)/.61)
                    return flag(t-cut,h)
                face(color,edge(a,low),edge(a,high),edge(b,high),edge(b,low))
        for m,k,offset in [('linen',.4,.21),(hi,.255,.23),('gold',.12,.25)]:
            x0=x+side*.55
            face(m,(x0-k*.72,3.79,z+offset),(x0,3.79-k,z+offset),
                 (x0+k*.72,3.79,z+offset),(x0,3.79+k,z+offset))

    landscape=groups
    groups=defaultdict(list)
    for side in [-1,1]:
        for row in range(3):
            for j in range(3+row):
                origin=(side*(1.52+j*1.38+row*.07),.01,3.72-row*2.15-.49*j+rng.uniform(-.14,.14))
                yaw=-side*(.89+rng.uniform(-.22,.22))
                scale=(1.12 if j==0 and row==0 else .91)*rng.uniform(.94,1.065)
                guard(side,rng.uniform(-.16,.16))

    export("courtyard",landscape)
    export("guard",groups)
