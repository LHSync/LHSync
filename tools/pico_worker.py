"""PICO 0.2.0 bootstrap and noninteractive background jobs for the native LHSync UI."""
from pathlib import Path
import ctypes, hashlib, os, re, shutil, subprocess, sys, tempfile, time
import pico_diagnostics as diag
try:
    from capture import calibrate, inventory, summary, require, vr
    import assistant_setup as setup
except Exception as error:
    diag.record('bootstrap','error',error)
    raise

BIN=setup.DRIVER/setup.BIN
EXE=Path(sys.executable)
CAPTURE={'both':['Правая','Левая'],'left':['Левая'],'right':['Правая']}

def translate(s,lang):
    if lang=='ru': return s
    replacements=[
        ('Профиль применён без перезапуска.','Profile applied immediately.'),
        ('Профиль применён','Profile applied'),
        ('Принято','Accepted'),
        ('Пауза • Опустите руки к коленям','Break • Lower your hands towards your knees'),
        ('Держите руки неподвижно','Hold your hands still'),
        ('Две зоны','Two zones'),('Общая поправка','Shared correction'),
        ('ошибка выросла вверху без движения','upper stationary error increased'),
        ('ошибка выросла вверху','upper error increased'),
        ('Вверху','Upper range'),('вверху без движения','upper at rest'),
        ('Верх •','Upper •'),('Низ •','Lower •'),
        ('Отклонено','Rejected'),('общая ошибка выросла','overall error increased'),
        ('выросли пиковые ошибки','peak errors increased'),
        ('Внизу без движения','Still at low height'),
        ('ошибка выросла у ног без движения','low stationary error increased'),
        ('ошибка выросла в движении','motion error increased'),
        ('ошибка выросла внизу','low-range error increased'),
        ('ошибка выросла в покое','stationary error increased'),
        ('Малый выигрыш в покое.','Too little improvement at rest.'),
        ('Малый общий выигрыш.','Too little overall improvement.'),
        ('Поправка слишком большая.','Correction exceeds the allowed range.'),
        ('Пауза на удобной высоте','Pause at a comfortable height'),
        ('Поверните кисти и замрите','Turn your wrists and pause'),
        ('Пауза у колен, если удобно','Pause near your knees if comfortable'),
        ('в покое','at rest'),('мало пауз','too few pauses'),
        ('Попробуйте немного поворачивать кисти в разные стороны.','Try gently turning your wrists in different directions.'),
        ('Свободные движения','Free movement'),('По одной руке','One hand used'),
        ('камеры PXR','PXR cameras'),
        ('Контроллеры PICO','PICO controllers'),('трекеры','trackers'),('станции','base stations'),
        ('Левая','Left'),('Правая','Right'),('Старт через','Starting in'),
        ('Весь диапазон','Full reach'),('Ниже колен','Below the knees'),('Проверка точности','Checking accuracy'),
        ('Медиана','Median'),('95-й процентиль','95th percentile'),('внизу','low range'),(' мм',' mm'),
        ('Профиль сохранён','Profile saved'),('Перезапустите SteamVR с теми же трекерами.','Restart SteamVR with the same trackers.'),
        ('Резервная копия','Backup'),('Зарегистрирован драйвер','Registered driver'),
        ('Регистрация LHSync снята.','LHSync unregistered.'),('Драйвер уже зарегистрирован. Целостность проверена.','Driver is registered and verified.'),
        ('Профили перенесены в','Profiles archived in'),('Восстановлено профилей','Restored profiles'),
        ('Перезапустите SteamVR.','Restart SteamVR.'),('Разрешите доступ Magisk в шлеме. Проверяю','Allow Magisk access in the headset. Checking'),
        ('Связь с камерой проверена','Camera verified'),(' / ПК ',' / PC '),('Автозапуск установлен. Можно отключить USB.','Autostart installed. Unplug USB.')]
    for a,b in replacements:
        s=s.replace(a,b)
    return re.sub(r'(\d) с\b',r'\1 s',s)

