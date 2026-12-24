import sys,time,itertools
from pathlib import Path
import numpy as np
import openvr as vr

def require(ok,msg):
    if not ok: raise ValueError(msg)

def norm(x): return np.linalg.norm(x,axis=-1)

MIN_COVERAGE=.25
MAX_MOUNT_ERROR=2*np.sqrt(2)*np.sin(np.deg2rad(8)/2)

def pair(p,hands=2):
    def score(c,b):
        valid=np.isfinite(c).all(axis=(1,2)) & np.isfinite(b).all(axis=(1,2))
        if valid.mean()<MIN_COVERAGE: return np.inf
        c,b=c[valid],b[valid]
        rel=c[:,:,:3].transpose(0,2,1)@b[:,:,:3]
        a=np.nanmedian(np.linalg.norm(rel-np.nanmedian(rel,0),axis=(1,2)))
        return a+np.nanmedian(norm(c[:,:,3]-b[:,:,3]))
    scores={(j,k):score(p[:,j],p[:,k]) for j in range(hands) for k in range(hands,p.shape[1])}
    costs=[(sum(scores[j,k] for j,k in enumerate(ids)),ids)
           for ids in itertools.permutations(range(hands,p.shape[1]),hands)]
    costs=sorted((a,b) for a,b in costs if np.isfinite(a))
    require(costs,'Слишком длинные потери трекинга. Нужно хотя бы 25% совместных кадров пары.')
    require(costs[0][0]<.45*hands and (len(costs)==1 or costs[1][0]-costs[0][0]>.06),
            'Не удалось однозначно определить крепления. Поворачивайте руки независимо.')
    return costs[0][1]

