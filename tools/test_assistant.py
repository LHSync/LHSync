import json, tempfile, unittest, time, os
from pathlib import Path
from unittest.mock import patch
import numpy as np
from pico_calibrate import state, solve
from capture import write_profile,inventory,vr
import assistant_setup as setup
import capture
import room_fit
import pico_worker as worker
from types import SimpleNamespace

def samples(n,count=1500):
    t=np.arange(count)*.02
    p=np.zeros((len(t),2*n,3,4))
    for j in range(n):
        a,b=np.sin(t*1.35+j),np.cos(t*1.91+j)
        c,s=np.cos(a),np.sin(a)
        d,f=np.cos(b),np.sin(b)
        r=np.array([[d,f*s,f*c],[0*t,c,-s],[-f,d*s,d*c]]).transpose(2,0,1)
        p[:,j,:,:3]=p[:,2*n-j-1,:,:3]=r
        x=np.stack([.28*np.cos(t*1.1+j)+.45*j,.55*np.sin(.91*t+j),.4*np.sin(t*.72+j)],axis=1)
        p[:,j,:,3]=x
        p[:,2*n-j-1,:,3]=x+r@np.array([.06,-.02,.08])-[.012,.003,-.002]
    return p

class Tests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)
        self.file=self.root/'pico-calibration.state'

    def stub(self,n):
        self.file.write_text('1 -1 0\n0 0 0\n1 0 0\n0 1 0\n0 0 1\n'+''.join(f'LHB-{i} {i} 0 0\n' for i in range(n)))

    def test_roundtrip(self):
        for n in [2,3,4]:
            self.stub(n)
            R,t,keys,raw=state(self.root)
            for h in [1,2]:
                lines=[]
                ids,q=solve(samples(h),R,t,h,lines.append)
                self.assertEqual(ids,tuple(reversed(range(h,2*h))))
                self.assertEqual(len(lines),h)
                self.assertLess(np.linalg.norm(q[-1]-[.012,.003,-.002]),.002)
                p=write_profile(self.root,keys,[f'LHR-{i}' for i in ids],q,raw)
                data=p.read_text().splitlines()
                self.assertEqual(len(data),6+n)
                self.assertEqual(data[0].startswith('PICO2'),(n,h)!=(3,2))
                np.testing.assert_allclose(np.loadtxt(data[-n:]),raw)
        self.assertEqual(len(list(self.root.glob('pico-room-*.txt'))),6)

    def test_invalid_states(self):
        for n in (1,5):
            self.stub(n)
            with self.assertRaises(ValueError): state(self.root)
        for new in ('1 0 0','0 -1 0','1 -1 1'):
            self.stub(3)
            self.file.write_text(self.file.read_text().replace('1 -1 0',new))
            with self.assertRaises(ValueError): state(self.root)
        self.stub(3)
        os.utime(self.file,(1,1))
        with self.assertRaises(ValueError): state(self.root)

    def test_no_height_or_trajectory_requirement(self):
        data=samples(2,2250)
        floor=np.eye(3,4)
        floor[1,3]=1
        solve(data,np.eye(3),np.zeros(3),2,str,standing=floor)
        data[:,:2,1,3]=.6
        for j in range(2):
            data[:,3-j,:,3]=data[:,j,:,3]+data[:,j,:,:3]@np.array([.06,-.02,.08])-[.012,.003,-.002]
        lines=[]
        ids,q=solve(data,np.eye(3),np.zeros(3),2,lines.append,standing=floor)
        self.assertNotIn('внизу',lines[0])
        np.testing.assert_allclose(q[-1],[.012,.003,-.002],atol=.002)

    def test_one_hand_disappears(self):
        p=samples(2,2250)
        p[150:,0]=np.nan
        used,hands,q,report=capture.best_profile(p,np.eye(3),np.zeros(3),['R','L'],['A','B'],None)
        self.assertEqual((used,hands),(['L'],['A']))
        np.testing.assert_allclose(q[-1],[.012,.003,-.002],atol=.002)

    def test_short_gaps_and_spikes_with_rotation_noise(self):
        data=samples(2,2250)
        a=np.deg2rad(6)*np.sign(np.sin(np.arange(len(data))*.5))
        c,s=np.cos(a),np.sin(a)
        rot=np.array([[c,-s,0*a],[s,c,0*a],[0*a,0*a,1+0*a]]).transpose(2,0,1)
        data[:,3,:,:3]=data[:,3,:,:3]@rot
        data[100:430,3]=np.nan
        data[500:780,0]=np.nan
        data[1000:1150,3,:,3]+=.4
        data[1560:1650,2]=np.nan
        report=[]
        ids,q=solve(data,np.eye(3),np.zeros(3),2,report.append,standing=np.eye(3,4))
        self.assertEqual(ids,(3,2))
        np.testing.assert_allclose(q[-1],[.012,.003,-.002],atol=.002)
        self.assertIn('66%',report[0])

    def test_mount_slipping(self):
        p=samples(1,2250)
        p[::2,1,:,:3]*=-1
        with self.assertRaises(ValueError): solve(p,np.eye(3),np.zeros(3),1)

    def test_large_noise_and_constant_height(self):
        data=samples(1,2250)
        # A 95th percentile above the previous fixed limit must not hide a
        # repeatable shift. There is no prescribed height or direction.
        data[:,0,1,3]=1.15
        data[:,1,:,3]=data[:,0,:,3]+data[:,0,:,:3]@np.array([.06,-.02,.08])-[.021,.001,-.003]
        data[:,1,:,3]+=np.random.default_rng(42).normal(0,.022,(2250,3))
        lines=[]
        _,q=solve(data,np.eye(3),np.zeros(3),1,lines.append)
        self.assertGreater(q[-1,0],.006)
        self.assertLess(q[-1,0],.03)

    def test_no_fake_gain(self):
        data=samples(1,2250)
        data[:,1,:,3]+=[.012,.003,-.002]
        with self.assertRaisesRegex(ValueError,'Медиана'):
            solve(data,np.eye(3),np.zeros(3),1,str)

    def test_alignment_step(self):
        data=samples(2,2250)
        c,s=np.cos(.012),np.sin(.012)
        M=np.array([[c,-s,0],[s,c,0],[0,0,1]])
        d=np.array([.037,.012,-.031])
        initial=data[:900,2:]
        initial[:,:,:,:3]=M@initial[:,:,:,:3]
        initial[:,:,:,3]=initial[:,:,:,3]@M.T+d
        history=[(i,M,d) if i<900 else (i,np.eye(3),np.zeros(3)) for i in range(0,2251,25)]
        poses=capture.rebase(data,2,history)
        np.testing.assert_allclose(poses[:850],samples(2,850),atol=1e-10)
        self.assertTrue(np.isnan(poses[850:900,2:]).all())
        _,q=solve(poses,np.eye(3),np.zeros(3),2,str)
        np.testing.assert_allclose(q[-1],[.012,.003,-.002],atol=.002)

    def test_pauses_and_large_rigid_shift(self):
        data=samples(2,3000)
        for i,k in enumerate([120,440,815]):
            data[2250+250*i:2500+250*i]=data[k]
        true=np.array([[.2,0,0],[.016,-.025,.01],[.059,-.006,.007]])
        rng=np.random.default_rng(42)
        for j in (0,1):
            tracker=data[:,3-j,:,3]
            tracker[:]=(tracker+[.012,.003,-.002]-true[0]-true[2])@room_fit.rotation(true[1])+true[0]
        data[:,:,:,3]+=rng.normal(0,.0006,data[:,:,:,3].shape)
        data[50:230,3]=np.nan
        data[900:1050,2,:,3]+=.4
        prior=np.zeros((5,3))
        prior[-1]=[.042,0,0]
        args=(data,np.eye(3),np.zeros(3),['R','L'],['A','B'],np.eye(3,4))
        _,_,q,lines=capture.best_profile(*args,previous=prior)
        self.assertIn('в покое',lines[0])
        self.assertIn('внизу',lines[1])
        points=np.array([[.1,.4,.6],[.2,-1.,-.3]])
        np.testing.assert_allclose(room_fit.correction(points,q),room_fit.correction(points,true),atol=.003)
        with self.assertRaises(room_fit.NoImprovement):
            capture.best_profile(*args,previous=true)

    def test_pooled_gain_and_low_still_veto(self):
        # Reproduce the reported stationary medians, with synthetic motion.
        b=SimpleNamespace(test=np.ones(600,bool),still=np.arange(600)>=500,low=np.arange(600)>=300,coverage=1.)
        def result(start,end):
            before=np.full(600,20.)
            after=np.full(600,16.)
            before[b.still]=start
            after[b.still]=end
            return room_fit.compare(b,before,after,True)
        right,left=result(18,8),result(11,10.3)
        self.assertTrue(room_fit.assess([right,left],True)[0])
        self.assertTrue(room_fit.assess([right,result(11,11.2)],True)[0])
        self.assertFalse(room_fit.assess([right,result(11,12)],True)[0])
        self.assertFalse(room_fit.assess([result(11,10.9)],True)[0])
        b.low=np.arange(600)>=565
        pre=np.full(600,15.)
        post=np.full(600,10.)
        post[b.low]=16.
        ok,_,line,_=room_fit.compare(b,pre,post,True)
        self.assertFalse(ok)
        self.assertIn('у ног без движения',line)
        self.assertIn('low stationary error increased',worker.translate(line,'en'))

    def test_static_regression_veto(self):
        b=SimpleNamespace(test=np.ones(600,bool),still=np.arange(600)>=500,low=np.zeros(600,bool),coverage=1.)
        pre=np.full(600,24.)
        pre[500:]=3.
        post=np.full(600,9.)
        self.assertFalse(room_fit.compare(b,pre,post,False)[0])
        self.assertFalse(room_fit.compare(b,pre,post,True)[0])

    def test_no_mount_information(self):
        data=samples(1,3000)
        data[:]=data[0]
        with self.assertRaisesRegex(room_fit.NoImprovement,'кисти'):
            capture.best_profile(data,np.eye(3),np.zeros(3),['R'],['A'],None)

    def test_no_large_shift_without_pauses(self):
        data=samples(1,3000)
        data[:,1,:,3]-=[.05,0,0]
        _,_,q,lines=capture.best_profile(data,np.eye(3),np.zeros(3),['R'],['A'],None)
        self.assertLessEqual(np.linalg.norm(q[-1]),.035)
        self.assertIn('мало пауз',lines[0])

    def test_height_blending_and_roundtrip(self):
        q=np.array([[0,0,0],[0,0,0],[.01,0,0],[.04,0,0],[0,1,0],[0,.70,1.10]])
        p=write_profile(self.root,['LHB-1','LHB-2'],['LHR-1'],q,np.eye(3)[:2])
        self.assertTrue(p.read_text().startswith('PICO4 2 1 '))
        pos=np.zeros((5,3))
        pos[:,1]=[.4,.7,.9,1.1,1.6]
        np.testing.assert_allclose(room_fit.correction(pos,room_fit.read_profile(p))[:,0],[.05,.05,.03,.01,.01])

    def test_two_zones_on_tilted_floor(self):
        data=samples(2,3000)
        rng=np.random.default_rng(42)
        for start,height,step in [(0,1.38,[.012,.003,-.002]),(1500,.42,[.056,-.014,.021])]:
            part=data[start:start+1500]
            part[:,:2,1,3]=height+.035*part[:,:2,1,3]
            for j in range(2):
                part[:,3-j,:,3]=part[:,j,:,3]+part[:,j,:,:3]@np.array([.06,-.02,.08])-step
            part[-250:]=part[-251]
        data[:,:,:,3]+=rng.normal(0,.0005,data[:,:,:,3].shape)
        R=room_fit.rotation(np.array([.07,0,-.04]))
        t=np.array([.1,2.1,-.8])
        args=(data,R,t,['R','L'],['A','B'],np.eye(3,4))
        _,_,q,lines=capture.best_profile(*args)
        self.assertEqual(len(q),6)
        self.assertIn('Вверху',lines[0])
        self.assertIn('Внизу без движения',lines[1])
        pos=(np.array([[0,1.35,0],[0,.43,0]])-t)@R
        expected=np.array([[.012,.003,-.002],[.056,-.014,.021]])@R
        np.testing.assert_allclose(room_fit.correction(pos,q),expected,atol=.003)
        with self.assertRaises(room_fit.NoImprovement):
            capture.best_profile(*args,previous=q)

    def test_capture_all_60_seconds(self):
        self.stub(3)
        poses=samples(2,3000)
        class Fake:
            count=0
            def getRawZeroPoseToStandingAbsoluteTrackingPose(self):
                m=np.eye(3,4)
                m[1,3]=1
                return SimpleNamespace(m=m)
            def getDeviceToAbsoluteTrackingPose(self,*args):
                result=[SimpleNamespace(bPoseIsValid=True,bDeviceIsConnected=True,eTrackingResult=200,
                         mDeviceToAbsoluteTracking=SimpleNamespace(m=m)) for m in poses[self.count]]
                self.count+=1
                return result
        fake=Fake()
        dev=({'Правая':('R',0),'Левая':('L',1)},{'LHR-A':2,'LHR-B':3},{'LHB-'+str(i):'1.0' for i in range(3)})
        events=[]
        def reconnect(_):
            c,t,b=dev
            if 200<=fake.count<350: return {'Левая':c['Левая']},t,b
            if 950<=fake.count<1100: return c,{'LHR-B':3},b
            if 1100<=fake.count<1200: return c,{'LHR-B':3,'LHR-other':2},b
            if fake.count>=1200: return c,{'LHR-A':3,'LHR-B':2},b
            return dev
        poses[1200:,[2,3]]=poses[1200:,[3,2]]
        target=self.root/'pico-room-1.txt'
        prior=capture.profile_text(['LHB-0','LHB-1','LHB-2'],['LHR-B','LHR-A'],np.zeros((5,3)),np.eye(3))
        target.write_text(prior)
        send=capture.LiveCapture.send
        def driver(session,op,value):
            send(session,op,value)
            status={'begin':'ready','sample':'capture','apply':'applied'}[op]
            if op=='apply':
                slot,body=value.split('\n',1)
                self.assertEqual(slot,'1')
                target.write_text(body)
            header=f'1 1 0 live {session.session} {status}'
            self.file.write_text(header+'\n'+self.file.read_text().split('\n',1)[1])
        with patch.object(vr,'init',return_value=fake),patch.object(vr,'shutdown'),patch.object(capture,'inventory',side_effect=reconnect),patch.object(capture.LiveCapture,'send',driver):
            capture.calibrate(self.root,['Правая','Левая'],events.append,lambda v,s:events.append(s),SimpleNamespace(wait=lambda s:False))
        self.assertIn('без перезапуска',events[-1])
        self.assertEqual(next((self.root/'profile-history').glob('*/pico-room-1.txt')).read_text(),prior)
        self.assertEqual(room_fit.read_profile(target).shape,(3,3))
        self.assertTrue(target.read_text().startswith('PICO3 3 2 '))
        self.assertFalse((self.root/'pico-room-2.txt').exists())
        self.assertEqual(fake.count,3000)
        self.assertEqual(sum(' / 30 с' in e for e in events),60)
        self.assertEqual(sum('Свободные движения' in e for e in events),50)
        self.assertEqual(sum('Держите руки неподвижно' in e for e in events),10)
        self.assertEqual(sum('Пауза •' in e for e in events),10)
        self.assertEqual(sum(e.startswith('Верх •') for e in events),30)
        self.assertEqual(sum(e.startswith('Низ •') for e in events),30)
        self.assertIn('Break',worker.translate('Пауза • Опустите руки к коленям • 10 с','en'))
        self.assertIn('LHR-B LHR-A',(self.root/'pico-room-1.txt').read_text())
        self.assertFalse((self.root/'pico-calibration.request').exists())

    def test_localized_worker(self):
        for model in ('PICO 4','PICO 4 Pro','PICO 4 Ultra'):
            with patch.object(setup,'run',side_effect=['List of devices attached\nNEW-MODEL device',model]) as call:
                self.assertEqual('USB connected • '+model,worker.usb_check(lambda ru,en:en))
                self.assertEqual(call.call_count,2)
        self.assertIn('Profile applied',worker.translate('Профиль применён без перезапуска.','en'))
        with patch.object(setup,'run',return_value='List of devices attached\nNEW-MODEL unauthorized'):
            with self.assertRaises(ValueError):worker.usb_check(lambda ru,en:en)
        out=self.root/'job'
        with patch.object(worker.diag,'LOCAL',self.root),patch.object(setup,'verify'),patch.object(setup,'running',return_value=False):
            worker.job('devices',out,'en')
            self.assertEqual(out.read_text(),'-1\nStart SteamVR.')
            worker.job('devices',out,'ru')
            self.assertEqual(out.read_text(encoding='utf-8'),'-1\nЗапустите SteamVR.')
        self.assertEqual(worker.translate('Ниже колен • 30 / 45 с','en'),'Below the knees • 30 / 45 s')

    def test_update_preserves_profiles(self):
        import zipfile
        resources=Path('build/assistant020')
        folder=self.root/'0.2.0'
        with zipfile.ZipFile(resources/'runtime.zip') as archive: archive.extractall(folder)
        driver=folder/'lhsync'
        worker=driver/setup.BIN/'PicoTools.exe'
        worker.write_bytes(b'old worker')
        exe=self.root/'new.exe'
        exe.write_bytes(b'new worker')
        profile=worker.parent/'pico-room-1.txt'
        profile.write_bytes(b'test profile')
        with patch.multiple(setup,DRIVER=driver,APP=self.root,RES=resources):
            with patch.object(setup,'running',return_value=True):
                with self.assertRaises(ValueError):setup.update_existing(exe)
            self.assertEqual(worker.read_bytes(),b'old worker')
            with patch.object(setup,'running',return_value=False):
                setup.update_existing(exe)
                setup.update_existing(exe)
            self.assertEqual(worker.read_bytes(),b'new worker')
            self.assertEqual(profile.read_bytes(),b'test profile')

    def test_bad_motion(self):
        for code in ('occluded','static','ambiguous'):
            p=samples(2)
            if code=='occluded': p[:1300,3]=np.nan
            if code=='static': p[:]=p[0]
            if code=='ambiguous': p=np.concatenate([p,p[:,2:3]],axis=1)
            with self.assertRaises(ValueError): solve(p,np.eye(3),np.zeros(3))

    def test_role(self):
        class Fake:
            def isTrackedDeviceConnected(self,i): return i<3
            def getTrackedDeviceClass(self,i): return [2,3,4][i]
            def getControllerRoleForTrackedDeviceIndex(self,i): return 2
            def getStringTrackedDeviceProperty(self,i,key):
                if key==vr.Prop_SerialNumber_String: return ['ABC','LHR-01','LHB-03'][i]
                return ['PICO 4','Vive','HTC V2-XD/XE'][i]
        c,t,s=inventory(Fake())
        self.assertEqual(c['Правая'],('ABC',0))
        self.assertEqual(s['LHB-03'],'1.0')
        self.assertEqual(t['LHR-01'],1)

    def test_switch_and_rollback(self):
        config=self.root/'vr.json'
        tool=self.root/setup.BIN/'vrpathreg.exe'
        tool.parent.mkdir(parents=True)
        tool.touch()
        a,b=self.root/'old',self.root/'new'
        for d in (a,b):
            (d/setup.BIN).mkdir(parents=True)
            (d/setup.BIN/'driver_lhsync.dll').touch()
        reg=dict(runtime=[str(self.root)],external_drivers=['other',str(a)])
        setup.atomic(config,reg)
        fail=False
        def fake(args):
            _,op,d=args
            if op=='removedriver': reg['external_drivers'].remove(str(d))
            elif d==b and fail: raise RuntimeError('simulated failure')
            else: reg['external_drivers'].append(str(d))
            setup.atomic(config,reg)
        with patch.object(setup,'CONFIG',config),patch.object(setup,'running',return_value=False),patch.object(setup,'run',fake):
            setup.switch(a,b)
            setup.switch(b,a)
            fail=True
            with self.assertRaises(RuntimeError): setup.switch(a,b)
            self.assertEqual(reg['external_drivers'],['other',str(a)])

    def test_archive(self):
        d=self.root/'lhsync'
        folder=d/setup.BIN
        folder.mkdir(parents=True)
        p=folder/'pico-room-1.txt'
        p.write_text('first')
        with patch.multiple(setup,DRIVER=d,APP=self.root,DATA=self.root/'data',CONFIG=self.root/'missing'), \
             patch.object(setup,'running',return_value=False),patch.object(setup,'registered',return_value=d):
            setup.archive_profiles(str)
            self.assertFalse(p.exists())
            setup.recover_profiles(str)
            self.assertEqual(p.read_text(),'first')
            p.write_text('second')
            with self.assertRaises(ValueError): setup.recover_profiles(str)
            self.assertEqual(p.read_text(),'second')

if __name__=='__main__': unittest.main()
