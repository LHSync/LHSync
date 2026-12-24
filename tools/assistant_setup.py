import hashlib, json, os, re, shutil, subprocess, sys, tempfile, zipfile, ipaddress
from datetime import datetime
from pathlib import Path
from pico_calibrate import require

RES=Path(__file__).resolve().parent
LOCAL=Path(os.environ['LOCALAPPDATA'])
APP=LOCAL/'LHSync-Assistant'
DATA=LOCAL/'LHSync'
CONFIG=LOCAL/'openvr/openvrpaths.vrpath'
DRIVER=APP/'0.2.0'/'lhsync'
BIN=Path('bin/win64')
HISTORY=APP/'previous-0.2.0.json'
SYSTEM=Path(os.environ['SystemRoot'])/'System32'

def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))

def atomic(path,obj):
    with tempfile.NamedTemporaryFile('w',dir=path.parent,encoding='utf-8',delete=False) as f:
        json.dump(obj,f,ensure_ascii=False,indent=2)
    Path(f.name).replace(path)

def run(args,timeout=20,env=None):
    r=subprocess.run([str(x) for x in args],capture_output=True,timeout=timeout,env=env,
                     creationflags=subprocess.CREATE_NO_WINDOW)
    output=(r.stdout+r.stderr).decode('utf-8','replace').strip()
    require(r.returncode==0,output[-600:] or f'Код ошибки {r.returncode}')
    return r.stdout.decode('utf-8','replace').strip()

def running():
    return 'vrserver.exe' in run([SYSTEM/'tasklist.exe','/FI','IMAGENAME eq vrserver.exe','/NH']).lower()

def registered():
    require(CONFIG.is_file(),'Сначала установите и запустите SteamVR.')
    paths={Path(x).resolve() for x in read(CONFIG).get('external_drivers') or [] if x}
    known=[x for x in paths if (x/BIN/'driver_lhsync.dll').is_file() or x.name.lower()=='lhsync']
    require(len(known)<=1,'В SteamVR несколько версий LHSync. Проверьте регистрацию драйверов.')
    return next(iter(known),None)

def backup(old,log):
    dest=APP/'Backups'/datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    dest.mkdir(parents=True)
    for path in [CONFIG,*DATA.glob('*.json'),*DATA.glob('headsets/*/state.json')]:
        if not path.is_file(): continue
        target=dest/path.relative_to(LOCAL)
        target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(path,target)
    if old:
        (dest/'profiles').mkdir()
        for p in (old/BIN).glob('pico*'):
            if p.is_file() and p.suffix in ('.txt','.enable','.tracker-backup'):
                shutil.copy2(p,dest/'profiles'/p.name)
    atomic(dest/'driver.json',str(old) if old else None)
    log('Резервная копия • '+str(dest))
    return dest

def verify(folder):
    for rel,sha in read(RES/'manifest.json').items():
        file=folder/rel
        require(file.is_file() and hashlib.sha256(file.read_bytes()).hexdigest()==sha,
                f'Файл отсутствует или изменён — {rel}.')

