# Исходники и сборка

## Что здесь есть

| Путь | Назначение |
| --- | --- |
| `source/orderfix/orderfix.cpp` | Возвращает текст The Vault, создаёт отдельный текстовый объект Yandex Music, задаёт ей плитку из VISE picture и уникальный порядок станции. |
| `source/padcontrol/pad.cpp` | Добавляет громкость станции на LT/RT (L2/R2), только пока удерживается меню радио. |
| `source/resumefix/resume.cpp` | Следит за `yandex_radio.log` и, если база пишет `ours=true radio_on=true game_paused=false yandex=paused`, нажимает Play/Pause (K) в Яндекс Музыке и возвращает фокус в игру. |
| `source/vise/vi_radio_icon.luau` | Загружает `vi_radio_sunset.png` как VISE picture. |
| `source/config/yandex_radio.toml` | Отключает иконку/обложку/оверлей базового мода, чтобы он не забирал иконку The Vault. |
| `assets/vi_radio_sunset.png` | Плитка Yandex Music. |

Исходников базового мода в этом репозитории нет. Используется готовый
бинарник `yandex_radio.asi` v0.1.5, который лежит в release ZIP. Смещения в
`orderfix` и `pad` рассчитаны именно на эту сборку, а `resumefix` зависит от
формата её строк `link:`; на другой версии их нужно перепроверять.
`yandex_radio_pad.asi` дополнительно проверяет версию базы и отказывается
работать с неподходящей.

## Сборка компаньонов

Все компаньоны — обычные Win32 DLL (C++17), которые VISE загружает с
расширением `.asi`. Внешних библиотек, кроме системных Windows, они не
требуют. В релизе используются готовые ASI; для пересборки нужны компилятор
C++ с Windows SDK и заголовками Win32.

Пример с `clang-cl` из окружения с настроенными `INCLUDE`/`LIB`:

```powershell
clang-cl /nologo /O2 /MT /LD /std:c++17 /DUNICODE /D_UNICODE `
  orderfix.cpp /link /OUT:yandex_radio_orderfix.asi

clang-cl /nologo /O2 /MT /LD /std:c++17 /DUNICODE /D_UNICODE `
  pad.cpp /link /OUT:yandex_radio_pad.asi

clang-cl /nologo /O2 /MT /LD /std:c++17 /DUNICODE /D_UNICODE `
  resume.cpp /link /OUT:yandex_radio_resume.asi
```

Результат кладётся в `plugins` рядом с `yandex_radio.asi` и
`yandex_radio.toml`. Для работы плитки нужен `vise-luau.asi`,
`scripts/vi_radio_icon.luau` и `scripts/vi_radio_sunset.png`.

## Зависимости от версии базы

- `orderfix.cpp` использует смещения объекта радио и UI-таблицы сборки 0.1.5,
  а также ключи текста `The Vault` и `Yandex Music`.
- `pad.cpp` использует RVA функций управления станцией и проверяет строку
  версии `(Yandex Music v0.1.5)`.
- `resume.cpp` не использует смещения: он разбирает строки `link:` из
  `yandex_radio.log` и требует стандартную горячую клавишу Play/Pause `K`
  в Яндекс Музыке.
- `vi_radio_icon.luau` не зависит от версии базы: он просто загружает
  picture через API VISE.

## Проверка

После запуска смотрите логи в `plugins`: `yandex_radio.log` (базовый мод),
`yandex_radio_restore.log` (orderfix), `yandex_radio_pad.log` (геймпад) и
`yandex_radio_resume.log` (автовозобновление), а также `vise.log` (загрузка
ASI и picture).
