#include "app/pages/page_util.h"
#include <sstream>

namespace lhsync::pages {
using namespace ui;
using namespace ui::theme;
namespace {
struct Meter : Widget {
  int value;
  Meter(Rect r,int v):value(v) { box=r; }
  void Draw(Canvas &cv,const DrawState &) const override {
    cv.FillRect(box,3,kButtonOnCard);
    if(value>0) cv.FillRect({box.x,box.y,box.w*value/100.f,box.h},3,kAccent);
  }
};
bool Capture(const std::string &a){ return a=="both" || a=="left" || a=="right"; }
std::string PicoName(const std::string &raw) {
  auto s=AlnumLower(raw);
  if (s.find("pico4ultra")!=std::string::npos) return "PICO 4 Ultra";
  if (s.find("pico4pro")!=std::string::npos) return "PICO 4 Pro";
  if (s=="pico4" || s=="pico4pico") return "PICO 4";
  return {};
}
}

void PicoDialog(const UiState &u, Canvas &measure, Scene &scene, float height) {
  const auto a=u.dialog.substr(5);
  std::string title,body;
  if (Capture(a)) {
    title=Bi("Верх и низ • 30 + 10 + 30 секунд","Upper and lower • 30 + 10 + 30 seconds");
    body=Bi("Закрепите трекеры. Начните на уровне груди. Через 30 с запись остановится на 10 с. Опустите руки к коленям. Второй замер запустится сам. В конце каждого этапа замрите на 5 с.",
            "Attach the trackers. Start at chest height. After 30 s, recording pauses for 10 s. Lower your hands towards your knees. The second capture starts automatically. Pause for the final 5 s of each stage.");
  } else if(a=="pc") {
    title=Bi("Установить драйвер ПК?","Install the PC driver?");
    body=Bi("Закройте SteamVR. LHSync сохранит резервную копию и зарегистрирует версию 0.2.0. Профили прежней версии останутся в её папке.",
            "Close SteamVR. LHSync will back up settings and register version 0.2.0. Existing profiles stay in their original folder.");
  } else if(a=="usb") {
    title=Bi("Установить модуль Wi-Fi?","Install Wi-Fi module?");
    body=Bi("Подключите один шлем по USB и разрешите root в Magisk. После проверки камер программа установит службу Wi-Fi и включит её автозапуск. Используйте доверенную сеть.",
            "Connect one headset via USB and grant root in Magisk. After checking the cameras, the installer sets up the Wi-Fi service and enables autostart. Use a trusted network.");
  } else if(a=="reportusb") {
    title=Bi("Добавить данные шлема в ZIP?","Include headset details in ZIP?");
    body=Bi("Через ADB будут прочитаны модель, версия ОС, архитектура и доступность библиотеки камер. Root не требуется. ZIP сохранится на ПК. Автоматической отправки нет.",
            "Read model, OS version, architecture and camera library availability over USB using ADB. No root required. The ZIP stays on this PC and is not sent automatically.");
  } else if(a=="archive") {
    title=Bi("Убрать активные профили?","Archive active profiles?");
    body=Bi("Все номерные профили 0.2.0 будут перенесены в архив. Для нового замера снова запустите SteamVR.",
            "Move all numbered 0.2.0 profiles to the archive. Start SteamVR again to recalibrate.");
  } else if(a=="restore") {
    title=Bi("Вернуть последний архив?","Restore the last archive?");
    body=Bi("Восстановить профили последнего архивирования. Действующие файлы не будут заменены.",
            "Restore the most recently archived profiles. Existing files will not be overwritten.");
  } else {
    title=Bi("Вернуть прежний драйвер?","Restore previous driver?");
    body=Bi("Вернуть регистрацию до установки версии 0.2.0. Если драйвера не было, регистрация будет снята.",
            "Restore the registration from before 0.2.0. If there was no previous driver, unregister this one.");
  }
  scene.Add<Dialog>(Scene::Overlay,measure,kPageWidth,height,title,body,
      Capture(a)?Bi("Начать","Start"):Bi("Продолжить","Continue"),"cmd:pico:"+a,Str("button.cancel"),"dialog:close");
}

float BuildPicoPage(PageContext &c, bool calibration) {
  auto &sc=c.scene;
  const auto &p=c.m.pico;
  const auto &s=c.m.status;
  const float right=kContentRight-kRowRightPad;
  auto label=[&](float y,const std::string &text,Type type,Color color){
    auto &l=sc.Add<Label>(Scene::Content,c.measure,kMargin,y-c.scroll,text,type,color);
    l.clip_right=kContentRight;
  };
  auto button=[&](float x,float y,float w,const std::string &text,const std::string &action,bool accent=false,bool allow=true){
    sc.Add<Button>(Scene::Content,Rect{x,y-c.scroll,w,kButtonHeight},text,
                   accent?Button::Accent:Button::OnCard,action,allow);
  };
  auto row=[&](float y,Icon icon,const std::string &title,const std::string &note,
               const std::string &text,const std::string &action,bool accent=false) {
    auto &r=sc.Add<CardRow>(Scene::Content,RowBox(c,y),title);
    r.description=note;
    r.has_icon=true;
    r.icon=icon;
    if(!action.empty()){
      float w=std::max(167.f,ButtonWidth(c.measure,text));
      r.description_right=right-w-16;
      button(right-w,y+(kRowHeight-kButtonHeight)/2,w,text,action,accent,!p.busy);
    } else {
      r.value=text;
      r.value_right=right;
      r.value_color=kTextTertiary;
    }
  };
  float bottom;
  if (!calibration) {
    label(190,Bi("Установка и подключение","Installation and connection"),Type::StateTitle,kText);
    label(222,Bi("Закройте SteamVR перед установкой. Для настройки Wi-Fi подключите шлем по USB.",
                 "Close SteamVR before installing. Connect the headset via USB to configure Wi-Fi."),Type::Body,kTextSecondary);
    row(247,Icon::BaseStation,Bi("Драйвер ПК","PC driver"),
        Bi("Windows x64   /   SteamVR и OpenHouse   /   Резервная копия перед переключением",
           "Windows x64   /   SteamVR and OpenHouse   /   Automatic backup before switching"),
        Str("button.install"),"pico:pc",true);
    auto headset=c.m.Live()?PicoName(s.headset_model):"";
    const auto hmd=c.m.Live()?PicoName(s.hmd_model):"";
    if (!hmd.empty() && (headset.empty() || hmd!="PICO 4")) headset=hmd;
    const auto &usb=c.m.setup.devices;
    std::string detected;
    if (!headset.empty()) detected=Bi("Активный шлем • ","Active headset • ")+headset;
    if (usb.size()>1) detected+=Bi("   /   Подключите один шлем по USB","   /   Connect one USB headset");
    else if (!usb.empty()) {
      if (!detected.empty()) detected+="   /   ";
      const auto name=PicoName(usb.front().model);
      detected+="USB • ";
      if (!usb.front().authorized) detected+=Bi("Разрешите отладку","Authorize debugging");
      else if (name.empty()) detected+=Bi("Модель не определена","Unknown model");
      else detected+=name;
    }
    if (detected.empty()) detected=Bi("Подключите шлем по USB или запустите PICO Connect","Connect the headset via USB or start PICO Connect");
    row(327,Icon::Headset,Bi("Модуль Wi-Fi для шлема","Headset Wi-Fi module"),detected,
        Bi("Установить по USB","Install via USB"),"pico:usb",true);
    row(407,Icon::Camera,Bi("Совместимость камер","Camera compatibility"),
        Bi("Нужны root, отладка USB и Magisk. Установщик проверит калибровку и кадры четырёх камер PXR.",
           "Root, USB debugging and Magisk required. The installer checks calibration and four PXR camera feeds."),"","");
    button(kMargin,502,208,Bi("Проверить USB","Check USB"),"cmd:pico:check",false,!p.busy);
    button(280,502,228,Bi("Резервная копия","Back up settings"),"cmd:pico:backup",false,!p.busy);
    button(524,502,268,Bi("Вернуть драйвер","Restore driver"),"pico:rollback",false,!p.busy);
    row(563,Icon::Report,Bi("Диагностика PICO","PICO diagnostics"),
        Bi("ZIP без серийных номеров и IP. Для данных шлема подключите его по USB.",
           "ZIP without serial numbers or IPs. Connect via USB to include headset details."),"","");
    button(866,579,148,Bi("Создать ZIP","Save ZIP"),"cmd:pico:report",false,!p.busy);
    button(1026,579,178,Bi("ZIP + USB","ZIP + USB"),"pico:reportusb",false,!p.busy);
    bottom=682;
  } else {
    const bool hand=c.m.Live() && p.automatic && s.hand_active;
    const bool ready=c.m.Live() && (s.state=="aligned" || hand) && !s.paused;
    const bool recording=p.busy && Capture(p.action);
    label(190,Bi("Калибровка пространства","Room calibration"),Type::StateTitle,kText);
    std::string status=ready ? Bi("Совмещено","Aligned") : Bi("Дождитесь совмещения в SteamVR","Wait for alignment in SteamVR");
    if (c.m.Live()) status+="    /    "+SourceName(s.lighthouse_driver)+"    /    "+Bi("Станций ","Stations ")+std::to_string(std::max(0,s.stations_listed));
    label(224,status,Type::Body,ready?kSuccess:kCaution);
    if (p.automatic) {
      row(256,Icon::Alignment,Bi("Автоматически • без ручной калибровки","Automatic • no manual calibration"),
          Bi("У станций и трекеров общая система координат. Сохранённые поправки отключены.",
             "Stations and trackers share one coordinate system. Saved offsets are disabled."),"","");
      if (hand) {
        row(338,Icon::Alignment,s.hand_recent?Bi("Правая рука • пара найдена","Right hand • paired"):
             Bi("Последняя поправка удерживается","Holding the last correction"),
             Bi("Последняя проверка пары, медиана в мм   ","Last pair check, median in mm   ")+
             std::to_string((int)(s.hand_median_mm+.5)),"","");
      } else {
        row(338,Icon::Camera,Bi("Совмещение по камерам • поиск пары","Camera alignment • looking for a pair"),
            Bi("Для уточнения закрепите трекер на правом контроллере. Двигайте рукой и поворачивайте кисть.",
               "For refinement, attach a tracker to the right controller. Move your arm and turn your wrist."),"","");
      }
      row(420,Icon::BaseStation,Bi("Ручной режим","Manual mode"),
          Bi("Включает сохранённые профили и замер с контроллерами.",
             "Enables saved profiles and controller calibration."),
          Bi("Включить вручную","Use manual mode"),"cmd:pico:manual");
      button(kMargin,514,245,Bi("Проверить устройства","Check devices"),"cmd:pico:devices",false,!p.busy);
      bottom=594;
    } else {
    const char *modes[]={"both","left","right"};
    const char *texts[]={Bi("Два трекера","Two trackers"),Bi("Один • левая рука","One • left hand"),Bi("Один • правая рука","One • right hand")};
    for(int i=0;i<3;i++)
      button(kMargin+246*i,250,234,texts[i],std::string("mode:")+modes[i],c.ui.pico_mode==modes[i],!p.busy);
    button(kContentRight-245,250,245,recording?Bi("Остановить","Stop"):Bi("Начать замер","Start capture"),
          recording?"cmd:pico:stop":"pico:"+c.ui.pico_mode,true,recording || (ready && !p.busy));
    row(319,Icon::Alignment,Bi("1. Верх • 30 секунд","1. Upper body • 30 seconds"),
        Bi("Двигайте и поворачивайте руки на уровне груди. Последние 5 секунд держите их неподвижно.",
           "Move and turn your hands at chest height. Hold still for the last 5 seconds."),"","");
    row(399,Icon::Camera,Bi("2. Низ • 30 секунд после паузы 10 секунд","2. Lower body • 30 seconds after a 10-second break"),
        Bi("Опустите руки к коленям, насколько удобно. Повторите движения и замрите на последние 5 секунд.",
           "Lower your hands towards your knees as far as comfortable. Repeat and hold still for the last 5 seconds."),"","");
    sc.Add<Meter>(Scene::Content,RowBox(c,491,6),Capture(p.action)?p.progress:0);
    label(530,Bi("Во время паузы запись остановится. Второй этап начнётся автоматически.",
        "Recording stops during the break. The second stage starts automatically."),Type::Caption,kTextSecondary);
    button(kMargin,551,215,Bi("В архив","Archive profiles"),"pico:archive",false,!p.busy);
    button(286,551,245,Bi("Вернуть из архива","Restore last archive"),"pico:restore",false,!p.busy);
    button(546,551,232,Bi("Проверить","Check devices"),"cmd:pico:devices",false,!p.busy);
    button(798,551,390,Bi("Перейти в автоматический режим","Switch to automatic mode"),"cmd:pico:auto",true,!p.busy);
    bottom=631;
    }
  }
  std::istringstream lines(p.message.empty()?Bi("Готово к работе","Ready"):p.message);
  std::string line;
  while (std::getline(lines,line)) {
    label(bottom,line,Type::Body,p.failed?kCritical:p.busy?kAccent:p.progress==100?kSuccess:kTextSecondary);
    bottom+=28;
  }
  return bottom+kBottomPadding;
}
}  // namespace lhsync::pages
