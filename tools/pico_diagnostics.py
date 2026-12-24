"""Local PICO support bundle. Never archive arbitrary log text or user files."""
from pathlib import Path
import ctypes, datetime, hashlib, json, os, re, subprocess, sys, tempfile, zipfile
from collections import Counter

LOCAL=Path(os.environ['LOCALAPPDATA'])
ADB_SHA='b4a6b455702684652cccf7b46258b29e653538904359a58fd4931cf3ef286b3f'
EVENTS=set("""app.start service.mode service.started service.stopped steamvr.app_start steamvr.tap_installed
steamvr.tap_removed host.started host.error hmd.found stations.source link.connected link.ended link.hello
link.failed link.connect_failed link.error headset.info headset.warning headset.error headset.state
camera.frame_period head.pose_break timing.restored timing.estimate timing.unsure station.epoch
room.mode room.steady_restart room.map_moved room.map_station_moved align.acquired align.fit_report
align.station_fit align.motion_denied align.candidate_refused level.step level.restored level.pending
pico.room_profile pico.reference pico.geometry pico.automatic pico.space_lock pico.space_update
pico.hand_lock pico.hand_check pico.hand_reset pico.hand_wait
pico.local_refit gravity.fit engine.realign engine.reset_room spots.acquiring""".split())
ENUM=set("""true false locked lock_lost acquired lost stopped aligned searching linked held timeout disconnected
closed failed error started connected disabled windows steamvr pico lighthouse openhouse unsupported
unknown not_found invalid refused active missing old busy reset ready offline waiting""".split())
NUM=set("""stations camera period_ms raw_station_poses readings duration_s median_deg worst_deg
held_out lag_ms median_mm p90_mm angle90_deg delta_mm controller_samples trackers matches
level_deg step_deg reading_deg turn_deg inliers pose_delay_ms left_ms right_ms ci_ms sightings gap_s epoch moved_mm support
frames spots used head_still head_fast large no_pose dim unsettled""".split())
ACTIONS=set('bootstrap native pc rollback check usb devices backup archive restore both right left report reportusb'.split())
STAGES=set('start update extract verify launch launched exit error done wifi magisk library copy optics frames restart network autostart capture solve'.split())
ERRORS={
 'Профиль применён':'profile_applied','Profile applied':'profile_applied',
 'Драйвер отклонил':'update_rejected','Driver rejected':'update_rejected',
 'Нет подтверждения драйвера':'update_unconfirmed','Driver did not confirm':'update_unconfirmed',
 'PXR camera library':'camera_library','Incompatible PXR':'camera_calibration','No live frames':'camera_frames',
 'No PICO camera link':'camera_link','Connect the headset to Wi-Fi':'wifi','ADB command failed':'adb_failed',
 'Magisk':'magisk','Проверьте USB':'usb_authorization','Подключите один':'usb_count','отсутствует или изменён':'file_integrity',
 'Unexpected file':'version_mismatch','Нет ответа драйвера':'driver_offline','Дождитесь совмещения':'waiting_alignment',
 'Изменилось совмещение':'alignment_changed','Состав станций':'stations_changed','Состав устройств':'devices_changed',
 'Проверьте выбранные':'missing_devices','Нет надёжного':'no_gain','No reliable improvement':'no_gain',
 'Мало согласованных':'poor_coverage','потери трекинга':'tracking_loss','жёсткость':'mount_rejected',
 'Нужно больше':'motion_range','Не удалось однозначно':'ambiguous_pair','Запись отменена':'cancelled',
 'Закройте SteamVR':'steamvr_active','Запустите SteamVR':'steamvr_offline','Уже активен':'profile_active',
 'Перезапустите SteamVR':'profile_saved','Restart SteamVR':'profile_saved','Свободные движения':'capture',
 'Free movement':'capture','Получение':'capture','Установите драйвер':'driver_not_registered',
 'Отказано в доступе':'permission','Permission denied':'permission'}
def stamp():
    return datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')
def tail(path,limit=524288):
    try:
        with path.open('rb') as f:
            f.seek(max(0,f.seek(0,2)-limit))
            return f.read(limit).decode('utf-8','replace')
    except OSError: return ''
def version(s):
    return s if re.fullmatch(r'v?\d{1,3}(?:\.\d{1,5}){1,2}',s) else 'unknown'
def model(s):
    m=re.search(r'\bpico[ _-]*4(?:[ _-]*(ultra|pro))?\b',s,re.I)
    return 'PICO 4'+(' '+m[1].title() if m[1] else '') if m else 'unknown'
def classify(s):
    return next((v for k,v in ERRORS.items() if k in s),'other')