def update_existing(exe):
    """Upgrade only known 0.2.0 binaries. Leave runtime state and profiles in place."""
    folder=DRIVER.parent
    if not folder.exists(): return
    old={
        'Headset/Launch.ps1':'1afd87b8fb770398941193b8ae689f5b6384d0a02d63cb13f4168f4af5bed52e',
        'Headset/module.prop':'e4fe7a63ef4e4774867981e4bc272215b671ee93003bab99e444d5f60899f977',
        'Headset/p4daemon':'1f176e4772efcb650dc0e599c6c2d1141113fc9a0c8da22a51b8102def63ac0a',
        'Headset/service.sh':'8f0c9bb1ce10a2cdf6fad548779f175ccd01d1fcee18cd5ec517c41ca7bc80c2',
        'lhsync/bin/win64/LHSync.exe':'752b21f7d1c65da81e2da8b213d112738ac0a6ff105e47d3f47e173a11263198',
        'lhsync/bin/win64/driver_lhsync.dll':'b9037ae6729206db86ae8272c0850bbd8fb61f30e4834ef885344bb7acf9cde8'}
    changes=[]
    for rel,want in read(RES/'manifest.json').items():
        file=folder/rel
        have=hashlib.sha256(file.read_bytes()).hexdigest()
        if have==want: continue
        free={'lhsync/bin/win64/LHSync.exe':'c2ec09ef2edfc78cc55c0343720481db3d80dc3285f9a4176fcd353e880e5e07',
              'lhsync/bin/win64/driver_lhsync.dll':'b01b138fb8c328f48955f1db8308e2036c5a3c1503d3ef8365b0ceb528b4f9eb',
              'Headset/Launch.ps1':'2eef2f77d20d9bbc0222b3205784e8e13ff4cb38df054487d9d566915b37b7a3'}
        diagnostics={'lhsync/bin/win64/LHSync.exe':'2b127f3c2e88381fd7bd72cfeac3163aa9fc9bf8dff47385c9729f279ad5218b',
                     'Headset/Launch.ps1':'f1ad0c8370500f75759b2a3e8dfbb02402cd5c43002337efe8c55d35213b0ba0'}
        live={'lhsync/bin/win64/LHSync.exe':'7f2f9b80d35f37ab2f888d99efb0133df9ffb93814587d2eeb39dcc7d5781679',
              'lhsync/bin/win64/driver_lhsync.dll':'4b187925faf6376c4a398b5141fe6060f88f3a1c514be1ad7147fe11a232c9e4'}
        capture60={'lhsync/bin/win64/LHSync.exe':'161ba86fe962a378aa73e10f184c6b2803b4432e92d568571bc6979f9b008d3a',
                   'lhsync/bin/win64/driver_lhsync.dll':'6772fae99dfa5d2c8f9a65d1249edf588a1d627bef5a8a7dfeee429a022889b9'}
        tilt={'lhsync/bin/win64/driver_lhsync.dll':'deb01e2ba2c80e7adc7bf560f8857328065a6c66639fd9c68c12514c62bde3e7'}
        zones={'lhsync/bin/win64/LHSync.exe':'99d9de28888ec1ea9985e65890afd173d5f696a2e0a041bbd3dc3fe6d580d8b4',
               'lhsync/bin/win64/driver_lhsync.dll':'07de45781695d69971b0b274903ff2fdde00741560cd15456bb127ce3f03d2cd'}
        require(have in (old.get(rel),free.get(rel),diagnostics.get(rel),live.get(rel),capture60.get(rel),tilt.get(rel),zones.get(rel)),'Unexpected file: '+rel)
        changes.append(rel)
    worker='lhsync/bin/win64/PicoTools.exe'
    if (folder/worker).exists() and hashlib.sha256((folder/worker).read_bytes()).digest()!=hashlib.sha256(exe.read_bytes()).digest():
        changes.append(worker)
    if not changes: return
    require(not running(),'Закройте SteamVR и LHSync перед обновлением. / Close SteamVR and LHSync before updating.')
    dest=APP/'Backups'/datetime.now().strftime('update-%Y%m%d-%H%M%S-%f')
    with tempfile.TemporaryDirectory(dir=APP) as tmp:
        src=Path(tmp)
        with zipfile.ZipFile(RES/'runtime.zip') as archive: archive.extractall(src)
        verify(src)
        shutil.copyfile(exe,src/worker)
        for rel in changes:
            (dest/rel).parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(folder/rel,dest/rel)
        done=[]
        try:
            for rel in changes:
                (src/rel).replace(folder/rel)
                done.append(rel)
            verify(folder)
        except Exception:
            for rel in reversed(done):
                shutil.copy2(dest/rel,src/rel)
                (src/rel).replace(folder/rel)
            raise

def stage():
    folder=DRIVER.parent
    if not folder.exists():
        APP.mkdir(parents=True,exist_ok=True)
        with tempfile.TemporaryDirectory(dir=APP) as tmp:
            src=Path(tmp)/'bundle'
            with zipfile.ZipFile(RES/'runtime.zip') as archive:
                archive.extractall(src)
            verify(src)
            src.rename(folder)
    verify(folder)

def switch(old,new):
    require(not running(),'Закройте SteamVR перед переключением.')
    require(registered()==old,'Регистрация изменилась. Обновите состояние.')
    tool=Path(read(CONFIG)['runtime'][0])/BIN/'vrpathreg.exe'
    require(tool.is_file(),'В папке SteamVR отсутствует vrpathreg.exe.')
    for d in (old,new):
        if d: require((d/BIN/'driver_lhsync.dll').is_file(),f'Не найден драйвер в {d}.')
    if new==old: return
    def has(d):
        return d in {Path(p).resolve() for p in read(CONFIG).get('external_drivers') or [] if p}
    try:
        if old:
            run([tool,'removedriver',old])
            require(not has(old),'SteamVR не снял прежнюю регистрацию.')
        if new: run([tool,'adddriver',new])
        require(registered()==new,'SteamVR не подтвердил переключение.')
    except Exception as e:
        try:
            if new and has(new): run([tool,'removedriver',new])
            if old and not has(old): run([tool,'adddriver',old])
            require(registered()==old,'Проверьте список драйверов SteamVR.')
        except Exception as rollback:
            raise RuntimeError(f'{e}\nНе удалось вернуть регистрацию. {rollback}') from e
        raise

