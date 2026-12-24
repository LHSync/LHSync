"""15 s stationary reprojection check. No recording. Only aggregate deviations are printed."""
import collections
import json
import math
import socket
import sys
import time

import openvr as vr
import numpy as np


def distort(x,y,lens):
    r=math.hypot(x,y)
    th=math.atan(r)
    q=0.
    for k in reversed(lens['k']):
        q=(q+k)*th*th
    s=th*(1+q)/r if r>1e-12 else 1.
    x*=s
    y*=s
    a,b=lens['p']
    r2=x*x+y*y
    d=2*(x*a+y*b)
    return np.array([x*(1+d)+r2*a,y*(1+d)+r2*b])


def unproject(uv,lens):
    target=(uv-lens['c'])/lens['f']
    r=np.linalg.norm(target)
    xy=target*(math.tan(min(1.5,r))/r if r else 1)
    for _ in range(10):
        x,y=xy
        pred=distort(x,y,lens)
        if np.linalg.norm(pred-target)<1e-8: break
        jac=np.column_stack([distort(x+1e-6,y,lens)-pred,distort(x,y+1e-6,lens)-pred])*1e6
        if abs(np.linalg.det(jac))<1e-12:return None
        xy-=np.linalg.solve(jac,pred-target)
    if np.linalg.norm(distort(*xy,lens)-target)>1e-5:return None
    d=np.array([xy[0],xy[1],1])
    return d/np.linalg.norm(d)


def check(v,host):
    stations=[i for i in range(64) if v.getTrackedDeviceClass(i)==vr.TrackedDeviceClass_TrackingReference]
    print('base indices',stations)
    if len(stations)!=3: return
    hit=collections.defaultdict(list)
    expected=collections.Counter()
    counts=collections.Counter()
    total=collections.Counter()
    moving=collections.deque()
    with socket.create_connection((host,47280),timeout=2) as sock,sock.makefile('rb') as f:
        if not f.readline(4096).startswith(b'H QuestLHSync 1 '):return
        header=f.readline(4096).split()
        assert header[0]==b'C' and 0<int(header[1])<65536
        cams={c['id']:c for c in json.loads(f.read(int(header[1])))['cameras']}
        start=ping=time.perf_counter()
        while time.perf_counter()-start<15:
            if time.perf_counter()>=ping:
                sock.sendall(('P 2 %d\n'%time.perf_counter_ns()).encode())
                ping=time.perf_counter()+1
            row=f.readline(8192)
            if not row: break
            if row.startswith(b'G '):
                t,w=map(int,row.split()[1:])
                moving.append((t,w))
                while moving and t-moving[0][0]>120000:moving.popleft()
            if not row.startswith(b'F '):continue
            c,k,t,mean,n,*spots=map(int,row.split()[1:])
            total[c]+=1
            if len(moving)<18 or abs(t-moving[-1][0])>30000 or max(w for _,w in moving)>4500:continue
            poses=v.getDeviceToAbsoluteTrackingPose(vr.TrackingUniverseStanding,0,64)
            if not poses[0].bPoseIsValid:continue
            if not any(p.bPoseIsValid and v.getTrackedDeviceClass(i)==vr.TrackedDeviceClass_GenericTracker
                       for i,p in enumerate(poses)):continue
            counts[c]+=1
            head=np.array(poses[0].mDeviceToAbsoluteTracking.m,dtype=float)
            cam=cams[c]
            ext=np.array(cam['head_from_camera']).reshape(3,4)
            r=head[:,:3]@ext[:,:3]
            origin=head[:,3]+head[:,:3]@ext[:,3]
            lens=cam['lens']
            dirs=[]
            for j in range(0,len(spots)-3,4):
                if spots[j+2]>400:continue
                ray=unproject(np.array(spots[j:j+2])/10-.5,lens)
                if ray is not None:dirs.append((ray,spots[j+3]))
            for i in stations:
                if not poses[i].bPoseIsValid: continue
                pos=np.array(poses[i].mDeviceToAbsoluteTracking.m,dtype=float)[:,3]
                d=r.T@(pos-origin)
                if d[2]<=0:continue
                px=distort(*(d[:2]/d[2]),lens)*lens['f']+lens['c']
                if not (4<px[0]<636 and 4<px[1]<476):continue
                expected[c,i]+=1
                dist=np.linalg.norm(d)
                d/=dist
                if not dirs:continue
                ray,peak=max(dirs,key=lambda pair:pair[0]@d)
                angle=math.degrees(math.acos(np.clip(ray@d,-1,1)))
                if angle<=5:
                    hit[c,i].append([angle,1000*dist*math.sin(math.radians(angle)),peak])
    print('frame counts',dict(total),'quiet',dict(counts))
    for c in sorted(cams):
        for i in stations+[None]:
            n=sum(expected[c,k] for k in stations if i in (None,k))
            rows=[p for k in stations if i in (None,k) for p in hit[c,k]]
            if not n and i is not None:continue
            print('camera',c,'station',i,'expected',n,'near5deg',len(rows),end=' ')
            if rows:
                a,mm,b=np.array(rows).T
                print('within0.5',sum(a<=.5),'bright',sum(b>=250),'med_deg %.3f p90 %.3f lateral_mm %.1f'%(np.median(a),np.percentile(a,90),np.median(mm)))
            else:print()


if __name__=='__main__':
    v=vr.init(vr.VRApplication_Background)
    try: check(v,sys.argv[1])
    finally: vr.shutdown()
