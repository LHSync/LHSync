"""PICO3 rigid and PICO4 height-dependent corrections in Lighthouse metres."""
from dataclasses import dataclass
import numpy as np
from pico_calibrate import norm

HZ, STAGE, PAUSE, REST = 50, 30, 10, 5
SECONDS=2*STAGE

class NoImprovement(ValueError):
    def __init__(self,lines=()):
        super().__init__('\n'.join(['Нет надёжного улучшения. Текущее совмещение сохранено.',*lines]))

def read_profile(path,legacy=False):
    # The driver has already selected this room. Do not silently
    # compare against zero if the profile on disk cannot be read.
    lines=path.read_text(encoding='ascii').splitlines()
    rows={'PICO3':3,'PICO4':6}.get(lines[0].split()[0],5)
    start=0 if legacy else 1
    q=np.loadtxt(lines[start:start+rows])
    if q.shape!=(rows,3) or not np.isfinite(q).all():
        raise NoImprovement()
    return q

def rotation(w):
    x,y,z=w
    K=np.array([[0,-z,y],[z,0,-x],[-y,x,0]])
    a=norm(w)
    return np.eye(3)+np.sinc(a/np.pi)*K+.5*np.sinc(a/(2*np.pi))**2*(K@K)

def lower_weight(a,plane):
    up,band=plane
    h=a@up+band[0]
    u=np.clip((band[2]-h)/(band[2]-band[1]),0.,1.)
    return u*u*(3.-2.*u)

def correction(a,q):
    if q is None:
        return np.zeros_like(a)
    if len(q) in (3,6):
        delta=(a-q[0])@(rotation(q[1])-np.eye(3)).T+q[2]
        if len(q)==6:
            delta+=lower_weight(a,q[4:])[:,None]*q[3]
        limit=.120
    else:
        delta=(a-q[0])@q[1:4]+q[4]
        limit=.035
    return delta*np.minimum(1,limit/np.maximum(norm(delta),1e-10))[:,None]

@dataclass
class Observations:
    a: np.ndarray
    rot: np.ndarray
    y: np.ndarray
    low: np.ndarray
    still: np.ndarray
    test: np.ndarray
    weight: np.ndarray
    coverage: float
    plane: object = None
    upper: object = None

def observe(c,b,ok,a,rot,y,low,plane=None):
    # Both devices must stay inside the window for 200 ms. Never bridge
    # invalid frames or classify a return to the same point as a pause.
    idx=np.flatnonzero(ok)
    window=idx[:,None]+np.arange(-5,6)
    valid=(window[:,0]>=0)&(window[:,-1]<len(ok))
    valid&=window[:,0]//(HZ*STAGE)==window[:,-1]//(HZ*STAGE)
    window=window.clip(0,len(ok)-1)
    still=valid&ok[window].all(1)
    weight=np.ones(len(idx))
    for poses in (c,b):
        delta=poses[window]-poses[idx,None]
        distance=norm(delta[:,:,:,3]).max(1)
        turn=np.linalg.norm(delta[:,:,:,:3],axis=(2,3)).max(1)
        # Repeated identical packets for an entire window are not independent evidence.
        still&=(distance<.010)&(turn<.055)&((distance+turn)>1e-8)
        speed=np.nan_to_num(distance/.055+turn/.32,nan=4.)
        weight=np.minimum(weight,1/(1+speed**2))
    weight=np.where(still,2.,np.maximum(.12,weight))
    # Hold out whole seconds in each stage, including the last two seconds.
    sec=idx//HZ%STAGE
    test=np.where(sec<STAGE-REST,sec%4==2,sec>=STAGE-2)
    upper=lower_weight(a,plane)==0 if plane is not None else None
    return Observations(a,rot,y,low,still,test,weight,ok.mean(),plane,upper)

