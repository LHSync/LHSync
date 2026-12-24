# LHSync PICO · Как сообщить о проблеме

Подходит для диагностики PICO 4, PICO 4 Pro и PICO 4 Ultra. Устанавливать новый драйвер для сбора отчёта не требуется.

1. Воспроизведите проблему один раз. Запомните местное время и действие, после которого она возникла.
2. Если в LHSync есть «Диагностика PICO», нажмите «Статус» → «Создать ZIP». Если окно не открывается или в старой версии нет кнопки, запустите LHSync-Diagnostics.exe из распакованного комплекта.
3. Для проблем с подключением шлема подключите его по USB, включите отладку и подтвердите доступ на шлеме. На вкладке «Установка» выберите «ZIP + USB» или ответьте «Да» в отдельной утилите. Для отчёта только с ПК ответьте «Нет». Если ADB недоступен, отчёт с ПК всё равно сохранится.
4. Откроется папка с файлом LHSync-PICO-*.zip. Обычно это %LOCALAPPDATA%\LHSync\reports. Проверьте содержимое ZIP и передайте только этот файл разработчику вручную.

В сообщении укажите точную модель и прошивку, время, что нажали, чего ожидали и что увидели. При проблемах с совмещением добавьте количество и версию базовых станций, тип подключения и место наибольшего расхождения. Если ZIP не создаётся, пригодится скриншот ошибки без личных данных.

## Что внутри

- summary.json содержит версию Windows, идентификаторы сборок компонентов, регистрацию драйвера, состояние процессов, последнее подключение шлема и статус профиля последней сессии. Данные от старой службы могут содержать название базовой модели. Уточняйте модель в сообщении.
- events.json содержит до 2000 отфильтрованных событий подключения, камер, станций и совмещения.
- measurements.json содержит результаты до 30 недавних операций, включая долю принятых кадров и ошибки в миллиметрах, когда они доступны. Значения для нижней зоны относятся к парам на руках.
- startup-and-actions.txt содержит последние этапы запуска и установки, коды ошибок и номера строк. Для старых версий или при очень раннем сбое файл может быть пустым.

USB используется по выбору. Утилита читает модель, версию ОС, уровень Android API, архитектуру и доступность библиотеки PXR для ADB. Она не устанавливает модуль, не запрашивает root и не запускает SteamVR. В отчёт не копируются исходные журналы, изображения камер, траектории, сетевые адреса, серийные номера и содержимое профилей. Автоматической отправки нет.

# LHSync PICO · Reporting an issue

Reproduce the issue and note your local time. Click **Status → Save ZIP** or run **LHSync-Diagnostics.exe** if LHSync does not start. No driver installation is required. Choose **No** for a PC-only report. To include headset details, connect one headset with USB debugging enabled, authorize the PC and choose **Yes** or **Install → ZIP + USB**. The optional check reads model, firmware, Android API level, CPU architecture and PXR library visibility, without root.

Review the new LHSync-PICO-*.zip in %LOCALAPPDATA%\LHSync\reports and share it manually with the developer. Include headset model, firmware, issue time, steps, expected and actual results. If tracking is affected, include station count and version. The report includes filtered events, build identifiers, process and profile status, operation stages and available calibration results. It excludes raw logs, camera images, motion paths, IP addresses, serial numbers and room profiles. Nothing is uploaded automatically.