def error_text(e,lang):
    s=str(e) or type(e).__name__
    if lang=='ru':
        if 'PXR camera library' in s: return 'Нет доступа к библиотеке камер PXR. Проверьте совместимость шлема.'
        if 'Incompatible PXR' in s: return 'Несовместимый формат калибровки камер PXR.'
        if 'No live frames' in s: return 'Не все 4 камеры PXR передают кадры. Разбудите шлем и повторите.'
        if 'Connect the headset to Wi-Fi' in s: return 'Подключите шлем к Wi-Fi.'
        return s
    if s.startswith('Мало согласованных кадров'):
        return s.replace('Мало согласованных кадров','Too few usable frames').replace('из 25% необходимых','of 25% required').replace('Потери','Missing').replace('скачки','outliers')
    if s.startswith('Нет надёжного улучшения'):
        return translate(s.replace('Нет надёжного улучшения. Текущее совмещение сохранено.','No reliable improvement. Alignment unchanged.'),'en')
    errors=[
        ('Нет подтверждения режима','Capture mode not confirmed. Retry.'),
        ('Нет подтверждения драйвера','Driver did not confirm the change. Check the version and profile status.'),
        ('Драйвер отклонил','Driver rejected the update. Previous profile preserved.'),
        ('В последние 15','Keep each controller below 70 cm for at least 2 seconds in the last 15 seconds.'),
        ('Нестабильная коррекция','Unstable low-range correction. Repeat slowly without covering the trackers.'),
        ('Сначала установите','Install SteamVR and run it once.'),('несколько версий','Multiple LHSync drivers registered. Check SteamVR.'),
        ('Закройте SteamVR','Close SteamVR before continuing. Select the 0.2.0 driver for profile operations.'),
        ('Сначала закройте','Close SteamVR before continuing.'),('Нет сохранённого','No previous registration available.'),
        ('Регистрация изменилась','Driver registration changed. Retry.'),('Не найден драйвер','Driver file not found.'),
        ('не подтвердил переключение','SteamVR did not confirm the driver switch.'),('отсутствует vrpathreg','vrpathreg.exe not found.'),
        ('Файл отсутствует','A bundled file is missing or modified.'),('Нет профилей','No profiles to archive.'),
        ('Архив не найден','No archive found.'),('Сначала сохраните','Archive current profiles first.'),
        ('нет профилей','No profiles in the archive.'),('Подключите один','Connect exactly one headset via USB.'),
        ('Проверьте USB','Enable USB debugging and accept the prompt in the headset.'),
        ('Модуль не подтвердил','Check Magisk and Wi-Fi, then retry.'),('Запись отменена','Cancelled. No profile saved.'),
        ('Другой мастер','Another capture is already running.'),('Нет ответа драйвера','No driver response. Check SteamVR.'),
        ('Дождитесь совмещения','Wait for alignment with 2–4 base stations.'),('Уже активен профиль','Open the Calibrate tab to update the profile.'),
        ('геометрия','Invalid station geometry.'),('Состав станций','SteamVR and LHSync disagree on active stations. Wait for alignment.'),
        ('Проверьте выбранные','Check the selected controllers and trackers.'),('Изменилось совмещение','Alignment changed. Wait and retry.'),
        ('Состав устройств','Device list changed. Retry.'),('Не удалось однозначно','Ambiguous mounts. Move each hand independently.'),
        ('Поднимайте','Move the controllers up and down by at least 55 cm.'),
        ('Нужно больше','Reach farther forward and spread your arms sideways.'),
        ('Сильнее','Rotate your wrists around different axes.'),('потери трекинга','Tracking lost for too long.'),
        ('Нет надёжного','No reliable improvement. Alignment unchanged. Try different movements.'),('Поправка слишком','Correction exceeds the allowed range.'),
        ('Заняты все','All 32 slots are full. Archive profiles first.'),('Несколько контроллеров','Multiple controllers on one hand.'),
        ('серийные номера','Unexpected serial number.'),('Неизвестный формат','Unknown station format.')]
    return next((v for k,v in errors if k in s),s if not re.search('[а-яА-Я]',s) else 'Operation failed. Check hardware and retry.')

