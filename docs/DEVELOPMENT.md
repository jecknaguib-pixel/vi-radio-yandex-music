# Исходники и сборка

## Что здесь есть

| Путь | Назначение |
| --- | --- |
| `source/orderfix/orderfix.cpp` | Возвращает текст The Vault, создаёт отдельный текстовый объект Yandex Music, задаёт ей плитку из VISE picture и уникальный порядок станции. |
| `source/padcontrol/pad.cpp` | Добавляет громкость станции на LT/RT (L2/R2), только пока удерживается меню радио. |
| `source/basepatch/patch_base.py` | Патчит базовый `yandex_radio.asi` v0.1.5: добавляет секцию `.patch` с исправлением возврата воспроизведения. Принимает `--src`/`--out`, проверяет SHA-256 исходника и результата. |
| `source/vise/vi_radio_icon.luau` | Загружает `vi_radio_sunset.png` как VISE picture. |
| `source/config/yandex_radio.toml` | Отключает иконку/обложку/оверлей базового мода, чтобы он не забирал иконку The Vault. |
| `assets/vi_radio_sunset.png` | Плитка Yandex Music. |
| `docs/BASE-PATCH.md` | Подробное описание патча базы, проверок, сборки и отката. |

Исходников базового мода в этом репозитории нет. Используется готовый
бинарник `yandex_radio.asi` v0.1.5, который лежит в release ZIP. В r3 он
пропатчен `source/basepatch/patch_base.py`. Смещения в `orderfix` и `pad`
рассчитаны именно на эту сборку, а патч базы привязан к точным байтам 0.1.5;
на другой версии всё это нужно перепроверять.
`yandex_radio_pad.asi` дополнительно проверяет версию базы и отказывается
работать с неподходящей.

Исходник старого watchdog из r2 (`source/resumefix/resume.cpp`) доступен в
теге `v0.1.5-r2`.

## Сборка компаньонов

Компаньоны — обычные Win32 DLL (C++17), которые VISE загружает с
расширением `.asi`. Внешних библиотек, кроме системных Windows, они не
требуют. Для пересборки нужны компилятор C++ с Windows SDK и заголовками
Win32.

Пример с `clang-cl` из окружения с настроенными `INCLUDE`/`LIB`:

```powershell
clang-cl /nologo /O2 /MT /LD /std:c++17 /DUNICODE /D_UNICODE `
  orderfix.cpp /link /OUT:yandex_radio_orderfix.asi

clang-cl /nologo /O2 /MT /LD /std:c++17 /DUNICODE /D_UNICODE `
  pad.cpp /link /OUT:yandex_radio_pad.asi
```

## Патч базы

Оригинальный `yandex_radio.asi` v0.1.5 можно взять из архива r2 или из тега
`v0.1.5-r2`. Патчер запускается из корня репозитория:

```powershell
python source/basepatch/patch_base.py `
  --src path\to\original\yandex_radio.asi `
  --out path\to\yandex_radio.asi
```

Скрипт проверяет SHA-256 исходника и результата (полные значения — в
[docs/BASE-PATCH.md](BASE-PATCH.md)), поэтому случайно патчить уже
пропатченный файл или другую версию базы он не будет. Подробности — в
[docs/BASE-PATCH.md](BASE-PATCH.md).

Результат кладётся в `plugins` рядом с `yandex_radio.toml`. Для работы плитки
нужен `vise-luau.asi`, `scripts/vi_radio_icon.luau` и
`scripts/vi_radio_sunset.png`.

## Зависимости от версии базы

- `orderfix.cpp` использует смещения объекта радио и UI-таблицы сборки 0.1.5,
  а также ключи текста `The Vault` и `Yandex Music`.
- `pad.cpp` использует RVA функций управления станцией и проверяет строку
  версии `(Yandex Music v0.1.5)`.
- `patch_base.py` использует точные RVA и байты исходной сборки 0.1.5 и
  проверяет SHA-256; для другой версии нужен отдельный патч.
- `vi_radio_icon.luau` не зависит от версии базы: он просто загружает
  picture через API VISE.

## Проверка

После запуска смотрите логи в `plugins`: `yandex_radio.log` (базовый мод),
`yandex_radio_restore.log` (orderfix), `yandex_radio_pad.log` (геймпад), а
также `vise.log` (загрузка ASI и picture). В `yandex_radio.log` при возврате
на станцию после простоя могут появляться строки `background: Yandex window ...`;
зависание на `waiting for the Yandex media session` означает, что патч не
сработал. Старый `yandex_radio_resume.log` из r2 в r3 не создаётся.
