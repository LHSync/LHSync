"""Run from the PICO repo root after the CMake Windows Release build."""
from pathlib import Path
import sys, subprocess, json, zipfile, hashlib
import openvr

pkg=Path(sys.argv[1]).resolve()
assert (pkg/'VERSION').read_text().strip()=='2.0.0' and (pkg/'Headset/Launch.ps1').is_file()
out=Path('build/assistant020').resolve()
out.mkdir(parents=True,exist_ok=True)
dist=out/'dist'
files={}
for name in ['lhsync','Headset','third_party']:
    for f in (pkg/name).rglob('*'):
        if f.is_file() and f.suffix not in ('.cmd','.state','.request') and not f.name.startswith('pico-room-'):
            files[f.relative_to(pkg).as_posix()]=f
for name in ['VERSION','LICENSE','THIRD_PARTY_NOTICES.md']:
    files[name]=pkg/name
files['lhsync/bin/win64/driver_lhsync.dll']=Path('build/windows/hosts/steamvr/Release/driver_lhsync.dll')
files['lhsync/bin/win64/LHSync.exe']=Path('build/windows/bin/Release/LHSync.exe')
for name in ['Launch.ps1','service.sh','module.prop']:
    files['Headset/'+name]=Path('headsets/pico4/device')/name
files['Headset/p4daemon']=Path('build/pico4/p4daemon')
files['Headset/p4reader']=Path('build/pico4/p4reader')
site=Path(openvr.__file__).parent.parent
for p in site.glob('openvr-*.dist-info/licenses/LICENSE'):
    files['third_party/python-openvr-LICENSE']=p
for base in site.glob('numpy-*.dist-info/licenses'):
    for p in base.rglob('*'):
        if p.is_file(): files['third_party/numpy/'+p.relative_to(base).as_posix()]=p
for p in (Path(sys.base_prefix)/'tcl').glob('*/license.terms'):
    files['third_party/'+p.parent.name+'-license.terms']=p
files['third_party/python-LICENSE.txt']=Path(sys.base_prefix)/'LICENSE.txt'
manifest={}
with zipfile.ZipFile(out/'runtime.zip','w',zipfile.ZIP_DEFLATED) as z:
    for dest,path in sorted(files.items()):
        blob=path.read_bytes()
        manifest[dest]=hashlib.sha256(blob).hexdigest()
        z.writestr(dest,blob)
(out/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf8')
subprocess.run([sys.executable,'-m','PyInstaller','--noconfirm','--clean','--onefile','--windowed','--noupx',
    '--name','LHSync-PICO-0.2.0','--distpath',str(dist),'--workpath',str(out/'work'),'--specpath',str(out),
    '--add-data',str(out/'runtime.zip')+':.','--add-data',str(out/'manifest.json')+':.',
    '--add-binary',str(site/'openvr/libopenvr_api_64.dll')+':openvr',str(Path('tools/pico_worker.py').resolve())],check=True)

# Independent executable: no OpenVR/NumPy, no need to launch or install LHSync.
extra=[]
for name in ['adb.exe','AdbWinApi.dll','AdbWinUsbApi.dll','ADB-NOTICE.txt']:
    extra.extend(['--add-data',str(pkg/'Headset'/name)+':Headset'])
subprocess.run([sys.executable,'-m','PyInstaller','--noconfirm','--clean','--onefile','--windowed','--noupx',
    '--name','LHSync-Diagnostics','--distpath',str(dist),'--workpath',str(out/'support'),'--specpath',str(out),
    *extra,str(Path('tools/pico_diagnostics.py').resolve())],check=True)
