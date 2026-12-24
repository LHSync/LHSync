from pathlib import Path
import tempfile,unittest,zipfile,json,os
from unittest.mock import patch
from types import SimpleNamespace
import pico_diagnostics as diag

class Reports(unittest.TestCase):
    def setUp(self):
        t=tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root=Path(t.name)
        self.data=self.root/'LHSync'
        self.data.mkdir()
        (self.root/'openvr').mkdir()
    def test_missing_and_broken(self):
        (self.root/'openvr/openvrpaths.vrpath').write_text('invalid')
        with patch.object(diag,'usb_details',side_effect=AssertionError):
            z=diag.export(self.root)
        with zipfile.ZipFile(z) as f:
            self.assertIsNone(f.testzip())
            summary=json.loads(f.read('summary.json'))
            self.assertEqual(summary['registration'],'unknown')
            self.assertEqual(summary['usb']['status'],'not_requested')
            self.assertEqual(summary['components']['LHSync.exe'],'missing')
    def test_allowlist(self):
        (self.data/'lhsync.log').write_text(
            '2026-01-02 04:05:06 link.hello model="PICO 4 Ultra" firmware=5.13.8 address=192.168.11.44 id=87654321\n'
            '2026-01-02 04:05:06 pico.room_profile active=true\n'
            '2026-01-02 04:05:06 service.started version=2.0.0\n'
            '2026-01-02 04:05:07 link.hello model="PICO 4 Pro" firmware=5.14.9 text="PRIVATE"\n'
            '2026-01-02 04:05:08 align.acquired tx_m=2.34567 station=PRIVATE\n'
            '2026-01-02 04:05:09 headset.warning text="PRIVATE"\n')
        (self.data/'settings.json').write_text('PRIVATE')
        (self.data/'pico-job-1-2').write_text('100\nLHR-ABCDEF LHB-ABCDEF PRIVATE\nПринято 81% • Медиана 12.3 → 8.3 мм, внизу 33.3 → 12.3 мм, в покое 9.0 → 3.2 мм\npico-room-1.txt • Перезапустите SteamVR',encoding='utf8')
        with patch.object(diag,'LOCAL',self.root):
            diag.record('usb','frames')
            diag.record('bootstrap','error',ValueError('C:\\Users\\PRIVATE\\secret'))
        with zipfile.ZipFile(diag.export(self.root)) as z:
            alltext=b''.join(z.read(n) for n in z.namelist()).decode()
            for word in ('PRIVATE','192.168.11.44','87654321','2.34567','ABCDEF','secret'):
                self.assertNotIn(word,alltext)
            self.assertIn('PICO 4 Ultra',alltext)
            self.assertIn('PICO 4 Pro',alltext)
            self.assertIn('usb frames',alltext)
            self.assertEqual(json.loads(z.read('summary.json'))['profile']['last_session_active'],'unconfirmed')
            m=json.loads(z.read('measurements.json'))[0]
            self.assertEqual(m['accepted_pct'],[81])
            self.assertEqual(m['low_mm'],[[33.3,12.3]])
            self.assertEqual(m['still_mm'],[[9.,3.2]])
    def test_low_stationary_measurements(self):
        job=self.data/'pico-job-1-3'
        for label,unit in [('Внизу без движения','мм'),('Still at low height','mm')]:
            job.write_text(f'100\n{label} 22.0 → 17.0 {unit}\n{label} 19.0 → 15.0 {unit}',encoding='utf8')
            self.assertEqual(diag.jobs(self.data)[0]['low_still_mm'],[[22.,17.],[19.,15.]])

    def test_profile_state(self):
        d=self.root/'LHSync-Assistant/0.2.0/lhsync/bin/win64'
        d.mkdir(parents=True)
        (d/'pico-room-1.txt').write_text('LHR-PRIVATE')
        (self.data/'lhsync.log').write_text('2026-01-02 04:05:07 pico.room_profile active=true\n')
        profile=diag.build_report(self.root)['summary.json']['profile']
        self.assertTrue(profile['saved'])
        self.assertEqual(profile['last_session_active'],'true')
        with (self.data/'lhsync.log').open('a') as f:
            f.write('2026-01-02 04:05:08 pico.automatic active=true\n')
        p=diag.build_report(self.root)['summary.json']['profile']
        self.assertTrue(p['saved'])
        self.assertEqual(p['status'],'automatic_no_manual_offsets')
        self.assertEqual(p['last_session_active'],'false')
    def test_models(self):
        for name in ('PICO 4','PICO 4 Pro','PICO 4 Ultra'):
            self.assertEqual(diag.model(name),name)
        self.assertEqual(diag.model('other serial'),'unknown')
        self.assertEqual(diag.version('192.168.1.55'),'unknown')
    def test_optional_usb(self):
        folder=Path(__file__).resolve().parents[1]/'build/assistant020/runtime.zip'
        with zipfile.ZipFile(folder) as z:
            for n in ('adb.exe','AdbWinApi.dll','AdbWinUsbApi.dll'):z.extract('Headset/'+n,self.root)
        def run(*a,**k):
            return SimpleNamespace(returncode=0,stdout=next(out))
        for first,state in [(b'List of devices attached\nalpha unauthorized','unauthorized'),
                            (b'List of devices attached\nalpha device\nbeta device','no_single_device'),
                            (b'List of devices attached\nalpha device','connected')]:
            out=iter([first,b'PICO 4 Ultra',b'5.14.9',b'arm64-v8a',b'34',b'OK'])
            with patch.object(diag.subprocess,'run',side_effect=run):
                details=diag.usb_details(self.root/'Headset')
                self.assertEqual(details['status'],state)
                self.assertNotIn('alpha',str(details))
                if state=='connected':self.assertEqual(details['model'],'PICO 4 Ultra')
if __name__=='__main__':unittest.main()