def fit(blocks,center,angular_penalty,favor_low=False,zones=False):
    # Model: correction(a) - controller_rotation @ mount = controller - a.
    # Fit one common transform and an independent physical mount per hand.
    matrices=[]
    targets=[]
    weights=[]
    points=[]
    start=9 if zones else 6
    for j,b in enumerate(blocks):
        m=~b.test
        r=b.a[m]-center
        A=np.zeros((len(r),3,start+3*len(blocks)))
        A[:,:,:3]=np.cross(np.eye(3),r[:,None,:]).transpose(0,2,1)
        A[:,:,3:6]=np.eye(3)
        if zones:
            A[:,:,6:9]=lower_weight(b.a[m],b.plane)[:,None,None]*np.eye(3)
        A[:,:,start+3*j:start+3*j+3]=-b.rot[m]
        matrices.append(A)
        targets.append(b.y[m])
        weight=b.weight[m]
        if favor_low:
            weight=weight*np.where(b.low[m],2.5,1.)
        weights.append(weight/weight.sum())
        points.append(r)
    A=np.concatenate(matrices).reshape(-1,start+3*len(blocks))
    y=np.concatenate(targets)
    r=np.concatenate(points)
    base=np.concatenate(weights)
    penalty=np.diag([angular_penalty]*3+[.002]*3+([.006]*3 if zones else [])+[0.]*(3*len(blocks)))
    weights=base
    nonlinear=0.
    for _ in range(7):
        At=A.T*np.repeat(weights,3)
        x=np.linalg.solve(At@A+penalty,At@(y-nonlinear).ravel())
        w=x[:3]
        nonlinear=r@(rotation(w)-np.eye(3)).T-np.cross(w,r)
        residual=(A@x).reshape(-1,3)+nonlinear-y
        weights=base*np.minimum(1,.012/np.maximum(norm(residual),1e-10))
    q=np.vstack((center,w,x[3:6]))
    if zones:
        # A shared rotation preserves tracker orientation. The extra three
        # coefficients are the change in translation from high to low.
        return np.vstack((q,x[6:9],blocks[0].plane))
    return q

def errors(b,q):
    # Re-estimate the unknown mount for each profile using training data only.
    offsets=np.einsum('nji,nj->ni',b.rot,correction(b.a,q)-b.y)
    train=offsets[~b.test]
    mount=np.median(train,axis=0)
    for _ in range(4):
        w=b.weight[~b.test]*np.minimum(1,.012/np.maximum(norm(train-mount),1e-10))
        mount=np.average(train,axis=0,weights=w)
    if norm(mount)>.32: raise NoImprovement()
    return norm(offsets[b.test]-mount)*1000

def compare(b,before,after,expanded):
    e=np.column_stack((before,after))
    med,high=np.percentile(e,[50,95],axis=0)
    mean=np.minimum(e,high[0]).mean(0)
    gain=(med[0]-med[1]+mean[0]-mean[1])/2
    reasons=[]
    if med[1]>med[0]+.75 or mean[1]>mean[0]+.75: reasons.append('общая ошибка выросла')
    if high[1]>high[0]+3: reasons.append('выросли пиковые ошибки')
    line=f'Принято {b.coverage:.0%} • Медиана {med[0]:.1f} → {med[1]:.1f} мм, 95% {high[0]:.1f} → {high[1]:.1f} мм'
    still=b.still[b.test]
    if getattr(b,'upper',None) is not None:
        upper=b.upper[b.test]
        if upper.sum()>=HZ//2:
            pre,post=np.median(e[upper],axis=0)
            if post>pre+.5: reasons.append('ошибка выросла вверху')
            line+=f'\nВверху {pre:.1f} → {post:.1f} мм'
        if (upper & still).sum()>=HZ//2:
            pre,post=np.median(e[upper & still],axis=0)
            if post>pre+.5: reasons.append('ошибка выросла вверху без движения')
            line+=f', вверху без движения {pre:.1f} → {post:.1f} мм'
    low_still=still & b.low[b.test]
    still_gain=None
    for mask,title in [(b.low[b.test],'внизу'),(still,'в покое')]:
        if mask.sum()>=HZ//2:
            pre,post=np.median(e[mask],axis=0)
            gain+=pre-post
            if post>pre+.5: reasons.append('ошибка выросла '+title)
            if title=='в покое': still_gain=pre-post
            line+=f', {title} {pre:.1f} → {post:.1f} мм'
        elif title=='в покое':
            line+=', мало пауз'
            if expanded: reasons.append('мало пауз')
    if low_still.sum()>=HZ//2:
        pre,post=np.median(e[low_still],axis=0)
        line+=f'\nВнизу без движения {pre:.1f} → {post:.1f} мм'
        if post>pre+.5: reasons.append('ошибка выросла у ног без движения')
    if (~still).sum()>=HZ//2:
        pre,post=np.median(e[~still],axis=0)
        if post>pre+1: reasons.append('ошибка выросла в движении')
    if reasons: line+='\nОтклонено • '+', '.join(reasons)
    return not reasons,gain,line,still_gain