def install(log,old,restore=False):
    require(not running(),'Сначала закройте SteamVR.')
    if restore:
        require(old==DRIVER and HISTORY.is_file(),'Нет сохранённого переключения.')
        previous=read(HISTORY)
        new=Path(previous) if previous else None
    else:
        stage()
        new=DRIVER
    if old==new:
        log('Драйвер уже зарегистрирован. Целостность проверена.')
        return
    backup(old,log)
    if not restore: atomic(HISTORY,str(old) if old else None)
    switch(old,new)
    log('Зарегистрирован драйвер • '+str(new) if new else 'Регистрация LHSync снята.')

def archive_profiles(log):
    require(not running() and registered()==DRIVER,'Закройте SteamVR и выберите драйвер Assistant.')
    path=DRIVER/BIN
    files=[f for f in path.glob('pico-room-*.txt') if re.fullmatch(r'pico-room-\d+\.txt',f.name)]
    require(files,'Нет профилей мастера.')
    dest=backup(DRIVER,log)/'inactive-0.2.0'
    dest.mkdir()
    for f in files: f.rename(dest/f.name)
    log('Профили перенесены в '+str(dest))

def recover_profiles(log,selected=None):
    require(not running() and registered()==DRIVER,'Закройте SteamVR и выберите драйвер Assistant.')
    folder=DRIVER/BIN
    require(not list(folder.glob('pico-room-*.txt')),'Сначала сохраните действующие профили кнопкой «В архив».')
    archives=sorted((APP/'Backups').glob('*/inactive-0.2.0'),reverse=True)
    require(archives,'Архив не найден.')
    archive=archives[0] if selected is None else selected if selected.name=='inactive-0.2.0' else selected/'inactive-0.2.0'
    require(archive in archives,'Выберите архив профилей с подпапкой inactive.')
    files=[f for f in archive.glob('pico-room-*.txt') if re.fullmatch(r'pico-room-\d+\.txt',f.name)]
    require(files,'В архиве нет профилей.')
    copied=[]
    try:
        for f in files:
            dest=folder/f.name
            with dest.open('xb') as stream:
                copied.append(dest)
                stream.write(f.read_bytes())
    except Exception:
        for f in copied: f.unlink(missing_ok=True)
        raise
    log(f'Восстановлено профилей — {len(files)}. Перезапустите SteamVR.')

def headset(log):
    require(not running(),'Закройте SteamVR перед установкой модуля.')
    stage()
    folder=DRIVER.parent/'Headset'
    adb=folder/'adb.exe'
    devices=[s.split() for s in run([adb,'devices']).splitlines()[1:] if s.strip()]
    require(len(devices)==1,'Подключите один шлем по USB. Отключите другие ADB-устройства.')
    serial,status=devices[0][:2]
    require(status=='device' and ':' not in serial and '._tcp' not in serial,'Проверьте USB и подтвердите отладку в шлеме.')
    env=dict(os.environ,P4MODE='Install',P4FOLDER=str(folder),ANDROID_SERIAL=serial)
    ps=SYSTEM/'WindowsPowerShell/v1.0/powershell.exe'
    # Same entry point as the packaged Headset/Install.cmd, without interactive pause.
    command="""try { & ([scriptblock]::Create([IO.File]::ReadAllText((Join-Path $env:P4FOLDER 'Launch.ps1')))) } catch { Write-Output $_; exit 1 }"""
    backup(registered(),log)
    log('Разрешите доступ Magisk в шлеме. Проверяю камеры PXR…')
    import pico_diagnostics as diag
    try:
        output=run([ps,'-NoProfile','-NonInteractive','-Command',command],180,env)
    except Exception as exc:
        for marker in re.findall(r'(?m)^LH_STAGE=([a-z]+)',str(exc)): diag.record('usb',marker)
        raise
    for marker in re.findall(r'(?m)^LH_STAGE=([a-z]+)',output): diag.record('usb',marker)
    m=re.search(r'PICO ([\d.]+) / PC ([\d.]+)',output)
    require(m and 'Wi-Fi autostart installed' in output,'Модуль не подтвердил установку. Проверьте Wi-Fi и Magisk.')
    ip=str(ipaddress.IPv4Address(m[1]))
    cfg=DATA/'settings.json'
    obj=read(cfg)
    hosts=obj.setdefault('hosts',[])
    if ip not in hosts:
        hosts.append(ip)
        atomic(cfg,obj)
    log(f'Связь с камерой проверена • PICO {ip} / ПК {m[2]}\nАвтозапуск установлен. Можно отключить USB.')
