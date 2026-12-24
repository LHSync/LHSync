"""Read-only, 30 s OpenVR check. Never writes poses, a calibration or a live request."""
import math,sys,time
import numpy as np
import openvr as vr

def norm(x):return np.linalg.norm(x,axis=-1)
def tr(x):return x.swapaxes(-1,-2)
def mv(r,p):return (r@p[...,None])[...,0]
def angle(r):return np.degrees(np.arccos(np.clip((np.trace(r,axis1=-2,axis2=-1)-1)/2,-1,1)))
def avgrot(r):
    u,_,v=np.linalg.svd(np.median(r,axis=0))
    return u@np.diag([1,1,np.linalg.det(u@v)])@v
def skew(v):
    x,y,z=v.T
    o=x*0
    return np.stack([o,-z,y,z,o,-x,-y,x,o],axis=-1).reshape(v.shape[:-1]+(3,3))
def exp(v):
    s=max(1e-12,norm(v))
    k=skew(v/s)
    return np.eye(3)+np.sin(s)*k+(1-np.cos(s))*(k@k)
def stats(a):
    return 'n%d med/p90 %.1f/%.1f'% (len(a),*np.percentile(a,[50,90])) if len(a) else 'n0'

def devices(v):
    ids=[v.getTrackedDeviceIndexForControllerRole(vr.TrackedControllerRole_RightHand)]
    for i in range(64):
        if v.isTrackedDeviceConnected(i) and v.getTrackedDeviceClass(i)==vr.TrackedDeviceClass_GenericTracker:
            if v.getStringTrackedDeviceProperty(i,vr.Prop_SerialNumber_String).startswith('LHR-'):ids.append(i)
    if ids[0]>=64 or len(ids)<2:raise RuntimeError('No right controller or tracker')
    return ids,[v.getStringTrackedDeviceProperty(i,vr.Prop_SerialNumber_String)[-5:] for i in ids]

def grab(v,probe):
    ids,names=devices(v)
    def poses():return v.getDeviceToAbsoluteTrackingPose(vr.TrackingUniverseStanding,0,64)
    p=poses()
    print('devices',list(zip(ids,names,[bool(p[i].bPoseIsValid) for i in ids])),flush=True)
    if probe:return
    data=[]
    times=[]
    start=time.perf_counter()
    while (now:=time.perf_counter())-start<30:
        p=poses()
        row=np.full((len(ids),3,4),np.nan)
        for j,i in enumerate(ids):
            if p[i].bPoseIsValid and p[i].bDeviceIsConnected and p[i].eTrackingResult==vr.TrackingResult_Running_OK:
                row[j]=np.asarray(p[i].mDeviceToAbsoluteTracking.m)
        times.append(now-start)
        data.append(row)
        time.sleep(max(.0005,start+len(times)*.01-time.perf_counter()))
    return np.array(times),np.array(data),names

# Tracker -> controller space: R*b + shift = c + C*mount.
# Fit rotation about the local sample centroid rather than the room origin.
def fit(b,c,C,center,kind):
    R=np.eye(3)
    t=np.zeros(3)
    m=np.median(mv(tr(C),b-c),axis=0)
    I=np.broadcast_to(np.eye(3),C.shape)
    for _ in range(8):
        x=(b-center)@R.T
        res=c+C@m-x-center-t
        A=np.concatenate([-skew(x),I,-C],axis=2)[:,:,9-3*kind:]
        w=np.sqrt(np.minimum(1,.018/np.maximum(norm(res),1e-9)))
        d,_,_,s=np.linalg.lstsq((A*w[:,None,None]).reshape(-1,3*kind),(res*w[:,None]).ravel(),rcond=1e-6)
        m+=d[-3:]
        if kind>=2:t+=d[-6:-3]
        if kind==3:R=exp(d[:3])@R
    return R,t,m,s[0]/max(s[-1],1e-12)

