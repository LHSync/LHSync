"""Live OpenVR capture for LHSync Assistant. All positions are in metres."""
import os, time, tempfile, re, uuid, io, shutil
from pathlib import Path
import numpy as np
import openvr as vr
from pico_calibrate import norm, require, solve, state
from room_fit import NoImprovement, read_profile, HZ, STAGE, PAUSE, REST, SECONDS

def inventory(v):
    controls, trackers, stations = {}, {}, {}
    for i in range(vr.k_unMaxTrackedDeviceCount):
        if not v.isTrackedDeviceConnected(i):
            continue
        kind = v.getTrackedDeviceClass(i)
        def prop(key):
            try:
                return v.getStringTrackedDeviceProperty(i, key)
            except vr.OpenVRError:
                return ''
        serial = prop(vr.Prop_SerialNumber_String)
        model = prop(vr.Prop_ModelNumber_String)
        system = prop(vr.Prop_TrackingSystemName_String).lower()
        if kind == vr.TrackedDeviceClass_TrackingReference and serial.startswith('LHB-'):
            stations[serial] = '1.0' if 'V2-X' in model else '2.0' if 'Valve' in model or 'SR Imp' in model else '?'
        elif kind == vr.TrackedDeviceClass_GenericTracker and re.fullmatch(r'LHR-[\w-]+',serial):
            trackers[serial] = i
        elif kind == vr.TrackedDeviceClass_Controller and 'pico' in (serial+model+system).lower():
            role = v.getControllerRoleForTrackedDeviceIndex(i)
            side = {vr.TrackedControllerRole_RightHand:'Правая',vr.TrackedControllerRole_LeftHand:'Левая'}.get(role)
            if not side:
                side = next((name for suffix,name in [('RIGHT','Правая'),('LEFT','Левая')] if serial.upper().endswith(suffix)),None)
            if side:
                require(side not in controls,'Несколько контроллеров для одной руки. Отключите лишние устройства.')
                controls[side] = (serial,i)
    return controls,trackers,stations

def summary(dev):
    c,t,s=dev
    return f'Контроллеры PICO — {len(c)}, трекеры — {len(t)}, станции — {len(s)}\n' + '    '.join(f'{k} ({v})' for k,v in sorted(s.items()))

def profile_text(names,hands,q,raw):
    require(2<=len(names)<=4 and 1<=len(hands)<=2,'Неверное число устройств.')
    require(all(re.fullmatch(r'LHB-[\w-]+',n) for n in names) and all(re.fullmatch(r'LHR-[\w-]+',h) for h in hands),
            'Проверьте серийные номера устройств.')
    f=io.StringIO()
    if q.shape==(6,3):
        print('PICO4',len(names),len(hands),end=' ',file=f)
    elif q.shape==(3,3):
        print('PICO3',len(names),len(hands),end=' ',file=f)
    elif (len(names),len(hands))!=(3,2):
        print('PICO2',len(names),len(hands),end=' ',file=f)
    print(*names,*hands,file=f)
    np.savetxt(f,np.vstack([q,raw]),fmt='%.10f')
    return f.getvalue()

def target_file(root,slot=-1):
    if 1<=slot<=32: return root/f'pico-room-{slot}.txt'
    target=next((x for i in range(1,33) if not (x:=root/f'pico-room-{i}.txt').exists()),None)
    require(target,'Заняты все 32 слота профилей.')
    return target

def write_profile(root,names,hands,q,raw):
    target=target_file(root)
    tmp=None
    try:
        with tempfile.NamedTemporaryFile('w',dir=root,delete=False,encoding='ascii') as f:
            tmp=Path(f.name)
            f.write(profile_text(names,hands,q,raw))
            f.flush()
            os.fsync(f.fileno())
        tmp.rename(target)  # On Windows, fails if another writer took the slot.
    finally:
        if tmp: tmp.unlink(missing_ok=True)
    return target

