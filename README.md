# VI Radio — Yandex Music Edition

<p align="center"><img src="assets/vi_radio_sunset.png" width="168" alt="Плитка Yandex Music"></p>

**Комплект для 1.0.2.1 на любые форки на базе Larp + VISE**

Добавляет в радио отдельную станцию **Yandex Music** и выводит звук официального приложения Яндекс Музыки для Windows через игровой радиотракт.

**Скачать:** [VI-Radio-Yandex-Music-0.1.5-r4-RU.zip](release/VI-Radio-Yandex-Music-0.1.5-r4-RU.zip) · [GitHub Releases](https://github.com/jecknaguib-pixel/vi-radio-yandex-music/releases/latest) · [Исходники и сборка](docs/DEVELOPMENT.md) · [Changelog](CHANGELOG.md)

SHA256 архива: `9D0BB71FC662EB556B5052EF84461FD24760AEE1F019D8674B1D28EB0FD5F34B`

> Проект основан на [**Yandex-Music-Radio**](https://github.com/MAARRIIK/GTA-VI-Yandex-Music-Radio) (MAARRIIK) и [**VI Spotify Radio**](https://github.com/c4k3ss/GTA-VI-Spotify-Radio) (c4k3ss). В репозитории используется готовый бинарник базового мода v0.1.5; для r4 он пропатчен (см. [docs/BASE-PATCH.md](docs/BASE-PATCH.md)), его исходники сюда не входят. Исходники компаньонов, патч-скрипта и VISE-скрипта лежат в `source/`.

## Состав архива

| Файл | Назначение |
| --- | --- |
| `plugins/yandex_radio.asi` | базовый мод Yandex Music v0.1.5 с патчем возврата воспроизведения и снижением громкости до команды Play (см. [docs/BASE-PATCH.md](docs/BASE-PATCH.md)) |
| `plugins/yandex_radio_autostart.asi` | автозапуск Яндекс Музыки при старте игры и прямая отправка Play/Pause/Next/Previous в её медиасессию Windows (SMTC) в обход `WM_APPCOMMAND` |
| `plugins/yandex_radio_orderfix.asi` | возвращает The Vault его название и иконку, даёт Yandex Music собственные название, плитку и порядок станции |
| `plugins/yandex_radio_pad.asi` | громкость станции кнопками LT/RT (L2/R2) и проверка удержания меню (в машине — Q или CapsLock) |
| `plugins/yandex_radio.toml` | обязательные настройки для разделения The Vault и Yandex Music |
| `scripts/vi_radio_icon.luau` | скрипт VISE Luau, загружающий плитку станции |
| `scripts/vi_radio_sunset.png` | плитка «закат» для Yandex Music |
| `README.md`, `LICENSE`, `SHA256SUMS.txt` | инструкция, лицензия и контрольные суммы |

## Что в репозитории

- [release/VI-Radio-Yandex-Music-0.1.5-r4-RU.zip](release/VI-Radio-Yandex-Music-0.1.5-r4-RU.zip) — готовый архив для установки и распространения.
- [source/orderfix/orderfix.cpp](source/orderfix/orderfix.cpp) — возврат The Vault, отдельный текст и плитка Yandex Music, уникальный порядок станции.
- [source/autostart/autostart.cpp](source/autostart/autostart.cpp) — автозапуск Яндекс Музыки и SMTC-мост команд (Play/Pause/Next/Previous) в обход `WM_APPCOMMAND`.
- [source/padcontrol/pad.cpp](source/padcontrol/pad.cpp) — громкость станции с LT/RT (L2/R2) при удержании меню.
- [source/basepatch/patch_base.py](source/basepatch/patch_base.py) — генератор патча базы: добавляет секцию `.patch` с возвратом воспроизведения и снижением громкости до Play, проверяет SHA-256.
- [source/vise/vi_radio_icon.luau](source/vise/vi_radio_icon.luau) — загрузка плитки через VISE Luau.
- [source/config/yandex_radio.toml](source/config/yandex_radio.toml) — обязательные настройки базового мода.
- [assets/vi_radio_sunset.png](assets/vi_radio_sunset.png) — плитка станции.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) — как устроены исходники и как их собрать.
- [docs/BASE-PATCH.md](docs/BASE-PATCH.md) — что делает патч базы, как его собрать и как откатиться.

## Как это работает

- ASI-плагины загружаются VISE в процесс игры и работают в памяти. Файлы игры и её архивы не переписываются.
- Yandex Music добавляется как новая станция: мод клонирует шаблон VCRR для аудиодескриптора и вставляет копию в конец списка/колеса. Сам VCRR остаётся на месте.
- Название, исполнитель и текст станции подставляются хуками игрового текста. Плитка Yandex Music задаётся через VISE picture.
- Мод получает звук официального приложения Яндекс Музыки и подаёт его в радиотракт игры. Приложение при этом приглушается, чтобы звук не шёл дважды. При выходе из игры громкость приложения возвращается.
- Название трека и команды «следующий/предыдущий» берутся из медиасессии Windows, которую создаёт Яндекс Музыка. Мод не скачивает музыку и не обходит подписку или DRM приложения.
- Звук подчиняется игровой громкости радио и затухает с расстоянием, как у штатной станции.
- Если Яндекс Музыка перестаёт отвечать на команды медиасессии после простоя, это исправляет патч базового `yandex_radio.asi`: в начале тика link-потока, до обращения к медиа-сессии Windows, он один раз на переключение отправляет штатную background-команду play/pause. Перед командой Play патч сам вызывает штатное снижение громкости приложения, поэтому при возобновлении нет громкого «всплеска», пока игра подхватывает захваченный звук. Подробности — [docs/BASE-PATCH.md](docs/BASE-PATCH.md).
- `yandex_radio_autostart.asi` запускает Яндекс Музыку при старте игры, если вы забыли её открыть, и передаёт команды Play/Pause/Next/Previous прямо в её медиасессию Windows (SMTC), а не через глобальный `WM_APPCOMMAND`. Поэтому открытый Spotify или YouTube больше не перехватывают Play: музыка играет в Яндекс Музыке и попадает в игру. Если медиасессии Яндекс Музыки ещё нет, плагин один раз кратко нажимает её горячую клавишу K и возвращает фокус игре; дальше всё идёт через SMTC без переключения фокуса.

### Заменяет ли мод другую станцию?

**На колесе — нет.** Yandex Music добавляется отдельной станцией в конец списка (в логе: `141 -> 142`, слот колеса `22`). Штатные станции и VCRR-шаблон остаются.

**The Vault — не заменяется.** В исходной 0.1.5 название The Vault подменялось, а при `custom_icon = true` вместе с ним использовалась и его иконка. В этом комплекте `custom_icon = false`, а `yandex_radio_orderfix.asi` возвращает The Vault его текст и оставляет ему его иконку. У Yandex Music — отдельный текстовый ключ и отдельная плитка VISE. В проверенном запуске это две разные строки UI: у Yandex Music ключ `0xF60CF1EA` и плитка `0x5C8563D442989826`, у The Vault — ключ `0x6C6E7C4A` и его собственная иконка.

Для плитки Yandex Music берётся одна служебная UI-строка станции, которой нет в колесе. Это не The Vault; сама станция из общего списка не удаляется.

## Что изменено в этом комплекте

- `yandex_radio.asi`: в базу v0.1.5 добавлен патч возврата воспроизведения. Он вызывается в начале тика link-потока, до обращения к медиа-сессии Windows, и один раз на переключение отправляет штатную background-команду play/pause. Перед Play патч вызывает штатную функцию снижения громкости базы, чтобы приложение было приглушено до начала воспроизведения (без громкого старта). Подробности — [docs/BASE-PATCH.md](docs/BASE-PATCH.md).
- `yandex_radio_autostart.asi`:
  - при старте игры запускает официальную Яндекс Музыку в свёрнутом виде, если она не запущена, и возвращает фокус игре;
  - читает строки `background: Yandex window Play/Pause/Next/Previous` из `yandex_radio.log` и отправляет те же команды напрямую в медиа-сессию Яндекс Музыки через Windows SMTC (`TryPlayAsync`, `TryPauseAsync`, `TrySkipNextAsync`, `TrySkipPreviousAsync`), не затрагивая сессии Spotify/YouTube;
  - если сессии Яндекс Музыки ещё нет (приложение только запущено), один раз кратко переводит фокус на её окно, нажимает K и возвращает фокус игре; после создания сессии фокус больше не переключается;
  - после успешной инициализации SMTC нейтрализует глобальный `WM_APPCOMMAND` в background-функции базы, чтобы команда не уходила другому плееру. Если плагин не загружен, база работает по-старому.
- `yandex_radio_orderfix.asi`:
  - восстанавливает текст The Vault после базового мода и не позволяет ему остаться с названием «Yandex Music»;
  - выдаёт Yandex Music собственный текстовый объект с названием станции;
  - задаёт станции уникальный порядок, чтобы она не терялась при сортировке (с защитой от переполнения);
  - назначает плитку из VISE picture и не трогает иконку The Vault;
  - ждёт `yandex_radio_state.json` не бесконечно, а до 3 минут.
- `yandex_radio.toml`: отключены `custom_icon`, `album_art` и `icon_overlay`, чтобы базовый мод не забирал иконку The Vault. Этот файл обязателен. Из-за этого динамическая обложка трека и оверлей не используются — плитка Yandex Music статическая.
- `vi_radio_icon.luau` + `vi_radio_sunset.png`: отдельная плитка Yandex Music через VISE.
- `yandex_radio_pad.asi`:
  - LT/RT (L2/R2) меняют громкость станции шагом 10% с повтором при удержании;
  - громкость срабатывает **только при удержании меню радио**: D-pad влево на геймпаде, Q или CapsLock в машине или стрелка влево пешком;
  - исправлена первая версия плагина, которая ошибочно считала состояние `1` (контекст «в машине») открытым меню и меняла громкость без удержания.

Внешний watchdog `yandex_radio_resume.asi` из r2 больше не поставляется: в r3–r4 его заменил патч базы и мост команд. Исходник watchdog остаётся в теге `v0.1.5-r2`. Версия базы по-прежнему 0.1.5; исходники базового мода в репозиторий не входят.

## Требования

- Windows 11 x64.
- Cборка 1.0.2.1, запущенная через любой форк на базе Larp с загрузчиком VISE. Проверено на VISE 0.7.1 и форка vodka.
- VISE с `vise-luau.asi` для плитки станции. Без Luau станция работает, но плитка остаётся штатной.
- Официальное приложение Яндекс Музыки для Windows (установленное в `%LOCALAPPDATA%\Programs\YandexMusic` или зарегистрированное как протокол `yandexmusic`). Если приложению нужна подписка, она должна быть активной. Заранее открывать его не обязательно: `yandex_radio_autostart.asi` запустит его при старте игры. Если хотите, чтобы медиасессия существовала сразу, можно один раз включить трек и поставить на паузу до запуска игры.
- Для кнопок LT/RT — геймпад Xbox/XInput или DualSense (USB/Bluetooth). DualSense читается напрямую, если он не эмулируется как XInput.
- Не держите рядом мод VI Spotify Radio или другой мод, добавляющий станцию в тот же слот.

## Установка

1. Полностью закройте игру и лаунчер.
2. Установите VISE https://github.com/letilav0/VISE и распакуйте архив в корень VISE — папку, где лежат `vise_core.dll`, `plugins` и `scripts`. Папки `plugins` и `scripts` из архива должны слиться с существующими.
3. Если раньше стояла другая версия этой сборки, замените файлы с теми же именами и добавьте `yandex_radio_autostart.asi`. Если стояла 0.1.5-r2, дополнительно удалите из `plugins` файл `yandex_radio_resume.asi` (и при желании старый `yandex_radio_resume.log`): в r3–r4 он не нужен. Старые логи можно не удалять.
4. Проверьте, что в `plugins` лежат:
   - `yandex_radio.asi`
   - `yandex_radio_autostart.asi`
   - `yandex_radio_orderfix.asi`
   - `yandex_radio_pad.asi`
   - `yandex_radio.toml`
5. Проверьте, что в `scripts` лежат:
   - `vi_radio_icon.luau`
   - `vi_radio_sunset.png`
6. Не переименовывайте `yandex_radio.asi`: `yandex_radio_pad.asi` ищет его по имени и проверяет, что это сборка 0.1.5, а `yandex_radio_autostart.asi` — по имени модуля. В r4 это пропатченная база; не заменяйте её оригиналом 0.1.5 из другого источника, иначе фиксы не будут работать.
7. Запустите игру через VISE. Первый запуск мода может занять 30–40 секунд: он ждёт готовности радиоинтерфейса игры. Если Яндекс Музыка не была открыта, `yandex_radio_autostart.asi` запустит её в свёрнутом виде.
8. Откройте меню радио и выберите в конце списка **Yandex Music** с плиткой «закат».

Не удаляйте и не меняйте `yandex_radio.toml`: с `custom_icon = true` базовый мод снова начнёт использовать текст и иконку The Vault.

## Управление

### Клавиатура

| Действие | Клавиши |
| --- | --- |
| Открыть меню радио в машине | удерживать **Q** или **CapsLock** |
| Открыть портативное радио пешком | удерживать **←** (стрелка влево) |
| Следующий трек в открытом меню | **R** |
| Следующий трек без открытия меню | **Ctrl + →** |
| Предыдущий трек | **Ctrl + ←** |
| Громкость станции | **Ctrl + ↑ / Ctrl + ↓**, шаг 5% |
| Громкость станции в машине по кругу | **F** — если эта игровая привязка не переназначена |

Меню закрывается отпусканием удерживаемой клавиши. Команды Ctrl работают, пока станция выбрана и игра находится в фокусе.

### Геймпад

| Действие | Xbox / XInput | DualSense |
| --- | --- | --- |
| Открыть меню радио | удерживать **D-pad влево** | удерживать **D-pad влево** |
| Следующий трек | удерживать D-pad влево + **B** | удерживать D-pad влево + **○** |
| Предыдущий трек | удерживать D-pad влево + **X** | удерживать D-pad влево + **□** |
| Громкость станции | удерживать меню + **LT / RT** | удерживать меню + **L2 / R2** |

Громкость с геймпада:

- работает только при удержании меню радио и только когда окно игры активно;
- шаг — 10%, при удержании кнопки повторяется;
- работает и в машине, и в портативном радио;
- если нажать LT и RT одновременно, громкость не меняется;
- если меню открыто с клавиатуры (Q/CapsLock/←), триггеры геймпада тоже работают.

Громкость станции в моде (0–100%) — отдельная настройка. Общий ползунок радио в настройках игры по-прежнему влияет на звук. Значение громкости в машине и вне машины сохраняется раздельно.

## Проверка после запуска

Обычно достаточно открыть логи в папке `plugins`:

- `yandex_radio.log` — базовый мод: `custom station inserted at wheel slot 22; count 141->142`, строка версии `(Yandex Music v0.1.5)`. При возврате на станцию после простоя в логе могут появляться строки `background: Yandex window ...`; если остаётся `waiting for the Yandex media session`, значит, патч не сработал — пришлите лог.
- `yandex_radio_autostart.log` — автозапуск и мост команд: `autostart: Yandex Music was not running; launched minimized` (или `already running`), `bridge: SMTC ready`, `bridge: base WM_APPCOMMAND suppressed ...`, `bridge: Play -> SMTC 'ru.yandex.desktop.music' ...`. При первой сессии вместо SMTC будет `hotkey: K sent to Yandex Music; focus returned=1`, затем `bridge: Yandex session appeared ...`.
- `yandex_radio_restore.log` — исправления (`orderfix`): `label: The Vault text restored ... now 'The Vault'` и `icon: custom row ... -> VISE picture ...`.
- `yandex_radio_pad.log` — геймпад: `yandex_radio.asi v0.1.5 found`, `radio menu held`, затем `LT/RT station volume ...`.
- `vise.log` — загрузка плагинов и строка `vi_radio_icon: loaded 0x...`.

Логи дописываются между запусками, а `yandex_radio_state.json` перезаписывается при каждом запуске. Если станция уже была выбрана, а треки не переключаются, проверьте, что игра в фокусе и в логе есть `sent next song`.

## Если что-то не работает

**Станции нет в радио или станция не играет**

- Проверьте в `vise.log`, что загружены `yandex_radio.asi`, `yandex_radio_autostart.asi`, `yandex_radio_orderfix.asi` и `yandex_radio_pad.asi`.
- Убедитесь, что игра — 1.0.2.1, а VISE и его плагины не обновлялись до несовместимой сборки.
- Уберите VI Spotify Radio или другой мод, использующий тот же слот станции.
- Проверьте `yandex_radio_autostart.log`: при проблемах с автозапуском там будет `autostart: launch failed ...` или `Yandex Music executable not found`; в этом случае запустите Яндекс Музыку вручную, включите любой трек и перезапустите игру.
- Подождите 30–40 секунд после загрузки: мод ждёт радиоинтерфейс.

**Звук есть, но нет плитки или она штатная**

- Проверьте файлы `scripts\vi_radio_icon.luau` и `scripts\vi_radio_sunset.png`.
- В `vise.log` должна быть строка `vi_radio_icon: loaded 0x...`. Скрипт повторяет попытки загрузки несколько минут.
- Если VISE Luau недоступен, станция остаётся рабочей, но плитка будет штатной.

**The Vault снова называется «Yandex Music»**

- Проверьте, что `yandex_radio_orderfix.asi` загружен.
- Проверьте, что `yandex_radio.toml` лежит рядом с ASI и содержит `custom_icon = false`, `album_art = false`, `icon_overlay = false`.
- Если включали `custom_icon = true`, верните `false` и перезапустите игру.

**LT/RT не меняют громкость**

- Удерживайте D-pad влево (или Q / CapsLock / пока открыто меню) в момент нажатия триггера. Вне удержания меню громкость не меняется — это сделано намеренно.
- Убедитесь, что игра в фокусе, а в `yandex_radio_pad.log` есть строка `yandex_radio.asi v0.1.5 found`.
- Если базовый мод обновлён до другой сборки, компаньон откажется с ней работать и напишет `is not the supported v0.1.5 build`.
- Xbox-геймпад должен определяться как XInput. DualSense при наличии XInput-эмулятора работает как XInput-геймпад.

**После возврата на станцию музыка не возобновляется**

- Убедитесь, что используется `yandex_radio.asi` из r4 (пропатченная база 0.1.5), `yandex_radio_autostart.asi` загружен, а старый `yandex_radio_resume.asi` из r2 удалён из `plugins`.
- Проверьте SHA-256 файла: у оригинальной непропатченной базы 0.1.5 хеш `EDE03BA8C10260523158DFD290AE233DFD2972B7DD560480A8CE65C47E21AAC5`, у пропатченной из r4 — `44FEC5A1D85885FC3CC77FC47E26071A69D62B519754000A7D62197AAC9C10FB`.
- Если в `yandex_radio.log` при возврате на станцию остаётся `link: ... waiting for the Yandex media session`, пришлите логи `yandex_radio.log` и `yandex_radio_autostart.log`.
- В `yandex_radio_autostart.log` должны быть `bridge: SMTC ready`, `bridge: base WM_APPCOMMAND suppressed ...` и строка `bridge: Play -> SMTC ...` (или `hotkey: K sent ...` для первой сессии). Если там `game is not foreground; skipped`, верните фокус игре и выберите станцию ещё раз.

**Играет Spotify или YouTube вместо Яндекс Музыки**

- Убедитесь, что в `plugins` лежит `yandex_radio_autostart.asi` из r4 и он загружен по `vise.log`: именно он отправляет Play/Pause/Next/Previous в медиасессию Яндекс Музыки и отключает глобальный `WM_APPCOMMAND`. Без него команда Play у необработанного окна уходит текущему плееру Windows.
- В `yandex_radio_autostart.log` при этом должна быть строка `bridge: base WM_APPCOMMAND suppressed ...`; если вместо неё `base background signature differs`, значит, файл `yandex_radio.asi` не из этой сборки 0.1.5.
- Если Яндекс Музыка была закрыта, автозапуск откроет её свёрнутой; при первом выборе станции плагин один раз кратко переключит фокус на неё (строка `hotkey: K sent ...`) и вернёт фокус игре.

**Громкий звук в первые полсекунды после возобновления**

- Убедитесь, что `yandex_radio.asi` именно из r4 с хешем `44FEC5A1D85885FC3CC77FC47E26071A69D62B519754000A7D62197AAC9C10FB`: в r4 патч снижает громкость Яндекс Музыки до команды Play. В `yandex_radio.log` строка `inject: Yandex Music lowered ...` должна идти раньше `background: Yandex window Play`.

**F выходит из машины**

F — игровая привязка. Если вы переназначили её через TrueKeys или другой мод, используйте **Ctrl + ↑ / Ctrl + ↓** (громкость) и **Ctrl + → / ←** (треки). Для TrueKeys помогает строка в разделе `[radio : -]` файла `truekeys.ini`:

```ini
F = tap:HUD_QUICK_SELECT_AUDIO_VOLUME_CYCLE
```

**Приложение Яндекс Музыки стало тихим после запуска игры**

Это штатно: мод приглушает приложение и направляет его звук через игру. После выхода из игры громкость приложения возвращается. Если игра завершилась аварийно, запустите её ещё раз или проверьте громкость приложения вручную.

## Удаление

1. Закройте игру.
2. Удалите из `plugins`: `yandex_radio.asi`, `yandex_radio_autostart.asi`, `yandex_radio_orderfix.asi`, `yandex_radio_pad.asi`, `yandex_radio.toml`.
3. Удалите из `scripts`: `vi_radio_icon.luau`, `vi_radio_sunset.png`.
4. При желании удалите созданные модом логи и файлы состояния: `yandex_radio.log`, `yandex_radio_autostart.log`, `yandex_radio_restore.log`, `yandex_radio_pad.log`, `yandex_radio_state.json`, `yandex_radio_level.txt`, `yandex_radio_portable_level.txt`. Если обновлялись с r2, можно удалить и старый `yandex_radio_resume.log`.

Если оставить `yandex_radio.asi` без компаньонов, проблема с названием/иконкой The Vault может вернуться, а без `yandex_radio_autostart.asi` не будет автозапуска и обхода приоритета Spotify/YouTube. Для полного удаления убирайте все четыре ASI.

## Авторство и лицензия

- База: [**Yandex-Music-Radio**](https://github.com/MAARRIIK/GTA-VI-Yandex-Music-Radio) (MAARRIIK), версия 0.1.5. Используется готовый бинарник базового мода; для r4 он пропатчен ([docs/BASE-PATCH.md](docs/BASE-PATCH.md)), его исходники в этот репозиторий не включены.
- Основа проекта: [**Spotify Radio**](https://github.com/c4k3ss/GTA-VI-Spotify-Radio) от c4k3ss. Базовый код распространяется по лицензии MIT; текст — в [licenses/VI-Spotify-Radio-MIT.txt](licenses/GTA-VI-Spotify-Radio-MIT.txt).
- Исходники компаньонов, патч-скрипта, VISE-скрипта и документация этого репозитория — © jecknaguib-pixel, лицензия MIT (`LICENSE`).
- Патч базы и компаньоны рассчитаны на точную сборку 0.1.5: `orderfix`, `pad` и `autostart` используют её смещения/строки, `patch_base.py` — байты и SHA-256 исходной базы. Для другой версии нужна адаптация.
- См. также [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Мод не связан с Яндексом или Rockstar Games. GTA VI и её оформление принадлежат их правообладателям.