def check(times,data,names):
    print('valid fractions',np.isfinite(data[:,:,0,0]).mean(axis=0).round(3))
    scores=[]
    for j in range(1,len(names)):
        for lag in range(-8,11):
            a=np.arange(8,len(times)-11)
            b=a+lag
            ok=np.isfinite(data[a,0,0,0])&np.isfinite(data[b,j,0,0])&(abs(times[b]-times[a]-.01*lag)<.009)
            a,b=a[ok],b[ok]
            if len(a)<150:continue
            u,v=data[a,0],data[b,j]
            C,B=u[:,:,:3],v[:,:,:3]
            q=tr(C)@B
            deg=angle(q@avgrot(q).T)
            d=mv(tr(C),v[:,:,3]-u[:,:,3])
            diff=norm(d-np.median(d,axis=0))
            score=np.percentile(diff+.003*deg,70)+.04*np.median(norm(d))
            scores.append((score,j,lag,a,b))
    if not scores:
        print('insufficient valid simultaneous samples')
        return
    scores.sort(key=lambda t:t[0])
    for j in range(1,len(names)):
        best=next((x for x in scores if x[1]==j),None)
        if best:print('match',names[j],round(best[0],4),'lag ms',best[2]*10)
    _,j,lag,a,h=scores[0]
    print('best',names[j],'lag tracker later ms',lag*10)
    t=times[a]
    c,C=data[a,0,:,3],data[a,0,:,:3]
    b,B=data[h,j,:,3],data[h,j,:,:3]
    center=np.median(b,axis=0)
    I=np.eye(3)
    anchor=avgrot(tr(C)@B)
    print('relative rotation deg',stats(angle(tr(C)@B@anchor.T)))
    print('span m',(np.percentile(c,95,axis=0)-np.percentile(c,5,axis=0)).round(2),'speed-independent center separation mm',stats(norm(c-b)*1000))
    still=np.zeros(len(a),bool)
    ix=np.searchsorted(t,t-.15)
    dt=t-t[ix]
    still=(dt>.12)&(norm(c-c[ix])<.009)&(angle(C@tr(C[ix]))<2)
    for kind in (1,2,3):
        R,d,m,cond=fit(b,c,C,center,kind)
        print('model',kind,'condition %.1f offset_mm %.1f correction_mm'%(cond,norm(m)*1000),(d*1000).round(1),'rotation_deg %.2f'%angle(R),'rotxyz',np.degrees([R[2,1]-R[1,2],R[0,2]-R[2,0],R[1,0]-R[0,1]]).round(2)*.5)
        err=np.zeros(len(t))
        for f in range(4):
            test=(t//2%4)==f
            if not test.any():continue
            if (~test).sum()<90:return
            Q,z,y,_=fit(b[~test],c[~test],C[~test],center,kind)
            err[test]=norm((b[test]-center)@Q.T+center+z-c[test]-C[test]@y)*1000
        print('CV mm',stats(err),'still',stats(err[still]),'motion',stats(err[~still]),'low<.8m',stats(err[c[:,1]<.8]))
        if kind==3:
            delta=(b-center)@R.T+center+d-c-C@m
            for k in range(0,30,5):
                keep=(t>=k)&(t<k+5)
                if keep.sum()>20:print('block s',k,'median error vector mm',np.round(np.median(delta[keep],axis=0)*1000,1),'heldout',stats(err[keep]))
            for testlag in [0,lag]:
                ok=np.isfinite(data[a+testlag,j,0,0])
                u=data[a[ok]+testlag,j,:,3]
                e=norm((u-center)@R.T+center+d-c[ok]-C[ok]@m)*1000
                print('same fit at lag ms',testlag*10,'moving',stats(e[~still[ok]]))

if __name__=='__main__':
    v=vr.init(vr.VRApplication_Background)
    try: result=grab(v,'--probe' in sys.argv)
    finally: vr.shutdown()
    if result is not None:check(*result)