class LiveCapture:
    def __init__(self,root):
        self.root=root
        self.flag=root/'pico-calibration.request'
        self.session=uuid.uuid4().hex
        self.tick=0

    def send(self,op,value):
        tmp=self.flag.with_suffix('.'+self.session+'.tmp')
        try:
            tmp.write_text(f'{op} {self.session} {value}',encoding='ascii')
            for attempt in range(10):
                try:
                    tmp.replace(self.flag)
                    return
                except PermissionError:
                    if attempt==9: raise
                    time.sleep(.01)
        finally: tmp.unlink(missing_ok=True)

    def ack(self,expected,wait):
        for attempt in range(50):
            try:
                header=(self.root/'pico-calibration.state').read_text(encoding='ascii').splitlines()[0].split()
                if header[3:5]==['live',self.session]:
                    if header[5]==expected:
                        require(header[0]=='1','Дождитесь совмещения LHSync с 2–4 станциями.')
                        return int(header[1])
                    require(header[5] not in ('expired','rejected','write_failed'),
                            'Драйвер отклонил обновление. Прежний профиль сохранён.')
            except (OSError,IndexError): pass
            wait(.08)
        raise ValueError('Нет подтверждения драйвера. Проверьте версию и состояние профиля.')

    def start(self,wait):
        self.send('begin',0)
        self.slot=self.ack('ready',wait)
        self.heartbeat()
        self.ack('capture',wait)

    def heartbeat(self):
        self.tick+=1
        self.send('sample',self.tick)

    def commit(self,names,hands,q,raw):
        target=target_file(self.root,self.slot)
        slot=int(target.stem.split('-')[-1])
        body=profile_text(names,hands,q,raw)
        if self.slot>0:
            backup=self.root/'profile-history'/self.session
            backup.mkdir(parents=True)
            shutil.copy2(target,backup/target.name)
        self.send('apply',str(slot)+'\n'+body)
        # A committed write is not cancellable. Never report success based
        # only on a .txt file: wait for the matching driver acknowledgement.
        applied=self.ack('applied',time.sleep)
        require(applied==slot and target.read_text(encoding='ascii')==body,
                'Нет подтверждения драйвера. Проверьте версию и состояние профиля.')
        return target

def best_profile(poses,R,t,sides,labels,standing,previous=None):
    count=len(sides)
    def attempt(active):
        cols=list(active)+list(range(count,poses.shape[1]))
        report=[]
        ids,q=solve(poses[:,cols],R,t,len(active),report.append,standing=standing,
                    rigid=True,previous=previous)
        hands=[labels[k-len(active)] for k in ids]
        return [sides[i] for i in active],hands,q,report
    try:
        return attempt(range(count))
    except NoImprovement:
        # A poor two-hand result must not be hidden by choosing only the better hand.
        raise
    except ValueError as joint:
        if count<2: raise
        # A lost or stationary second hand must not discard a good first hand.
        options=[]
        for i in range(count):
            try: options.append(attempt([i]))
            except ValueError: pass
        if not options or (len(options)>1 and options[0][1]==options[1][1]): raise joint
        return max(options,key=lambda o:np.isfinite(poses[:,labels.index(o[1][0])+count,0,0]).sum())