def solve(p,R,t,hands=2,report=None,standing=None,*,rigid=False,previous=None):
    # R maps raw Lighthouse column vectors to the uncalibrated OpenVR frame.
    require(hands in (1,2) and len(p)>=1000,'Слишком мало данных.')
    ids=pair(p,hands)
    cols=12+hands*3
    center=np.nanmedian((p[:,list(ids),:,3]-t)@R,axis=(0,1))
    blocks=[]
    for j,k in enumerate(ids):
        c,b=p[:,j],p[:,k]
        valid=np.isfinite(c).all(axis=(1,2)) & np.isfinite(b).all(axis=(1,2))
        rel=c[valid,:,:3].transpose(0,2,1)@b[valid,:,:3]
        ok=valid.copy()
        # A median alone can land on one extreme of a two-sided timing error.
        nearby=rel[np.linalg.norm(rel-np.median(rel,0),axis=(1,2))<2*MAX_MOUNT_ERROR]
        require(len(nearby)>0,'Не удалось однозначно определить крепления. Поворачивайте руки независимо.')
        u,_,vt=np.linalg.svd(nearby.mean(0))
        ok[valid]=np.linalg.norm(rel-u@vt,axis=(1,2))<MAX_MOUNT_ERROR
        # Reject positional spikes even when OpenVR still marks the pose as valid.
        # A rigid mount has a nearly constant offset in controller coordinates.
        offset=np.einsum('nji,nj->ni',c[ok,:,:3],b[ok,:,3]-c[ok,:,3])
        if len(offset):
            ok[ok]=norm(offset-np.median(offset,0))<(.16 if rigid else .085)
        require(ok.mean()>=MIN_COVERAGE,
                f'Мало согласованных кадров • {ok.mean():.0%} из 25% необходимых. Потери {1-valid.mean():.0%}, скачки {valid.mean()-ok.mean():.0%}.')
        a=(b[ok,:,3]-t)@R
        rot=R.T@c[ok,:,:3]
        idx=np.flatnonzero(ok)
        low=np.zeros(len(idx),dtype=bool)
        if standing is not None:
            height=c[ok,:,3]@standing[1,:3]+standing[1,3]
            low=height<.70
        if rigid:
            from room_fit import observe
            plane=None
            if standing is not None:
                up=standing[1,:3]@R
                origin=standing[1,:3]@t+standing[1,3]
                if abs(norm(up)-1)<.001 and abs(origin)<15:
                    plane=np.array([up,[origin,.70,1.10]])
                    low=(a@up+origin)<=.70
            blocks.append(observe(c,b,ok,a,rot,(c[ok,:,3]-t)@R-a,low,plane))
            continue
        A=np.zeros((len(a),3,cols))
        A[:,:,:12]=np.einsum('ni,jk->njik',np.c_[a-center,np.ones(len(a))],np.eye(3)).reshape(-1,3,12)
        A[:,:,12+3*j:15+3*j]=-rot
        # Split actual usable samples into four contiguous blocks even when
        # the hand is absent for an entire part of the recording.
        group=np.arange(len(idx))*4//len(idx)
        blocks.append((A,(c[ok,:,3]-t)@R-a,idx,low,group))
    if rigid:
        from room_fit import choose
        return ids,choose(blocks,previous,print if report is None else report)
    # Fit a constant shift and two regularised spatial models. Unknown mount
    # offsets are free parameters. Unsupported correction directions therefore
    # shrink to zero, including translation without wrist excitation.
    def fit(skip,slope,shift):
        A,Y=[np.concatenate([b[i][b[4]!=skip] for b in blocks]) for i in (0,1)]
        A=A.reshape(-1,cols);Y=Y.ravel()
        w=np.ones(len(Y))
        penalty=np.diag([slope]*9+[shift]*3+[0]*(3*hands))
        for _ in range(6):
            x=np.linalg.solve((A.T*w)@A+penalty,(A.T*w)@Y)
            w=np.repeat(np.minimum(1,.012/(norm((A@x-Y).reshape(-1,3))+1e-10)),3)
        return x

    # Compare against a separately fitted mount-only model on withheld
    # time segments. Use the same 35 mm limit as the SteamVR driver.
    # Search a range of strengths. Interpolate both the mount and the
    # correction, so the zero-strength endpoint is the true baseline.
    base=[fit(f,1e12,1e12) for f in range(4)]
    candidates=[]
    trials=[]
    for slope,shift in [(1e12,12),(65,15),(350,75),(1500,300)]:
        folds=[fit(f,slope,shift) for f in range(4)]
        x=fit(-1,slope,shift)
        q=x[:12].reshape(4,3)
        if np.max(norm(x[12:].reshape(hands,3)))>=.32: continue
        residuals=[]
        for A,Y,i,low,group in blocks:
            before=np.empty_like(Y)
            after=np.empty_like(Y)
            shift_vec=np.empty_like(Y)
            for f,mount in enumerate(base):
                m=group==f
                z=folds[f]
                before[m]=Y[m]-A[m,:,12:]@mount[12:]
                after[m]=Y[m]-A[m,:,12:]@z[12:]
                shift_vec[m]=A[m,:,:12]@z[:12]
            residuals.append((before,after,shift_vec,i,low))
        for strength in [1.,.75,.5,.25,.125,.0625]:
            if np.max(norm(q))*strength>=.049: continue
            reports=[]
            total=0.
            for pre,post,step,i,low in residuals:
                s=step*strength
                s*=np.minimum(1,.035/(norm(s)+1e-10))[:,None]
                errors=np.c_[norm(pre),norm(pre+strength*(post-pre)-s)]*1000
                med,high=np.percentile(errors,[50,95],axis=0)
                # Winsorise the upper tail instead of rejecting an entire
                # session because of a noisy device or a high initial error.
                mean=np.minimum(errors,high[0]).mean(0)
                gain=.55*(mean[0]-mean[1])+.45*(med[0]-med[1])
                line=f'Принято {len(i)/len(p):.0%} • Медиана {med[0]:.1f} → {med[1]:.1f} мм, 95% {high[0]:.1f} → {high[1]:.1f} мм'
                if low.sum()>=50:
                    before,after=np.median(errors[low],axis=0)
                    gain+=.25*(before-after)
                    line+=f', внизу {before:.1f} → {after:.1f} мм'
                    if after>before+1: break
                if med[1]>med[0]+.5 or high[1]>high[0]+2 or mean[1]>mean[0]+.3: break
                total+=gain
                reports.append(line)
            if len(reports)==hands:
                trials.append((total,reports))
                if total>.01*hands and np.max(norm(q))*strength>1e-5:
                    candidates.append((total,q*strength,reports))
    if not candidates:
        info='\n'+'\n'.join(max(trials,key=lambda x:x[0])[1]) if trials else ''
        raise ValueError('Нет надёжного улучшения. Текущее совмещение сохранено.'+info)
    _,q,reports=max(candidates,key=lambda x:x[0])
    require(norm(center)<15,'Поправка слишком большая.')
    for line in reports: (print if report is None else report)(line)
    return ids,np.vstack([center,q])

