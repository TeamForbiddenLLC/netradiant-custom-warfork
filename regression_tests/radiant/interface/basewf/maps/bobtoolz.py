#!/usr/bin/env python3
"""Writes bobtoolz.map and bobtoolz.bsp, which are used by the plugin-bobtoolz*.txt scripts."""
import os
import struct

out=os.path.join( os.path.dirname( os.path.abspath( __file__ ) ), 'bobtoolz' )
T='blx_grey/blx_grey_wall_2b'
def face(a,b,c,t=T,detail=0): return ' '.join('( %g %g %g )'%tuple(p) for p in (a,b,c))+' %s 0 0 0 0.5 0.5 %d 0 0'%(t,detail)
def box(x0,y0,z0,x1,y1,z1,t=T,detail=0,extra=()):
    f=[((x0,y0,z0),(x0,y1,z0),(x0,y0,z1)),((x1,y0,z0),(x1,y0,z1),(x1,y1,z0)),((x0,y0,z0),(x0,y0,z1),(x1,y0,z0)),
       ((x0,y1,z0),(x1,y1,z0),(x0,y1,z1)),((x0,y0,z0),(x1,y0,z0),(x0,y1,z0)),((x0,y0,z1),(x0,y1,z1),(x1,y0,z1))]
    f=[face(*p,t,detail) for p in f]
    for i in extra: f.append(f[i])
    return '{\n'+'\n'.join(f)+'\n}\n'
def wedge(p,q,r,z): # triangle p q r clockwise seen from above, flat bottom at -16, heights z
    top=[(p[0],p[1],z[0]),(q[0],q[1],z[1]),(r[0],r[1],z[2])]
    bot=[(a[0],a[1],-16) for a in top]
    f=[face(top[0],top[1],top[2],'common/terrain',0x8000000)]
    f.append(face(bot[2],bot[1],bot[0],'common/caulk',0x8000000))
    for i in range(3):
        a,b=i,(i+1)%3
        f.append(face(top[b],top[a],bot[a],'common/caulk',0x8000000))
    return '{\n'+'\n'.join(f)+'\n}\n'
def patch(x0,y0,w,h,n,m,z=32,t=T):
    s='{\npatchDef2\n{\n%s\n( %d %d 0 0 0 )\n(\n'%(t,n,m)
    for i in range(n):
        s+='( '+' '.join('( %g %g %g %g %g )'%(x0+w*i/(n-1),y0+h*j/(m-1),z+(16 if i%2 else 0),i/2,j/2) for j in range(m))+' )\n'
    return s+')\n}\n}\n'
def ent(keys,body=''): return '{\n'+''.join('"%s" "%s"\n'%k for k in keys)+body+'}\n'
w=box(-448,320,0,-320,448,64)+box(-256,320,0,-192,384,64)+box(-256,320,0,-192,384,64)
w+=box(-128,320,0,-64,384,64)+box(-96,352,0,-32,416,64)+box(16,320,0,48,352,64)+box(40,340,0,60,360,64,T,0x8000000)
w+=box(96,320,0,224,336,128)+box(256,256,0,448,448,256)+box(-32,440,0,32,460,64,T,0,(1,1,3))
w+=wedge((-448,64),(-448,128),(-384,128),(0,16,0))+wedge((-448,64),(-384,128),(-384,64),(0,0,8))
w+=patch(-256,64,64,64,3,3)+patch(-192,64,64,64,3,3)+patch(-64,64,128,128,5,5)
m=ent([('classname','worldspawn')],w)
m+=ent([('classname','func_group')],box(128,64,0,160,96,32)+box(192,64,0,224,96,32))
m+=ent([('classname','trigger_push'),('target','apex')],box(-448,-128,0,-384,-64,32,'common/trigger'))
m+=ent([('classname','target_position'),('targetname','apex'),('origin','-200 -96 256')])
m+=ent([('classname','info_train_spline_main'),('targetname','s0'),('target','s1'),('control','c0'),('origin','0 -128 32')])
m+=ent([('classname','info_train_spline_main'),('targetname','s1'),('origin','192 -128 32')])
m+=ent([('classname','info_train_spline_control'),('targetname','c0'),('origin','96 32 128')])
m+=ent([('classname','light'),('origin','280 300 400'),('light','300')])
m+=ent([('classname','info_player_deathmatch'),('origin','0 0 32')])
open(out+'.map','w').write(m)

# smallest .bsp for the vis viewer: rooms side by side, room i sees those up to i
N=24; X0,W,Y0,Y1,Z1=-240,20,-448,-256,128
planes=[];
def plane(n,d):
    planes.append((*n,d)); planes.append((*[-v for v in n],-d)); return len(planes)-2
nodes=[]
def leaf(i): return -(i+1)
k=0
outer=[((1,0,0),X0,1),((1,0,0),X0+N*W,0),((0,1,0),Y0,1),((0,1,0),Y1,0),((0,0,1),0,1),((0,0,1),Z1,0)]
for n,d,inside in outer:
    p=plane(n,d); nxt=len(nodes)+1
    nodes.append((p,(nxt,leaf(0)) if inside else (leaf(0),nxt)))
for i in range(1,N):
    p=plane((1,0,0),X0+i*W)
    nodes.append((p,(len(nodes)+1 if i<N-1 else leaf(N),leaf(i))))
verts=[];idx=[];surfs=[];leafsurfs=[];leafs=[(-1,0,0,0)]
def surf(kind,shader,pts,ind,pw=0,ph=0):
    surfs.append((shader,-1,kind,len(verts),len(pts),len(idx),len(ind),pw,ph)); verts.extend(pts); idx.extend(ind); return len(surfs)-1
for i in range(1,N+1):
    a=X0+(i-1)*W+2; b=a+W-4; first=len(leafsurfs)
    leafsurfs.append(surf(1,i%5,[(a,Y0+2,4),(a,Y1-2,4),(b,Y1-2,4),(b,Y0+2,4)],[0,1,2,0,2,3]))
    if i%4==0: leafsurfs.append(surf(3,7,[(a,Y1-4,8),(a,Y1-4,120),(b,Y1-4,120),(b,Y1-4,8)],[0,1,2,0,2,3]))
    if i%5==0: leafsurfs.append(surf(2,8,[(a+(b-a)*x/2,Y0+8+40*y,40+(60 if x==1 else 0)) for y in range(3) for x in range(3)],[],3,3))
    leafs.append((i-1,0,first,len(leafsurfs)-first))
vis=struct.pack('<ii',N,8)+b''.join(struct.pack('<Q',(1<<(i+1))-1) for i in range(N))
L=[b'']*17
L[2]=b''.join(struct.pack('<4f',*p) for p in planes)
L[3]=b''.join(struct.pack('<9i',p,*c,*([0]*6)) for p,c in nodes)
L[4]=b''.join(struct.pack('<12i',c,a,*([0]*6),f,n,0,0) for c,a,f,n in leafs)
L[5]=struct.pack('<%di'%len(leafsurfs),*leafsurfs)
L[10]=b''.join(struct.pack('<10f4B',*v,0,0,0,0,0,0,1,255,255,255,255) for v in verts)
L[11]=struct.pack('<%di'%len(idx),*idx)
L[13]=b''.join(struct.pack('<12i12f2i',*s[:7],0,0,0,0,0,*([0]*12),*s[7:]) for s in surfs)
L[16]=vis
o=8+17*8; h=b'IBSP'+struct.pack('<i',46)
for l in L: h+=struct.pack('<ii',o if l else 0,len(l)); o+=len(l)
open(out+'.bsp','wb').write(h+b''.join(L))