def assess(checks,expanded):
    # Keep individual regression guards, but judge the benefit of a large
    # correction across both hands. Never pool missing pauses as zero error.
    score=np.mean([c[1] for c in checks])
    lines=[c[2] for c in checks]
    passed=all(c[0] for c in checks)
    if passed and expanded and np.mean([c[3] for c in checks])<.25:
        passed=False
        lines.append('Малый выигрыш в покое.')
    if passed and score<=.5:
        passed=False
        lines.append('Малый общий выигрыш.')
    return passed,score,lines

def choose(blocks,previous,report):
    if any(b.test.sum()<HZ or (~b.test).sum()<2*HZ for b in blocks):
        raise NoImprovement()
    # Small changes in wrist orientation cannot separate an unknown mount
    # from a room translation. Test the weakest observable direction.
    information=np.zeros((3,3))
    for b in blocks:
        m=~b.test
        mean=np.average(b.rot[m],axis=0,weights=b.weight[m])
        information+=np.eye(3)-mean@mean.T
    if np.linalg.eigvalsh(information).min()<.003:
        raise NoImprovement(['Попробуйте немного поворачивать кисти в разные стороны.'])
    center=np.median(np.concatenate([b.a[~b.test] for b in blocks]),axis=0)
    if not norm(center)<15: raise NoImprovement()
    baseline=[errors(b,previous) for b in blocks]
    trials=[]
    models=[(.004,False,False),(1e8,False,False)]
    if any((b.low & ~b.test).sum()>=HZ for b in blocks):
        models.append((.004,True,False))
    # Neither a timer nor a single low outlier is evidence for a new zone.
    # Require usable training and withheld tracker positions at both heights.
    def supported(b):
        if b.plane is None: return False
        low=lower_weight(b.a,b.plane)==1
        return all((zone & ~b.test).sum()>=HZ and (zone & b.test).sum()>=HZ//2
                   for zone in (low,b.upper))
    if all(supported(b) for b in blocks):
        models.extend([(.004,False,True),(1e8,False,True)])
    for penalty,favor_low,zones in models:
        q=fit(blocks,center,penalty,favor_low,zones)
        angle,shift=norm(q[1:3])
        if not np.isfinite(q).all() or angle>.08 or shift>.085: continue
        if zones:
            shift=max(shift,norm(q[2]+q[3]))
            if shift>.09999 or norm(q[3])>.07999: continue
        # Expanded corrections need a measurable benefit during pauses.
        # Also evaluate a conservative version within 35 mm at a 2 m radius.
        extent=2*angle+shift
        for strength in sorted({1.,min(1.,.03499/max(extent,1e-9))}):
            candidate=q.copy()
            candidate[1:4]*=strength
            expanded=extent*strength>.035
            checks=[compare(b,e,errors(b,candidate),expanded) for b,e in zip(blocks,baseline)]
            passed,score,lines=assess(checks,expanded)
            # Prefer the simpler model when the difference is submillimetre.
            trials.append((passed,score-(.5 if zones else 0.),candidate,lines))
    if not trials: raise NoImprovement(['Поправка слишком большая.'])
    passed,score,q,lines=max(trials,key=lambda t:t[:2])
    if not passed: raise NoImprovement(lines)
    for line in lines: report(line)
    return q