def state(root,live=None):
    path=root/'pico-calibration.state'
    require(path.exists() and abs(time.time()-path.stat().st_mtime)<2,'Нет ответа драйвера. Проверьте установку и SteamVR.')
    lines=path.read_text().splitlines()
    require(7<=len(lines)<=9 and lines[0].split()[:1]==['1'],'Дождитесь совмещения LHSync с 2–4 станциями.')
    header=lines[0].split()
    if live is None:
        require(header[1:]==['-1','0'],'Уже активен профиль. Используйте вкладку «Калибровка» для повторного замера.')
    else:
        require(header[3:]==['live',live,'capture'],'Нет подтверждения режима калибровки. Повторите замер.')
    bases=sorted(s.split() for s in lines[5:])
    require(all(len(b)==4 and b[0].startswith('LHB-') and len(b[0])>4 for b in bases),'Неизвестный формат станций.')
    names=[b[0] for b in bases]
    raw=np.array([b[1:] for b in bases],float)
    R=np.array([s.split() for s in lines[2:5]],float).T
    t=np.array(lines[1].split(),float)
    require(len(set(names))==len(names) and max(norm(raw))<15 and
            all(norm(a-b)>=.2 for a,b in itertools.combinations(raw,2)) and
            R.shape==(3,3) and np.linalg.norm(R.T@R-np.eye(3))<1e-4 and
            np.linalg.det(R)>.999 and t.shape==(3,) and np.isfinite(t).all(),'Некорректная геометрия комнаты.')
    return R,t,names,raw

def run():
    root=Path(sys.executable).parent/'lhsync/bin/win64'
    require((root/'driver_lhsync.dll').exists(),'Поместите мастер рядом с Install.cmd.')
    print('Закрепите по одному трекеру на каждом контроллере. Запустите PICO Connect, SteamVR и LHSync.')
    print('45 секунд медленно двигайте обе руки независимо от уровня колен до плеч, вперёд и в стороны. Вращайте запястья.')
    input('После совмещения нажмите Enter. ')
    v=vr.init(vr.VRApplication_Background)
    flag=root/'pico-calibration.request'
    try:
        flag.touch()
        time.sleep(1.4)
        R,t,bases,raw=state(root)
        devices={}
        for i in range(64):
            if v.isTrackedDeviceConnected(i):
                devices[v.getStringTrackedDeviceProperty(i,vr.Prop_SerialNumber_String)]=i
        labels=['PICO_CONTROLLER_RIGHT','PICO_CONTROLLER_LEFT']+sorted(k for k in devices if k.startswith('LHR-') and v.getTrackedDeviceClass(devices[k])==vr.TrackedDeviceClass_GenericTracker)
        require(len(labels)>=4 and all(k in devices for k in labels),'Нужны два контроллера PICO и два включённых трекера Lighthouse.')
        print('Станции:',*bases,'Трекеры:',*labels[2:])
        print('Начинайте через 4 секунды.',flush=True)
        time.sleep(4)
        buf=[]
        start=time.monotonic()
        for i in range(2250):
            if i%50==0:
                M,d,n,b=state(root)
                require(n==bases and max(norm(b-raw))<.025 and norm(d-t)<.025 and np.linalg.norm(M-R)<.02,'Совмещение изменилось. Повторите после стабилизации.')
            ps=v.getDeviceToAbsoluteTrackingPose(vr.TrackingUniverseRawAndUncalibrated,0,64)
            buf.append([np.array(ps[devices[k]].mDeviceToAbsoluteTracking.m) if ps[devices[k]].bPoseIsValid else np.full((3,4),np.nan) for k in labels])
            time.sleep(max(0,start+.02*(i+1)-time.monotonic()))
    finally:
        vr.shutdown()
        if flag.exists(): flag.unlink()
    ids,q=solve(np.array(buf),R,t)
    hands=[labels[k] for k in ids]
    print('Правый и левый трекеры:',*hands)
    file=next(root/('pico-room-%d.txt'%i) for i in range(1,33) if not (root/('pico-room-%d.txt'%i)).exists())
    tmp=file.with_suffix('.tmp')
    with tmp.open('w') as f:
        if len(bases)!=3: print('PICO2',len(bases),len(hands),end=' ',file=f)
        print(*bases,*hands,file=f)
        np.savetxt(f,np.vstack([q,raw]),fmt='%.10f')
    tmp.rename(file)
    print('Сохранено:',file,'Перезапустите SteamVR. Для выбора профиля включайте оба трекера.')

if __name__=='__main__':
    try:
        if '--test' in sys.argv: print('OpenVR + NumPy OK',np.__version__)
        else: run()
    except Exception as e:
        print('Профиль не сохранён.',e)
    if '--test' not in sys.argv: input('Enter для выхода ')