class Cancel:
    def __init__(self,path):
        self.path=path
        self.last=0
        self.cancelled=False
    def wait(self,s):
        end=time.monotonic()+s
        while True:
            if time.monotonic()-self.last>.08 or not s:
                self.cancelled=self.path.exists()
                self.last=time.monotonic()
            left=end-time.monotonic()
            if self.cancelled or left<=0: return self.cancelled
            time.sleep(min(left,.08))

def usb_check(bi):
    adb=setup.DRIVER.parent/'Headset/adb.exe'
    lines=[x.split() for x in setup.run([adb,'devices']).splitlines()[1:] if x.strip()]
    require(len(lines)==1,bi('Подключите один шлем по USB.','Connect one headset via USB.'))
    serial,status=lines[0][:2]
    require(status=='device' and ':' not in serial and '._tcp' not in serial,
            bi('Проверьте USB и подтвердите отладку в шлеме.','Check USB debugging and authorize the PC.'))
    device=diag.model(setup.run([adb,'-s',serial,'shell','getprop','ro.product.model']))
    name=device if device!='unknown' else bi('Модель не определена','Unknown model')
    return bi('USB подключён • ','USB connected • ')+name

def job(a,path,lang):
    bi=lambda ru,en:ru if lang=='ru' else en
    cancel=Cancel(Path(str(path)+'.stop'))
    history=[]
    def publish(value,msg):
        tmp=path.with_suffix('.tmp')
        tmp.write_text(str(value)+'\n'+msg,encoding='utf-8')
        for attempt in range(10):
            try:
                tmp.replace(path)
                return
            except PermissionError:
                if attempt==9: raise
                time.sleep(.02)
    def log(s):
        history.append(translate(s,lang))
        publish(1,history[-1])
    try:
        publish(0,bi('Подготовка…','Preparing…'))
        if a in ('report','reportusb'):
            dest=diag.export(usb=a=='reportusb')
            publish(100,bi('Сохранён ','Saved ')+dest.name+'\n'+str(dest.parent))
            diag.reveal(dest)
            return
        diag.record(a,'start')
        setup.verify(setup.DRIVER.parent)
        if a in CAPTURE:
            require(setup.registered()==setup.DRIVER,bi('Установите драйвер 0.2.0 на вкладке «Установка».','Install driver 0.2.0 on the Install tab.'))
            require(setup.running(),bi('Запустите SteamVR.','Start SteamVR.'))
            def progress(value,msg):
                if msg=='Проверка точности': diag.record(a,'solve')
                elif msg.startswith('Верх • Свободные движения • 0 /'): diag.record(a,'capture')
                publish(min(99,round(value*100)),translate(msg,lang))
            calibrate(setup.DRIVER/setup.BIN,CAPTURE[a],log,progress,cancel)
            history=history[1:]
        elif a in ('pc','rollback'):
            setup.install(log,setup.registered(),a=='rollback')
        elif a=='check': log(usb_check(bi))
        elif a=='usb':
            usb_check(bi)
            setup.headset(log)
        elif a=='backup': setup.backup(setup.registered(),log)
        elif a=='archive': setup.archive_profiles(log)
        elif a=='restore': setup.recover_profiles(log)
        elif a=='devices':
            require(setup.running(),bi('Запустите SteamVR.','Start SteamVR.'))
            system=vr.init(vr.VRApplication_Background)
            try: log(summary(inventory(system)))
            finally: vr.shutdown()
        else: raise ValueError('Unknown job')
        publish(100,'\n'.join(history[-3:]))
        diag.record(a,'done')
    except Exception as e:
        diag.record(a,'error',e)
        publish(-1,error_text(e,lang))
    finally:
        cancel.path.unlink(missing_ok=True)