def record(action,stage,err=None,code=None):
    """Bounded local breadcrumbs. Logging must not break a capture or startup."""
    try:
        if action not in ACTIONS or stage not in STAGES: return
        d=LOCAL/'LHSync'
        d.mkdir(parents=True,exist_ok=True)
        p=d/'pico-support.log'
        if p.exists() and p.stat().st_size>131072: p.replace(p.with_suffix('.previous'))
        row=[stamp(),action,stage]
        if err is not None:
            row.append(classify(str(err)))
            row.append(type(err).__name__ if type(err).__module__ in ('builtins','subprocess','zipfile') else 'Exception')
            tr=err.__traceback__
            while tr:
                source=Path(tr.tb_frame.f_code.co_filename).stem
                if source in ('assistant_setup','pico_worker','capture','pico_calibrate','pico_diagnostics'):
                    where=source+'@'+str(tr.tb_lineno)
                tr=tr.tb_next
            if 'where' in locals(): row.append(where)
            code=getattr(err,'winerror',None) or getattr(err,'errno',None)
        if isinstance(code,int): row.append('code='+str(code))
        with p.open('a',encoding='utf8') as f: f.write(' '.join(row)+'\n')
    except Exception: pass

def breadcrumbs(data):
    out=[]
    for file in ('pico-support.previous','pico-support.log'):
        for line in tail(data/file,135000).splitlines():
            fields=line.split()
            if len(fields)<4 or fields[2] not in ACTIONS or fields[3] not in STAGES: continue
            if not re.fullmatch(r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d',' '.join(fields[:2])): continue
            safe=fields[:4]
            for f in fields[4:]:
                if (f in ERRORS.values() or f in ('other','OSError','ValueError','TimeoutExpired','FileNotFoundError',
                    'PermissionError','BadZipFile','RuntimeError','Exception','ImportError','ModuleNotFoundError') or
                    re.fullmatch(r'code=-?\d{1,10}|(?:assistant_setup|pico_worker|capture|pico_calibrate|pico_diagnostics)@\d{1,5}',f)):
                    safe.append(f)
            out.append(' '.join(safe))
    return out[-400:]

def events(text):
    rows=[]
    for line in text.splitlines():
        m=re.match(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) ([a-z_.]+)\b',line)
        if not m or m[2] not in EVENTS: continue
        row=dict(time=m[1],event=m[2])
        for k,a,b in re.findall(r' ([a-z_0-9]+)=(?:"([^"]{0,120})"|([^ "\r\n]+))',line[:1200]):
            v=a or b
            if k=='model': row[k]=model(v)
            elif k in ('firmware','version','module','part'): row[k]=version(v)
            elif k in NUM and re.fullmatch(r'-?\d{1,6}(?:\.\d{1,6})?',v): row[k]=float(v)
            elif k in ('reason','result','driver','origin','mode','state','present','host','streamer','hello','frames','active','held','sightings_dropped') and v in ENUM: row[k]=v
        for key in ('short exposures','lhsight exited','restarting','unsupported','timed out','permission denied','connection refused','missing reader'):
            if key in line.lower(): row['detail']=key; break
        rows.append(row)
    return rows

def jobs(data):
    rows=[]
    try: paths=sorted((p for p in data.glob('pico-job-*') if re.fullmatch(r'pico-job-\d+-\d+',p.name)),
                     key=lambda p:p.stat().st_mtime,reverse=True)[:30]
    except OSError: return rows
    for p in paths:
        try:
            s=tail(p,6000)
            progress=int(s.splitlines()[0])
            if not -1<=progress<=100: continue
            row=dict(time=datetime.datetime.fromtimestamp(p.stat().st_mtime).strftime('%Y-%m-%d %H:%M:%S'),
                     progress=progress,result=classify(s))
            for k,pat in [('controllers',r'(?:Контроллеры PICO|PICO controllers) — (\d{1,2})\b'),
                          ('trackers',r'(?:трекеры|trackers) — (\d{1,2})\b'),('stations',r'(?:станции|base stations) — (\d{1,2})\b')]:
                m=re.search(pat,s)
                if m:row[k]=int(m[1])
            row['accepted_pct']=[int(v) for v in re.findall(r'(?:Принято|Accepted) (\d{1,3})%',s)[:2]]
            if 'Две зоны' in s or 'Two zones' in s: row['zones']=2
            if 'Общая поправка' in s or 'Shared correction' in s: row['zones']=1
            for k,word in [('median_mm','Медиана|Median'),('p95_mm','95%|95-й процентиль|95th percentile'),
                           ('low_mm','внизу|low range'),('still_mm','в покое|(?<!upper )at rest'),
                           ('low_still_mm','Внизу без движения|Still at low height'),
                           ('upper_mm','Вверху|Upper range'),('upper_still_mm','вверху без движения|upper at rest')]:
                pairs=re.findall(r'(?:'+word+r') (\d{1,4}\.\d) → (\d{1,4}\.\d) (?:мм|mm)',s)
                if pairs: row[k]=[[float(a),float(b)] for a,b in pairs[:2]]
            rows.append(row)
        except (ValueError,IndexError,OSError): pass
    return rows

def usb_details(folder):
    # Only use known bundled platform tools. No root, logcat, installs or writes.
    adb=folder/'adb.exe'
    trusted={'adb.exe':ADB_SHA,'AdbWinApi.dll':'c1d653030b4bde65d3e07e4d0b0979e17be56df1436cdd15528630f27808050d',
             'AdbWinUsbApi.dll':'0710e894d9b40f71a670c13c694079d564c92c1279da382cfe4850983aaebe1b'}
    try:
        for name,digest in trusted.items():
            if hashlib.sha256((folder/name).read_bytes()).hexdigest()!=digest: return {'status':'adb_unverified'}
        def run(*args):
            r=subprocess.run([str(adb),*args],capture_output=True,timeout=5,creationflags=subprocess.CREATE_NO_WINDOW)
            if r.returncode: raise OSError()
            return r.stdout.decode('utf8','replace').strip()
        devices=[l.split() for l in run('devices').splitlines() if len(l.split())==2]
        if len(devices)!=1: return {'status':'no_single_device'}
        serial,state=devices[0]
        if ':' in serial or '._tcp' in serial: return {'status':'usb_required'}
        if state!='device':return {'status':'unauthorized' if state=='unauthorized' else 'offline'}
        def prop(key): return run('-s',serial,'shell','getprop',key)
        result=dict(status='connected',model=model(prop('ro.product.model')),firmware=version(prop('ro.build.display.id')))
        abi=prop('ro.product.cpu.abi')
        sdk=prop('ro.build.version.sdk')
        result['abi']=abi if abi in ['arm64-v8a','armeabi-v7a','x86','x86_64'] else 'unknown'
        if re.fullmatch(r'\d\d',sdk):result['android_sdk']=int(sdk)
        result['pxr_library_visible_to_adb']=run('-s',serial,'shell','test -r /system/lib64/libtrackingclient.pxr.so && echo OK || echo UNKNOWN')=='OK'
        return result
    except FileNotFoundError:return {'status':'adb_not_installed'}
    except subprocess.TimeoutExpired:return {'status':'timeout'}
    except OSError:return {'status':'adb_error'}

def build_report(local,usb=False,adb_folder=None):
    data=local/'LHSync'
    folder=local/'LHSync-Assistant/0.2.0'
    binary=folder/'lhsync/bin/win64'
    log=events(tail(data/'lhsync.log',2*1024*1024))
    start=max((i for i,r in enumerate(log) if r['event']=='service.started'),default=0)
    session=log[start:]
    def last(name,key,default='unknown'):
        return next((r[key] for r in reversed(session) if r['event']==name and key in r),default)
    profiles=[p for p in binary.glob('pico-room-*.txt') if re.fullmatch('pico-room-[0-9]+[.]txt',p.name)]
    profile=dict(saved=bool(profiles),count=len(profiles),last_session_active=last('pico.room_profile','active','unconfirmed'))
    profile['automatic']=last('pico.automatic','active')
    if profile['automatic']=='true': profile['last_session_active']='false'
    if profiles and session:
        try:
            profile['newer_than_session']=max(datetime.datetime.fromtimestamp(p.stat().st_mtime).strftime('%Y-%m-%d %H:%M:%S') for p in profiles)>session[0]['time']
        except OSError: pass
    summary=dict(format=1,collector='LHSync PICO 0.2.0 diagnostics 1',generated_local=stamp(),
                 windows_build=sys.getwindowsversion().build if hasattr(sys,'getwindowsversion') else None,
                 components={},profile=profile,registration='unknown',
                 last_session={k:last('link.hello',k) for k in ('model','firmware','module')},
                 usb={'status':'not_requested'},counts=Counter(r['event'] for r in session))
    summary['last_session'].update(source=last('stations.source','driver'),stations_at_link=last('headset.state','stations'),
                                  last_alignment_report=last('align.fit_report','state'),service=last('service.started','version'))
    try:
        ps=subprocess.run([str(Path(os.environ['SystemRoot'])/'System32/tasklist.exe'),'/FO','CSV','/NH'],
                          capture_output=True,timeout=6,creationflags=subprocess.CREATE_NO_WINDOW).stdout.lower()
        summary['running']={n:('"'+n.lower()+'"' ).encode() in ps for n in
                            ('vrserver.exe','LHSync.exe','openhouse-basestations.exe','PICO Connect.exe')}
    except (OSError,KeyError,subprocess.TimeoutExpired,AttributeError):pass
    for name in ['lhsync/bin/win64/LHSync.exe','lhsync/bin/win64/PicoTools.exe','lhsync/bin/win64/driver_lhsync.dll',
                 'Headset/p4reader','Headset/p4daemon','Headset/Launch.ps1','Headset/service.sh']:
        p=folder/name
        try: component=hashlib.sha256(p.read_bytes()).hexdigest()[:16] if p.stat().st_size<100000000 else 'unexpected_size'
        except FileNotFoundError:component='missing'
        except OSError:component='unreadable'
        summary['components'][p.name]=component
    try:
        config=json.loads((local/'openvr/openvrpaths.vrpath').read_text(encoding='utf-8-sig'))
        paths=[Path(v) for v in config.get('external_drivers',[]) if v and Path(v).name.lower()=='lhsync']
        summary['registration']='multiple' if len(paths)>1 else '0.2.0' if folder/'lhsync' in paths else 'other' if paths else 'none'
        logdir=(config.get('log') or [''])[0]
        if isinstance(logdir,str) and re.match(r'^[A-Za-z]:[\\/]',logdir):
            server=tail(Path(logdir)/'vrserver.txt',2097152).lower()
            monitor=tail(Path(logdir)/'vrmonitor.txt').lower()
            states=re.findall(r"to 'steamvrsystemstate_(ready|notready|connecting|shutdown)'",monitor)
            summary['steamvr']={'last_state':states[-1] if states else 'unknown',
                 'driver_load_seen':'loaded server driver lhsync' in server,
                 'driver_errors':sum('lhsync' in l and '[error]' in l and '[input]' not in l for l in server.splitlines()),
                 'input_binding_errors':sum('lhsync' in l and '[error]' in l and '[input]' in l for l in server.splitlines()),
                 'rejected_light_frames_warnings':server.count('well-lit frames rejected')}
    except (OSError,ValueError,TypeError,AttributeError,KeyError):pass
    if usb:summary['usb']=usb_details(adb_folder or folder/'Headset')
    timeline=breadcrumbs(data)
    recent=jobs(data)
    if profile['automatic']=='true':
        profile['status']='automatic_no_manual_offsets'
    elif profile['saved']:
        if profile['last_session_active']=='true':profile['status']='active_in_last_session'
        elif profile.get('newer_than_session'): profile['status']='saved_unconfirmed'
        elif profile['last_session_active']=='false':profile['status']='inactive_in_last_session'
        else:profile['status']='not_confirmed'
    else:profile['status']='no_profile'
    summary['last_operation']=timeline[-1] if timeline else None
    return {'summary.json':summary,'events.json':log[-2000:],'measurements.json':recent,
            'startup-and-actions.txt':'\n'.join(timeline)+'\n'}

def export(local=None,usb=False,adb_folder=None):
    local=local or LOCAL
    files=build_report(local,usb,adb_folder)
    dest=local/'LHSync/reports'
    try: dest.mkdir(exist_ok=True,parents=True)
    except OSError:dest=Path(tempfile.gettempdir())
    name='LHSync-PICO-'+datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')+'.zip'
    try: handle=(dest/name).open('xb')
    except OSError:
        dest=Path(tempfile.gettempdir())
        handle=(dest/name).open('xb')
    with handle,zipfile.ZipFile(handle,'w',zipfile.ZIP_DEFLATED) as z:
        for key,value in files.items():
            z.writestr(key,value if isinstance(value,str) else json.dumps(value,ensure_ascii=False,indent=2))
    return dest/name

def reveal(path):
    try:subprocess.Popen([str(Path(os.environ['SystemRoot'])/'explorer.exe'),'/select,',str(path)])
    except OSError:pass

def main():
    if sys.argv[1:]==['--export']:
        export()
        return
    box=ctypes.windll.user32.MessageBoxW
    title='LHSync PICO • Diagnostics'
    choice=box(None,'Создать ZIP и добавить данные шлема по USB? «Нет» — только ПК.\nМодель, ОС, архитектура и наличие библиотеки камер. Без root и отправки.\n\nInclude headset details via USB? No = PC only.\nModel, OS, CPU architecture and camera library visibility. No root or upload.',title,0x123)
    if choice not in (6,7):return
    try:
        included=Path(getattr(sys,'_MEIPASS','.'))/'Headset'
        path=export(usb=choice==6,adb_folder=included if (included/'adb.exe').is_file() else None)
        reveal(path)
        box(None,'ZIP сохранён на ПК. Отправьте его вручную.\nSaved locally. Share the ZIP manually.\n\n'+str(path),title,64)
    except Exception as e:
        box(None,'Не удалось создать ZIP / Cannot save ZIP\n'+type(e).__name__,title,16)
        raise

if __name__=='__main__':main()
