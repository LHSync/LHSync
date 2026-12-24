import os, sys, threading, queue, traceback, tempfile, ctypes
from pathlib import Path
import tkinter as tk
from tkinter import ttk, messagebox, filedialog
import openvr as vr
import assistant_setup as setup
from assistant_version import VERSION
from capture import inventory, summary, calibrate, require

BG='#101720'
PANEL='#1a2532'
TEXT='#eef6ff'
SUB='#b1c2d5'
MINT='#64e4bd'
BLUE='#24384c'
MODES={'Два трекера':['Правая','Левая'],'Один • правая':['Правая'],'Один • левая':['Левая']}

def saved_room():
    path=setup.DATA/'room.json'
    if not path.exists(): return 'Комната ещё не сохранена'
    obj=setup.read(path)
    name={'openhouse':'OpenHouse','runtime':'SteamVR'}.get(obj.get('origin'),'LHSync')
    return f'Сохранённая комната  •  {name}  /  станций {len(obj.get("stations",{}))}'

class Assistant:
    def __init__(self,w):
        self.w=w
        self.busy=False
        self.events=queue.Queue()
        self.stop=threading.Event()
        self.buttons=[]
        w.title('LHSync Assistant   /   PICO 4')
        w.configure(bg=BG)
        w.protocol('WM_DELETE_WINDOW',self.close)
        w.option_add('*Font',('Segoe UI',10))
        w.option_add('*tearOff',False)
        style=ttk.Style()
        style.theme_use('clam')
        style.configure('TProgressbar',background=MINT,troughcolor=BLUE,borderwidth=0,lightcolor=MINT,darkcolor=MINT)
        def row(parent,color=BG,gap=0):
            f=tk.Frame(parent,bg=color)
            f.pack(fill='x',pady=gap)
            return f
        def label(parent,text,color=TEXT,size=10,bold=False,**kw):
            l=tk.Label(parent,text=text,fg=color,bg=parent['bg'],anchor='w',justify='left',
                       font=('Segoe UI',size,'bold' if bold else 'normal'),**kw)
            l.pack(side='left')
            return l
        def btn(parent,text,action,primary=False):
            b=tk.Button(parent,text=text,command=action,bg=MINT if primary else BLUE,fg=BG if primary else TEXT,
                         activebackground='#9ef1da',activeforeground=BG,disabledforeground='#77899c',
                         relief='flat',bd=0,padx=12,pady=7,cursor='hand2')
            b.pack(side='left',padx=(0,7))
            self.buttons.append(b)
            return b
        body=tk.Frame(w,bg=BG)
        body.pack(padx=22,pady=15,fill='both',expand=True)
        head=row(body)
        label(head,'LHSync',MINT,20,True)
        label(head,' Assistant',TEXT,20,True)
        label(head,'     PICO 4    /    '+VERSION,SUB)
        self.room=label(row(body,gap=3),'Проверка…',SUB)
        def card():
            block=tk.Frame(body,bg=PANEL,padx=15,pady=11)
            block.pack(fill='x',pady=6)
            return block
        pc=card()
        self.driver=label(row(pc,PANEL),'01    Установка',TEXT,12,True)
        label(row(pc,PANEL,gap=4),'Для установки закройте SteamVR. Для модуля подключите шлем по USB.',SUB)
        a=row(pc,PANEL)
        btn(a,'Драйвер ПК',self.install)
        btn(a,'Модуль и Wi-Fi',self.module)
        btn(a,'Вернуть драйвер',lambda:self.install(True))
        btn(a,'Проверить',self.inspect)
        cap=card()
        label(row(cap,PANEL),'02    Калибровка пространства',TEXT,12,True)
        label(row(cap,PANEL,gap=5),'Включите трекеры и запустите PICO Connect и SteamVR. Держите трекер\nрядом с собой до Aligned. Для замера закрепите его на контроллере.',SUB)
        ctrl=row(cap,PANEL)
        self.mode=tk.StringVar(value=next(iter(MODES)))
        self.options=ttk.Combobox(ctrl,textvariable=self.mode,values=list(MODES),state='readonly',width=17)
        self.options.pack(side='left',padx=(0,9),ipady=4)
        btn(ctrl,'Начать замер',self.start,True)
        self.cancel=btn(ctrl,'Стоп',self.stop.set)
        self.cancel.configure(state='disabled')
        btn(ctrl,'В архив',self.archive)
        btn(ctrl,'Вернуть',self.recover)
        p=row(cap,PANEL,5)
        self.progress=ttk.Progressbar(p,maximum=1,length=300)
        self.progress.pack(side='left',fill='x',expand=True,pady=(5,0))
        self.status=label(p,'  Готово',MINT,width=24)
        footer=row(body,gap=4)
        label(footer,'Журнал',TEXT,11,True)
        label(footer,'    Один трекер — экспериментальный режим',SUB,9)
        self.history=tk.Text(body,width=78,height=6,bg='#0b1119',fg=TEXT,insertbackground=TEXT,
                             padx=12,pady=9,wrap='word',relief='flat',state='disabled',font=('Segoe UI',10))
        self.history.pack(fill='both',expand=True)
        low=row(body,gap=5)
        btn(low,'Копия настроек',lambda:self.task(lambda:setup.backup(setup.registered(),self.log)))
        btn(low,'Открыть копии',self.open_backups)
        btn(low,'Обновить',self.refresh)
        self.refresh()
        self.w.after(60,self.poll)

    def close(self):
        if not self.busy: self.w.destroy()
        elif self.cancel['state']=='normal': self.stop.set()
        else: self.log('Дождитесь завершения операции.')

    def log(self,line):
        self.events.put(('line',str(line)))

    def progress_msg(self,value,status):
        self.events.put(('progress',(value,status)))

    def refresh(self):
        try:
            self.room.configure(text=saved_room())
            driver=setup.registered()
            title='Assistant 0.3' if driver==setup.DRIVER else 'другая версия LHSync' if driver else 'драйвер не зарегистрирован'
            self.driver.configure(text='01    Установка   /   '+title)
            self.log('Драйвер SteamVR • '+str(driver) if driver else 'Для начала установите драйвер ПК.')
        except Exception as e: self.log(e)

    def poll(self):
        while not self.events.empty():
            kind,data=self.events.get_nowait()
            if kind=='line':
                self.history.configure(state='normal')
                self.history.insert('end',data+'\n')
                self.history.see('end')
                self.history.configure(state='disabled')
            elif kind=='progress':
                self.progress['value']=data[0]
                self.status.configure(text='  '+data[1])
            else:
                self.busy=False
                for b in self.buttons: b.configure(state='normal')
                self.cancel.configure(state='disabled')
                self.options.configure(state='readonly')
                self.status.configure(text='  '+data)
                if data=='Готово': self.refresh()
        self.w.after(60,self.poll)

    def task(self,action,record=False):
        if self.busy: return
        self.busy=True
        self.stop.clear()
        for b in self.buttons: b.configure(state='disabled')
        self.options.configure(state='disabled')
        if record: self.cancel.configure(state='normal')
        self.progress_msg(0,'Подготовка…')
        def work():
            status='Готово'
            try: action()
            except Exception as e:
                status='Отменено' if self.stop.is_set() else 'Проверьте журнал'
                self.log(str(e) or type(e).__name__)
            finally: self.events.put(('end',status))
        threading.Thread(target=work,daemon=False).start()

    def install(self,restore=False):
        try:
            old=setup.registered()
            if restore:
                require(old==setup.DRIVER and setup.HISTORY.exists(),'Предыдущая регистрация не сохранена.')
                dest=setup.read(setup.HISTORY) or 'Отключить LHSync'
            else: dest=setup.DRIVER
            if messagebox.askokcancel('Регистрация SteamVR',f'Сейчас\n{old or "Нет"}\n\nПосле переключения\n{dest}\n\nСохранить копию и продолжить? Файлы прежнего драйвера останутся на месте.'):
                self.task(lambda:setup.install(self.log,old,restore))
        except Exception as e: self.log(e)

    def module(self):
        if messagebox.askokcancel('Magisk и Wi-Fi','Установить или обновить службу камер PICO 4 и автозапуск Magisk? Требуются root, USB и доверенная общая сеть Wi-Fi. Текущая служба LHSync будет перезапущена.'):
            self.task(lambda:setup.headset(self.log))

    def inspect(self):
        def checks():
            driver=setup.registered()
            if driver==setup.DRIVER:
                setup.verify(driver.parent)
                self.log('Файлы Assistant проверены по SHA-256.')
            if not setup.running():
                self.log('SteamVR закрыт. Запустите его для проверки устройств.')
                return
            v=vr.init(vr.VRApplication_Background)
            try:
                dev=inventory(v)
                self.log(summary(dev))
                if not dev[1]: self.log('Включите трекер рядом со шлемом и посмотрите на станции с разных точек.')
            finally: vr.shutdown()
        self.task(checks)

    def archive(self):
        if messagebox.askokcancel('Повторная калибровка','Перенести все профили Assistant в резервную папку? После этого запустите SteamVR и повторите замер.'):
            self.task(lambda:setup.archive_profiles(self.log))

    def recover(self):
        archives=sorted((setup.APP/'Backups').glob('*/inactive'),reverse=True)
        if not archives:
            self.log('Нет архивов. Кнопка «В архив» сохраняет профили Assistant перед новым замером.')
            return
        folder=filedialog.askdirectory(title='Выберите папку архива по дате',initialdir=str(setup.APP/'Backups'))
        if folder:
            self.task(lambda:setup.recover_profiles(self.log,Path(folder)))

    def open_backups(self):
        folder=setup.APP/'Backups'
        if folder.is_dir(): os.startfile(folder)
        else: self.log('Сначала создайте резервную копию.')

    def start(self):
        sides=MODES[self.mode.get()]
        if not messagebox.askokcancel('Запись 30–45 секунд','Закрепите трекеры жёстко. Двигайте руками независимо, вперёд и в стороны, поворачивая запястья. Начните после отсчёта в 4 секунды.\n\nСторона — '+', '.join(sides)+'. Начать?'): return
        def record():
            require(setup.registered()==setup.DRIVER,'Сначала переключитесь на драйвер Assistant кнопкой «Драйвер ПК».')
            require(setup.running(),'Сначала запустите SteamVR.')
            setup.verify(setup.DRIVER.parent)
            calibrate(setup.DRIVER/setup.BIN,sides,self.log,self.progress_msg,self.stop)
        self.task(record,True)

def main():
    ctypes.windll.user32.SetProcessDPIAware()
    w=tk.Tk()
    if '--self-test' in sys.argv:
        w.withdraw()
        output=Path(sys.executable).parent/'assistant-check.txt'
        try:
            view=Assistant(w)
            w.update_idletasks()
            with tempfile.TemporaryDirectory() as temp:
                setup.DRIVER=Path(temp)/'test/lhsync'
                setup.stage()
            output.write_text(f'OK {VERSION} / GUI {w.winfo_reqwidth()}x{w.winfo_reqheight()} / OpenVR {vr.__version__} / bundle verified\n'+saved_room(),encoding='utf-8')
        except Exception:
            output.write_text(traceback.format_exc(),encoding='utf-8')
            raise
        finally: w.destroy()
        return
    Assistant(w)
    w.mainloop()

if __name__=='__main__': main()
