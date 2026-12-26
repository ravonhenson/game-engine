"""Bake the Breakers. Each mesh has its own pivot for stepped animation."""
import courtyard as mesh
from courtyard import beam, box, gem, tower_ring, face

mesh.root = mesh.root.parent / 'zine'
mesh.root.mkdir(exist_ok=True)
mesh.palette.update(leather='19171f', pink='ff1259', enamel='00ddea', bone='fff9ee')


def save(name):
    mesh.export(name, mesh.groups)
    mesh.groups.clear()


def plate(mat, points, z, thickness=.03):
    front = [(x,y,z) for x,y in points]
    back = [(x,y,z-thickness) for x,y in points]
    face(mat, *front)
    face(mat, *reversed(back))
    for i in range(len(front)):
        face(mat, front[i-1], back[i-1], back[i], front[i])


# Bent knees, heavy boots and laces.
for side in (-1,1):
    x=side*.32
    z=side*.17
    box('leather',x,.14,z+.08,.39,.27,.57)
    box('steel',x,.16,z+.31,.4,.19,.16)
    beam('leather',(x,.18,z),(x,.68,z),.19,.16)
    beam('mail',(x,.65,z),(x*.54,1.13,0),.16,.22)
    gem('iron',x,.64,z+.11,.21,.21,.18)
    for j in range(3):
        box('bone',x,.31+j*.07,z+.18,.18,.026,.03)
    for j in range(2):
        beam('pink',(x*.9,.79+j*.11,z*.7),(x*.9,.845+j*.11,z*.7),.2)
tower_ring('leather',0,.99,0,.87,.37,.5,8)
tower_ring('iron',0,1.08,0,.15,.42,.42)
box('gold',0,1.16,.42,.26,.135,.04)
box('leather',0,1.16,.45,.14,.065,.02)
for s in (-1,1):
    beam('leather',(s*.46,1.79,0),(s*.65,1.39,.13),.2,.15)
    beam('mail',(s*.65,1.39,.13),(s*.73,1.52,.49),.15,.13)
    gem('iron',s*.73,1.52,.49,.17,.17,.18)
    gem('steel',s*.5,1.82,0,.33,.21,.36)
    for j in range(3):
        a=s*(.38+j*.16)
        beam('bone',(a,1.94,.04),(a*1.28,2.24-j*.065,.04),.095,0,5)
        gem('gold',a,1.83,.31,.045,.045,.045)
beam('bone',(-.28,1.82,.4),(.23,1.24,.37),.025)
for i in range(9):
    gem('silver',.04*i,1.31+.38*(i/8)**2,.42-.012*i,.037,.039,.036)
for y,m in [(1.64,'pink'),(1.49,'gold')]:
    beam(m,(-.24,y,.38),(-.25,y,.445),.077)
tower_ring('pink',0,1.86,0,.19,.46,.35)
plate('pink',[(-.24,1.92),(-.06,1.53),(.32,1.94)],.47)
save('jacket')

# Sallet with a single luminous slit and a barred chin guard.
gem('steel',0,.34,0,.46,.46,.43,9)
tower_ring('iron',0,.05,0,.41,.36,.45,9)
box('leather',0,.365,.35,.77,.22,.22)
box('gold',0,.368,.467,.64,.097,.03)
beam('silver',(-.43,.53,.41),(.43,.48,.41),.055)
for i in range(-2,3):
    beam('bone',(i*.093,.035,.361),(i*.119,.247,.437),.025)
for s in (-1,1):
    beam('gold',(s*.38,.34,0),(s*.49,.34,0),.13)
    for j in range(2):
        beam('silver',(s*.46,.27,j*.084),(s*.46,.1-j*.06,j*.084),.024)
save('helmet')

for i in range(-3,5):
    beam('pink' if i%3 else 'gold',(0,-.1-.019*i*i,-.093*i),
         (.095*i,.72-.042*i*i,-.23*i-.13),.155,0,5)
save('crest')

# Riveted heater shield carrying a broken lightning insignia.
for m,r,z in [('silver',1,.09),('enamel',.90,.11),('leather',.74,.13)]:
    plate(m,[(x*r,y*r) for x,y in [(0,-.87),(.44,-.35),(.52,.57),(0,.72),(-.52,.57),(-.44,-.35)]],z,.12 if r==1 else .02)
plate('gold',[(-.24,-.08),(.04,-.08),(.25,.44),(-.04,.44)],.155)
plate('gold',[(-.17,-.54),(.24,.09),(-.05,.09)],.16)
for s in (-1,1):
    for i in range(4):
        gem('bone',s*(.39+i*.026),-.31+i*.26,.14,.034,.034,.032)
save('shield')

# Axe with a fretboard, tuning keys and split swept blades.
beam('oak',(.19,-.83,0),(-.32,1.38,0),.069)
for i in range(10):
    y=.21+i*.074
    box('bone',-.23*y,y,.066,.137,.019,.016)
for i in range(3):
    box('gold',-.31-i*.02,1.31+i*.096,0,.34,.048,.074)
for s in (-1,1):
    x=-.25
    plate('silver',[(x,.97),(x+s*.43,.76),(x+s*.54,1.31),(x,1.16)][::s],.05,.11)
    plate('pink',[(x,.99),(x+s*.33,.87),(x+s*.42,1.24),(x,1.14)][::s],.07)
gem('gold',-.25,1.05,.08,.14,.13,.09)
save('axe')