def bootstrap():
    diag.record('bootstrap','update')
    setup.update_existing(EXE)
    diag.record('bootstrap','extract')
    setup.stage()
    worker=BIN/'PicoTools.exe'
    if not worker.exists():
        with tempfile.TemporaryDirectory(dir=BIN) as folder:
            temp=Path(folder)/worker.name
            shutil.copyfile(EXE,temp)
            temp.rename(worker)
    require(hashlib.sha256(worker.read_bytes()).digest()==hashlib.sha256(EXE.read_bytes()).digest(),
            'PicoTools.exe • Version mismatch')
    env=dict(os.environ,PYINSTALLER_RESET_ENVIRONMENT='1')
    diag.record('native','launch')
    child=subprocess.Popen([str(BIN/'LHSync.exe'),'--modules'],cwd=BIN,env=env)
    try: diag.record('native','exit',code=child.wait(timeout=4))
    except subprocess.TimeoutExpired: diag.record('native','launched')

def main():
    if len(sys.argv)==5 and sys.argv[1]=='--job':
        _,_,a,name,lang=sys.argv
        path=Path(name)
        require(path.parent.resolve()==setup.DATA.resolve() and re.fullmatch('pico-job-[0-9]+-[0-9]+',path.name),'Invalid job path')
        require(lang in ('ru','en'),'Invalid language')
        job(a,path,lang)
    elif sys.argv[1:]==['--diagnostics']:
        diag.main()
    elif sys.argv[1:]==['--self-test']:
        with tempfile.TemporaryDirectory() as d:
            setup.APP=Path(d)/'LHSync-Assistant'
            setup.DRIVER=setup.APP/'0.2.0/lhsync'
            setup.stage()
            tools=setup.DRIVER/setup.BIN/'PicoTools.exe'
            shutil.copyfile(EXE,tools)
            data=Path(d)/'LHSync'
            data.mkdir()
            (Path(d)/'openvr').mkdir()
            (Path(d)/'openvr/openvrpaths.vrpath').write_text('{"external_drivers":[]}')
            env=dict(os.environ,LOCALAPPDATA=d,PYINSTALLER_RESET_ENVIRONMENT='1')
            for i,lang in enumerate(['ru','en']):
                p=data/f'pico-job-1-{i}'
                subprocess.run([str(tools),'--job','backup',str(p),lang],env=env,timeout=45,check=True)
                result=p.read_text(encoding='utf-8')
                if not result.startswith('100\n'+('Резервная копия' if lang=='ru' else 'Backup')):
                    raise ValueError(result)
            subprocess.run([str(tools.parent/'LHSync.exe'),'--preview',str(Path(d)/'previews')],env=env,timeout=60,check=True)
            if len(list((Path(d)/'previews').glob('pico_*.png')))!=10:
                raise ValueError('Missing PICO previews')
            (EXE.parent/'check020.txt').write_text('0.2.0 OK / 10 UI previews / RU and EN backup jobs OK / OpenVR '+vr.__version__)
    elif len(sys.argv)==1:
        try: bootstrap()
        except Exception as e:
            diag.record('bootstrap','error',e)
            if ctypes.windll.user32.MessageBoxW(None,str(e)+'\n\nСоздать ZIP диагностики? / Save diagnostic ZIP?','LHSync PICO 0.2.0',0x114)==6:
                diag.main()
    else: raise SystemExit(2)
if __name__=='__main__':
    try:
        main()
    except Exception:
        if sys.argv[1:]==['--self-test']:
            import traceback
            (EXE.parent/'check020.txt').write_text(traceback.format_exc(),encoding='utf-8')
            raise SystemExit(1)
        raise
