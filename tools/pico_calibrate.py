import sys,time,itertools
from pathlib import Path
import numpy as np
import openvr as vr

def require(ok,msg):
    if not ok: raise ValueError(msg)

def norm(x): return np.linalg.norm(x,axis=-1)

def pair(p):
    def score(c,b):
        rel=c[:,:,:3].transpose(0,2,1)@b[:,:,:3]
        a=np.nanmedian(np.linalg.norm(rel-np.nanmedian(rel,0),axis=(1,2)))
        return a+np.nanmedian(norm(c[:,:,3]-b[:,:,3]))
    costs=[(sum(score(p[:,j],p[:,k]) for j,k in enumerate(ids)),ids)
           for ids in itertools.permutations(range(2,p.shape[1]),2)]
    costs=sorted((a,b) for a,b in costs if np.isfinite(a))
    require(costs and costs[0][0]<.75 and (len(costs)==1 or costs[1][0]-costs[0][0]>.06),
            'Не удалось однозначно определить крепления. Поворачивайте руки независимо.')
    return costs[0][1]

def solve(p,R,t):
    # R maps raw Lighthouse column vectors to the uncalibrated OpenVR frame.
    ids=pair(p)
    center=np.nanmedian((p[:,list(ids),:,3]-t)@R,axis=(0,1))
    blocks=[]
    for j,k in enumerate(ids):
        c,b=p[:,j],p[:,k]
        rel=c[:,:,:3].transpose(0,2,1)@b[:,:,:3]
        ok=np.linalg.norm(rel-np.nanmedian(rel,0),axis=(1,2))<.095
        require(ok.mean()>.78,'Проверьте жёсткость креплений и видимость трекеров.')
        a=(b[ok,:,3]-t)@R
        require(np.ptp(b[ok,:,3],axis=0)[1]>.7 and np.linalg.svd(a-a.mean(0),compute_uv=False)[-1]/len(a)**.5>.075,
                'Нужно больше движений вверх, вниз, в стороны и вперёд.')
        rot=R.T@c[ok,:,:3]
        require(np.linalg.svd((rot-rot.mean(0)).reshape(-1,3),compute_uv=False)[-1]/len(a)**.5>.20,
                'Сильнее поворачивайте запястья вокруг разных осей.')
        A=np.zeros((len(a),3,18))
        A[:,:,:12]=np.einsum('ni,jk->njik',np.c_[a-center,np.ones(len(a))],np.eye(3)).reshape(-1,3,12)
        A[:,:,12+3*j:15+3*j]=-rot
        blocks.append((A,(c[ok,:,3]-t)@R-a,np.flatnonzero(ok)))
    def fit(skip):
        A,Y=[np.concatenate([b[i][(b[2]//100)%4!=skip] for b in blocks]) for i in (0,1)]
        A=A.reshape(-1,18);Y=Y.ravel()
        w=np.ones(len(Y))
        for _ in range(7):
            x=np.linalg.solve((A.T*w)@A+np.diag([60]*9+[15]*3+[0]*6),(A.T*w)@Y)
            w=np.repeat(np.minimum(1,.012/(norm((A@x-Y).reshape(-1,3))+1e-10)),3)
        return x
    for A,Y,i in blocks:
        e=[]
        for fold in range(4):
            m=(i//100)%4==fold
            x=fit(fold)
            target=Y[m]-A[m,:,12:]@x[12:]
            s=A[m,:,:12]@x[:12]
            s*=np.minimum(1,.035/(norm(s)+1e-10))[:,None]
            e.append(np.c_[norm(target),norm(target-s)])
        med,high=np.percentile(np.vstack(e)*1000,[50,95],axis=0)
        print('Медиана до и после (мм):',med.round(1),'  95-й процентиль:',high.round(1))
        require(med[1]<16 and high[1]<35 and med[1]<=med[0]+.5 and high[1]<=high[0]+2,
                'Нет надёжного улучшения. Повторите запись с более медленными движениями.')
    x=fit(-1)
    q=x[:12].reshape(4,3)
    require(np.max(norm(q))<.05 and np.max(norm(x[12:].reshape(2,3)))<.32,'Поправка слишком большая.')
    return ids,np.vstack([center,q])

def state(root):
    path=root/'pico-calibration.state'
    require(path.exists() and abs(time.time()-path.stat().st_mtime)<2,'Нет ответа драйвера. Проверьте установку и SteamVR.')
    lines=path.read_text().splitlines()
    require(lines[0].split()[0]=='1' and len(lines)==8,'Дождитесь совмещения LHSync с тремя станциями.')
    require(lines[0].split()[1:]==['-1','0'],'Уже активен профиль. Для замены сохраните старый файл вне win64 и перезапустите SteamVR.')
    bases=sorted(s.split() for s in lines[5:])
    return np.loadtxt(lines[2:5]).T,np.fromstring(lines[1],sep=' '),[b[0] for b in bases],np.array([b[1:] for b in bases],float)

def run():
    root=Path(sys.executable).parent/'lhsync/bin/win64'
    require((root/'driver_lhsync.dll').exists(),'Поместите мастер рядом с Install.cmd.')
    print('Закрепите по одному трекеру на каждом контроллере. Запустите PICO Connect, SteamVR и LHSync.')
    print('45 секунд медленно двигайте обе руки независимо от уровня колен до плеч, вперёд и в стороны. Вращайте запястья.')
    input('Когда три станции видны и совмещение завершено, нажмите Enter. ')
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
