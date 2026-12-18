# Getting Started Guide (English)

## Requirements

- **64-bit ARM (`arm64-v8a`) Android device** running **Android 11 (API 30) or newer** with Vulkan support.
- Your own legal copy of **The Legend of Zelda: The Wind Waker HD (Wii U)**:
  - Either a Cemu `.wua` archive (no keys required), or
  - A Wii U disc image (`.wud` / `.wux`) together with its disc `.key` and console `common.key`, or
  - Already extracted `code/`, `content/`, `meta/` folders.
- At least **4 GB of free storage** (extraction ~1.7 GB + on-device LLVM compilation cache + shader cache).

## First Launch

1. Install and launch the APK.
2. Tap **Choose your game files…** to select `.wua` (or `.wud`/`.wux` + `.key` + `common.key`), or tap **Choose game folder…** to import an already extracted folder (`code/`, `content/`, `meta/`).
   - *Android 11+ Storage Access note:* pick the specific game folder itself (for example inside `Games/` or `Documents/`), not a restricted root directory like `Download/` or internal storage root.
3. Wait for extraction and on-device LLVM compilation to finish (a few minutes on modern Snapdragon/Dimensity SoCs). You may minimize the app — progress continues in the background notification.

## Recommended Settings

- **Controllers & Handhelds (`Controls > On-screen controls`)**:
  - Physical USB/Bluetooth gamepads and built-in Android handheld controls are detected automatically on startup and prioritized over on-screen touch controls.
  - Default mode is **Auto (hide with controller)**: virtual buttons stay hidden from the first frame while a controller is connected (tapping the GamePad screen/map or accidentally touching the display won't bring them back), and reappear automatically if the controller is disconnected. Change anytime under **Controls › On-screen controls** (`Auto` / `Always on` / `Off`).
  - **Gyro / Motion controls**: built-in IMU axis offsets (`0°/90°/180°/270°`) on handhelds are detected automatically within ~1 second after lifting the device to playing posture; toggle **Motion controls** off and back on to recalibrate.
- **Aspect Ratio (`Graphics > Screens > Screen aspect ratio`)**:
  - **Auto (Screen shape)** is active by default and automatically adapts to `4:3` handhelds (e.g. Anbernic RG477M), `16:9`, or `20:9`/`21:9` smartphones without letterboxing.
  - You can also force **4:3 (Original GameCube)**, **Original 16:9**, **16:10**, **21:9**, or **32:9**.
- **Frame Rate & FPS Counter (`Graphics > Frame rate` / `FPS counter`)**:
  - **40 fps** on 120 Hz displays gives smooth pacing with lower CPU heat than 60 fps.
  - **60 fps / 120 fps** for flagship SoCs (with UBO snapshotting and exact 60 Hz VSync lock preventing shadow/lighting flicker), or **60 fps (generated)** for lighter CPU load. **Dynamic resolution** is **Off** by default and can be enabled manually if needed.
  - Toggle **FPS counter** right on the **Graphics** tab (`Off` / `FPS only` / `Full overlay`), and customize layout or metrics under **Performance overlay**.
- **Advanced (`Graphics > Advanced`)**:
  - Try **Performance cores** under `CPU cores` to reduce thermal throttling during long sessions.
  - On Adreno GPUs, if the system driver flickers or hangs, install a recent **Mesa Turnip** AdrenoTools `.zip` driver.
  - After a major app update or driver change, the pipeline cache checks compatibility automatically; if visual artifacts still appear, tap **Clear shader cache**.
- **Russian Language & Updates (`Game`)**:
  - On **USA** and **EUR** dumps, selecting Russian automatically activates the non-destructive [Zelda64Rus v1.03](https://shedevr.org.ru/zelda64rus/translations.html) overlay patch. Use **Russian patch source** (`Auto (keep embedded if found)` / `Bundled` / `Dump / mod packs only`) if your copy already includes Russian files or custom translation mods. **JPN** dumps run in Japanese.
  - Tap **Check for updates** (or toggle automatic checks) in **Game**, **About**, or the setup screen to download new verified GitHub Releases.

## Diagnostic Logging & Exporting Logs

Session logs are always recorded continuously in a lightweight lock-free buffer inside the app's private storage:
- `Android/data/<app-package>/files/captures/session_current.log` (active session, rotated at 6 MiB to `session_prev.log`, automatically flushed on native crashes).
- Crash reports are saved alongside in `files/crash/`.

To capture extra Vulkan, GPU memory, and performance metrics for bug reports:
1. Open **Graphics > Advanced** and enable **Verbose logging**.
2. Play until the issue reproduces.
3. Tap **Export logs** (under **Graphics > Advanced**) and choose:
   - **Save to Downloads (ZeldaWWHD)** — saves a clean `.zip` directly to `Downloads/ZeldaWWHD/`,
   - **Choose folder / file…** — pick any destination via Android's document picker, or
   - **Share** — send directly to another app.

Personal identifiers (Android paths, document URIs, MAC/IP addresses, emails, and save profile names) are scrubbed automatically before export.