def rebase(samples,hands,history):
    # SteamVR has already transformed tracker poses. Undo each snapshot's
    # transform and express all trackers in the final headset frame.
    # Controller poses belong to the headset frame throughout.
    _,R,t=history[-1]
    for (lo,M,d),(hi,N,e) in zip(history,history[1:]):
        b=samples[lo:hi,hands:]
        delta=R@M.T
        b[:,:,:,:3]=delta@b[:,:,:,:3]
        b[:,:,:,3]=(b[:,:,:,3]-d)@delta.T+t
        # Driver snapshots arrive at 2 Hz. Discard the uncertain transition
        # interval plus the preceding poll if a step is large enough to matter.
        if norm(e-d)>.012 or np.linalg.norm(N-M)>.008:
            samples[max(0,lo-HZ//2):hi,hands:]=np.nan
    return samples

def calibrate(root,sides,log,progress,stop):
    def wait(seconds=0):
        require(not stop.wait(max(0,seconds)),'Запись отменена. Профиль не изменён.')
    flag=root/'pico-calibration.request'
    v=vr.init(vr.VRApplication_Background)
    created=False
    try:
        if flag.exists() and time.time()-flag.stat().st_mtime>150: flag.unlink()
        require(not flag.exists(),'Другой мастер уже запрашивает данные.')
        flag.touch(exist_ok=False)
        created=True
        live=LiveCapture(root)
        live.start(wait)
        previous=read_profile(target_file(root,live.slot)) if live.slot>0 else None
        if live.slot==0:
            previous=read_profile(root/'pico4-room.txt',legacy=True)
        R,t,names,raw=state(root,live.session)
        dev=inventory(v)
        controls,trackers,stations=dev
        log(summary(dev))
        require(set(stations)==set(names),'Состав станций в SteamVR и LHSync различается. Дождитесь стабилизации.')
        require(all(s in controls for s in sides) and len(trackers)>=len(sides),'Проверьте выбранные контроллеры и трекеры.')
        labels=sorted(trackers)
        indices=[]
        missing=np.full((3,4),np.nan)
        def alignment():
            M,d,n,b=state(root,live.session)
            require(n==names and max(norm(b-raw))<.04 and norm(d-t)<.18 and np.linalg.norm(M-R)<.074,
                    'Изменилось совмещение. Дождитесь стабильного Aligned и повторите.')
            return M,d,b
        def refresh():
            # Roles and OpenVR slots may be reassigned on reconnect. Keep each
            # column tied to its initial serial, and leave missing slots empty.
            current,tracked,bases=inventory(v)
            require(set(bases)==set(names),'Состав станций в SteamVR и LHSync различается. Дождитесь стабилизации.')
            indices[:]=[current[s][1] if s in current and current[s][0]==controls[s][0] else None
                        for s in sides]+[tracked.get(k) for k in labels]
        for second in range(4,0,-1):
            live.heartbeat()
            progress(0,f'Старт через {second} с')
            wait(1)
        buf=[]
        history=[]
        start=time.monotonic()
        standing=np.array(v.getRawZeroPoseToStandingAbsoluteTrackingPose().m,dtype=float)
        for i in range(HZ*SECONDS):
            if i==HZ*STAGE:
                for remaining in range(PAUSE,0,-1):
                    live.heartbeat()
                    progress(.5,f'Пауза • Опустите руки к коленям • {remaining} с')
                    wait(1)
                # Restart the wall clock so missed timer ticks never cause
                # a burst of duplicate poses after the break.
                start=time.monotonic()-STAGE
            if i%(HZ//2)==0:
                M,d,_=alignment()
                history.append((i,M,d))
            if i%HZ==0:
                live.heartbeat()
                refresh()
                second=i//HZ%STAGE
                zone='Верх' if i<HZ*STAGE else 'Низ'
                phase='Свободные движения' if second<STAGE-REST else 'Держите руки неподвижно'
                progress(i/(HZ*SECONDS),f'{zone} • {phase} • {second} / {STAGE} с')
            ps=v.getDeviceToAbsoluteTrackingPose(vr.TrackingUniverseRawAndUncalibrated,0,vr.k_unMaxTrackedDeviceCount)
            buf.append([np.array(ps[j].mDeviceToAbsoluteTracking.m,dtype=float)
                        if j is not None and ps[j].bPoseIsValid and ps[j].bDeviceIsConnected and ps[j].eTrackingResult==vr.TrackingResult_Running_OK
                        else missing for j in indices])
            # Do not accept anyone else in a dropped slot until inventory refresh.
            for col,j in enumerate(indices):
                if j is not None and not ps[j].bDeviceIsConnected: indices[col]=None
            wait(start+(i+1)/HZ-time.monotonic())
        refresh()
        final_R,final_t,final_b=alignment()
        history.append((len(buf),final_R,final_t))
        progress(.99,'Проверка точности')
        live.heartbeat()
        poses=rebase(np.array(buf),len(sides),history)
        used,hands,q,report=best_profile(poses,final_R,final_t,sides,labels,standing,previous)
        wait()
        M,d,b=alignment()
        require(norm(d-final_t)<.025 and np.linalg.norm(M-final_R)<.02 and max(norm(b-final_b))<.025,
                'Изменилось совмещение. Дождитесь стабильного Aligned и повторите.')
        for side,hand,line in zip(used,hands,report):
            log(f'{side} • {hand}\n{line}')
        wait()
        target=live.commit(names,hands,q,final_b)
        progress(1,'Профиль применён')
        note='По одной руке • ' if len(used)<len(sides) else ''
        mode='Две зоны' if len(q)==6 else 'Общая поправка'
        log(f'{target.name} • {note}{mode} • Профиль применён без перезапуска.')
    finally:
        try:
            if created:
                for retry in range(10):
                    try:
                        flag.unlink(missing_ok=True)
                        break
                    except PermissionError:
                        time.sleep(.02)
        finally:
            vr.shutdown()
