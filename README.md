# The Legend of Zelda: The Wind Waker HD — Recompiled for Android

*(English description below · [Русское описание ниже](#-the-legend-of-zelda-the-wind-waker-hd--порт-для-android))*

A unified native Android (`arm64-v8a`, Vulkan) static recompilation port of **The Legend of Zelda: The Wind Waker HD** (Wii U — USA, EUR, and JPN dumps).  
Built on the feature-rich **GreenNaugahyde** base (`TWWHD Randomizer`, mod packs, achievements, progress checklist/map, Paper UI, Wi-Fi dual-device GamePad/TV mode, GPU-generated 60 fps) combined with **SSunnKing Enhanced** performance & QoL additions (`40 fps` 120 Hz pacing via `AChoreographer`, CPU core pinning, `GX2DrawDone` modes, Bloom intensity control, optional combat quick moves), plus **4:3 (Original GameCube)** aspect ratio and **automatic Russian translation (`Zelda64Rus v1.03`)** for USA/EUR dumps.

**The repository and APK contain no copyrighted game files, keys, or Lossless Scaling binaries.** You supply your own legally dumped Wii U copy (`.wua` or `.wud`/`.wux` + keys).

---

## Key Features

- **Native ARM64 Recompilation & Vulkan Renderer**: On-device LLVM 20 static recompilation on first start; subsequent launches load in ~0.5 s. Accepts `.wua` archives, `.wud`/`.wux` + keys, or already extracted `code/` + `content/` folders (**Choose game folder…**).
- **Auto & Manual Aspect Ratio (`Auto` default, `4:3` to `32:9`)**:
  - **Auto (Screen shape)** *(default)* — automatically matches your device screen (`4:3` handhelds such as Anbernic RG477M, `16:9`, `20:9`/`21:9` phones, or foldables) with proper Vert+ / Hor+ projection.
  - **4:3 (Original GameCube)**, **16:9 (Wii U)**, **16:10**, **21:9 (Ultrawide)**, **32:9 (Super ultrawide)** for explicit override.
- **Frame Rate & Smoothness**:
  - **30 fps (original)**
  - **40 fps (120 Hz balanced)** with `AChoreographer` display VSync lock
  - **60 fps / 120 fps** native frame interpolation (with `GreenNaugahyde v0.9.9f` interpolation fixes, exact `59.94 ↔ 60.00 Hz` display VSync lock with `2.0%` snap tolerance, and fast 256×2-cached asynchronous uniform-block snapshotting eliminating 1-frame shadow/lighting flicker at 60 fps)
  - **60 fps (generated)** (GPU optical flow, lightweight on CPU)
  - Optional **LSFG 3** frame generation with your own `Lossless.dll`.
- **Performance & Hardware Tuning**:
  - **CPU cores** selector (*Automatic*, *Performance cores*, *Prime core (renderer)*, *Prime core (game)*) + Android ADPF hints.
  - **Experimental `GX2DrawDone`** synchronization modes (*Wait*, *One behind*, *No wait*).
  - **Bloom strength** slider (`0%`–`200%`), optional **Distant shadows** toggle (`On` by default; turns off the far shadow cascade for weaker GPUs), Dynamic Resolution scaling (`Off` by default, manual toggle), lossless AFBC & `DONT_CARE` tile-GPU pass optimizations, Ambient Occlusion fixes, `16×` anisotropic filtering, **FPS counter** (`Off` / `FPS only` / `Full overlay` right on the Graphics tab), background shader-cache compression/writes (`shaders.bin`) eliminating location-entry stutters, `16 ms` idle message-loop throttling, Mali/Dimensity Vulkan synchronization & pipeline-eviction stability fixes with automatic pipeline cache compatibility versioning (`Clear shader cache` after major updates), and custom **AdrenoTools Vulkan drivers** (Mesa Turnip, etc.).
- **Diagnostic Session Logging & Export**:
  - Automatic rotating session logs stored inside app files (`captures/session_current.log` and `session_prev.log`, signal-safe flush on crash), optional **Verbose logging** toggle (`Graphics > Advanced`), and one-tap **Export logs** (saving a scrubbed `.zip` to `Downloads/ZeldaWWHD`, any SAF folder, or Share without personal paths/tokens/save names).
- **Gameplay, Randomizer & QoL**:
  - **Controller-First Handheld & Gamepad Detection**: Automatically detects built-in Android handheld controls (e.g. Anbernic, Retroid, Odin) and USB/Bluetooth gamepads from frame one, prioritizes controller setup over touch onboarding, keeps virtual controls hidden in **Auto** mode (even on accidental screen taps or GamePad screen touches), tracks held buttons/sticks/triggers **per connected device** (fixing dual Switch 1 Joy-Con stick interference and `SL`/`SR` collisions), and hot-switches cleanly via `InputDeviceListener`.
  - **Separate Music & Sound Effects Volume (`0%`–`200%`)**: Independent sliders with a soft limiter above 100%, plus upstream `v0.9.9d–f` stability fixes (shader uniform bounds check, per-core `OSWaitRendezvous`, `NoDestroy` quit-hang fix, `thread_chain` picto save-state fix, `moon_jump` lava/event safety, Tower of the Gods `walk_doors_hold`, EUR/JPN randomizer symbols, `OptionsMenu.fitToWindow()`, and unusable last-session notice).
  - **Automatic Gyro / IMU Axis Alignment**: Automatically detects `0°/90°/180°/270°` built-in sensor mounting offsets relative to the screen from the gravity vector (cached per sensor & OS build; re-calibrates on toggling **Motion controls**, leaving external controllers untouched). Also adapts minigame hint choice boxes (`GameHint`), tab focus cursor brackets, full-height `4:3` options/inventory sheets, native `4:3` File Select with a controller, automatic top-right HUD button cluster anchoring (`CommandGuide_00`) on `4:3` and other non-`16:9` aspects (switching cleanly with HDMI `4:3 ↔ 16:9`), and localized Save/Load buttons cleanly for `4:3` and custom font padding.
  - Built-in **TWWHD Randomizer 1.2.0**, Cemu graphic/file **Mod packs** (`.zip`/`.rar`/`.7z`), custom GameCube player models, **Achievements**, **Progress Checklist & Sea Map**, Save States (`5` slots + auto-save, safe **No / Yes** overwrite prompt defaulting controller focus to **No**), game-style focus cursor brackets (`MenuCursor`) in `GameDialog` dialogs, `.gci` save import.
  - Flexible & Classic touch controls (`Auto` / `Always on` / `Off` selector), customizable HUD editor, optional **Combat quick moves** (Jump Attack, Vertical Slash, Spin Attack, Dodge), Picto Box pages & postbox figurine delivery, Wi-Fi multi-device GamePad / Screen mode.
  - **Russian Translation Support (USA & EUR) + Full Russian App UI**:
  - Complete Russian app interface (`values-ru`).
  - Automatic non-destructive **[Zelda64Rus v1.03](https://shedevr.org.ru/zelda64rus/translations.html)** overlay support on **USA** and **EUR** game copies when Russian is selected or matched to device locale, configurable under **Game > Russian patch source** (`Auto (keep embedded if found)` / `Bundled` / `Dump / mod packs only`) so pre-patched dumps and mod packs work without conflicts (JPN dumps cleanly remain in Japanese).
- **Built-in App Updater**:
  - Background update checks via GitHub Releases (at most once per 12 hours, can be toggled off) and one-tap manual **Check for updates** in **Game** settings, **About**, and the setup screen, with SHA-256 verification before installing.

## Quick Start & Guides

- English setup guide: [Guides/en/getting-started.md](Guides/en/getting-started.md)
- Credits & third-party licenses: [THANKS.md](THANKS.md) · [LICENSE](LICENSE) (MPL-2.0)

## Building From Source

Requirements: JDK 17, Android SDK (API 36), NDK `27.2.12479018`, CMake 3.22+, Ninja, Python 3, and prebuilt Android arm64 LLVM 20.1.8 (`tools/android/build-llvm.sh`).

```sh
cd android
./gradlew assembleRelease -PwwhdDeviceRecomp -PwwhdLlvmDir=/path/to/llvm-install --max-workers=1
```

*(Public source branch omits non-source translation binary assets; place `Boot_00.szs` and `permanent_2d_UsEnglish.pack` into `android/app/src/main/assets/rus_patch/` alongside `Readme_Zelda_WW_HD_RUS_v1.03.txt` if bundling the Russian overlay into a custom APK.)*

---

# The Legend of Zelda: The Wind Waker HD — Порт для Android

Единый нативный Android-порт (`arm64-v8a`, Vulkan) со статической рекомпиляцией **The Legend of Zelda: The Wind Waker HD** (поддержка копий **USA**, **EUR** и **JPN**).  
Объединяет богатый функционал **GreenNaugahyde** (встроенный рандомайзер `TWWHD Randomizer`, мод-паки, достижения, трекер прогресса и карта находок, меню в стиле игры, режим GamePad/Экран по Wi-Fi, генерация 60 fps на GPU) и лучшие оптимизации из **SSunnKing Enhanced** (`40 fps` для экранов 120 Гц с `AChoreographer`, привязка к ядрам CPU, режимы `GX2DrawDone`, настройка Bloom и опциональные быстрые боевые приёмы), дополненные **оригинальным соотношением сторон 4:3 (GameCube)** и **автоматическим русификатором `Zelda64Rus v1.03`**.

**В репозитории и самом APK нет файлов игры, ключей Wii U или библиотек Lossless Scaling.** Пользователь предоставляет свой легальный образ (`.wua` или `.wud`/`.wux` + ключи).

## Основные возможности

- **Выбор и автоопределение соотношения сторон (`Авто` по умолчанию, `4:3` — `32:9`)**:
  - **Авто (по форме экрана)** *(по умолчанию)* — автоматически подбирает правильные пропорции для экрана устройства (`4:3` на портативных консолях вроде Anbernic RG477M, `16:9`, `20:9`/`21:9` на смартфонах и складных экранах).
  - **4:3 (Оригинал GameCube)**, **Оригинал 16:9**, **16:10**, **21:9 (Сверхширокий)**, **32:9 (Суперширокий)** — для принудительного выбора.
- **Простой импорт копии игры**: поддержка `.wua`, `.wud`/`.wux` + `.key`, а также уже распакованных папок с `code/` и `content/` через кнопку **«Выбрать папку с игрой…»** (или копированием в `files/import`).
- **Частота кадров и плавность**:
  - **30 к/с (оригинал)**, **40 к/с (баланс для 120 Гц)** с синхронизацией `AChoreographer`, **60 / 120 к/с (интерполяция)** (с бэкпортом фиксов `v0.9.9f`, точной привязкой `59.94 ↔ 60.00 Гц` VSync с допуском `2.0%` и ускоренным 256×2-кэшированным снапшотированием uniform-блоков без 1-кадровых мерцаний теней/света), **60 к/с (генерация на GPU)**, а также поддержка `Lossless.dll` (LSFG 3).
- **Тонкая настройка железа и графики**:
  - **Ядра CPU** (*Авто*, *Производительные ядра*, *Prime-ядро для рендера или игры*) + Android ADPF hints.
  - **Экспериментальный `GX2DrawDone`** (*Ожидание*, *На 1 кадр впереди*, *Без ожидания*).
  - Регулятор свечения **Bloom (`0%`–`200%`)**, переключатель **Дальние тени** (**Вкл** по умолчанию; отключает дальний каскад теней на слабых GPU), динамическое разрешение (**Выкл** по умолчанию, включается вручную), фоновая запись/сжатие кэша шейдеров (`shaders.bin`) без фризов при входе в локации, троттлинг фонового цикла сообщений (`16 мс`), оптимизации Mali/тайловых GPU (lossless AFBC и `DONT_CARE`), фиксы Ambient Occlusion, 16× анизотропия, быстрый **Счётчик FPS** (`Выкл` / `Только FPS` / `Полный оверлей` на вкладке **Графика**), улучшения стабильности Vulkan на Mali/Dimensity (отложенная очистка конвейеров, синхронизация семафоров, автопроверка кэша пайплайнов после обновлений + кнопка **Очистить кэш шейдеров**), поддержка драйверов **AdrenoTools (Mesa Turnip)**.
- **Диагностическое логирование и экспорт логов**:
  - Постоянные ротируемые логи сессии в хранилище приложения (`captures/session_current.log` и `session_prev.log` со сбросом при сбоях), тумблер **Подробное логирование** в **Графика › Дополнительно** и кнопка **Экспорт логов** (выгрузка очищенного от личных данных `.zip` в `Downloads/ZeldaWWHD`, выбранную папку или `Поделиться`).
- **Автоматический русификатор (`Zelda64Rus v1.03`) и полный русский интерфейс**:
  - Интерфейс приложения и все настройки полностью переведены на русский язык (`values-ru`).
  - Русификатор текста, меню и шрифтов **[Zelda64Rus v1.03](https://shedevr.org.ru/zelda64rus/translations.html)** включается **автоматически** и работает как универсальный оверлей поверх **USA** и **EUR** образов без изменения оригинальных файлов, а режим **Источник русификации** (**Игра**) автоматически распознаёт уже вшитый перевод или русифицирующие мод-паки без конфликтов (для **JPN** образов игра остаётся на японском языке).
- **Приоритет геймпада и игровых консолей**:
  - Встроенный контроллер портативных Android-консолей (Anbernic, Retroid, Odin и др.) и внешние USB/Bluetooth-геймпады определяются **автоматически с первой секунды** — до показа виртуального управления.
  - При первом запуске с геймпадом сразу предлагается его настройка вместо сенсорного мастера, виртуальные кнопки скрыты с первого кадра и не выскакивают при случайном касании экрана или работе с картой/инвентарём (режимы **Авто (скрывать при геймпаде)** / **Всегда включено** / **Выкл** в настройках, горячее подключение/отключение через `InputDeviceListener`), а состояние кнопок, триггеров и стиков ведётся **раздельно для каждого устройства** (поддержка пары Switch 1 Joy-Con без перебивания стиков и коллизий `SL`/`SR`).
  - **Раздельная громкость музыки и звуковых эффектов (`0%`–`200%`)** с мягким лимитером выше 100%, плюс бэкпорты стабильности из `GreenNaugahyde v0.9.9d–f` (bounds-check uniform-регистров, `OSWaitRendezvous`, `NoDestroy` против зависания при выходе, `thread_chain` для save states до/после первого пикто, `moon_jump`, `walk_doors_hold` в Башне Богов, рандомайзер EUR/JPN, `fitToWindow()`, уведомление о несовместимом `Last session`).
  - **Автоматическая калибровка осей гироскопа**: автоматически определяет смещение встроенного IMU (`0°/90°/180°/270°`) относительно экрана на Android-портативках по вектору гравитации (перекалибровка — выкл/вкл **Управление движением**, внешние геймпады не затрагиваются), а экран «Выбор файла» при игре с геймпадом, полноэкранное меню настроек/инвентарь, рамка фокуса вкладок, правый верхний блок кнопок HUD (`CommandGuide_00`) на `4:3` и других нестандартных экранах (с корректным возвратом при `4:3 ↔ 16:9` по HDMI), окна подсказок мини-игр и кнопки Сохранить/Загрузить адаптируются под `4:3` и кириллицу без обрезки текста.
- **Рандомайзер, моды и удобства**:
  - `TWWHD Randomizer 1.2.0`, графические и файловые мод-паки (`.zip`/`.rar`/`.7z`), достижения, карта прогресса, 5 слотов быстрых состояний (с безопасным подтверждением перезаписи **Нет / Да**, фокусом геймпада по умолчанию на **Нет** и игровой рамкой фокуса `MenuCursor` в диалогах), импорт `.gci` сохранений GameCube, гибкое сенсорное управление + быстрые боевые приёмы (**JA**, **VS**, **SP**, **DG**).
- **Встроенное автообновление APK**:
  - Автопроверка новых релизов на GitHub при запуске (не чаще раза в 12 ч, отключается в меню **Игра**) и ручная кнопка **Проверить обновления** (в настройках, окне «О программе» и на экране настройки) с проверкой SHA-256 перед установкой.

## Документация и благодарности

- Руководство по запуску на русском: [Guides/ru/getting-started.md](Guides/ru/getting-started.md)
- Список авторов и лицензий сторонних компонентов: [THANKS.md](THANKS.md) · [LICENSE](LICENSE) (MPL-2.0)

---

*Unofficial fan project. Not affiliated with or endorsed by Nintendo.*
