# Credits & Acknowledgments / Благодарности

This unified Android port brings together work from several open-source projects, contributors, and fan translation teams:

## Core Projects & Port Authors

- **[ZeldaWWHDRecomp](https://github.com/ZeldaWWHDRecomp/ZeldaWWHDRecomp)** — original static PowerPC-to-native recompiler, Wii U OS/GX2 reimplementation, and 60 fps frame interpolation.
- **[GreenNaugahyde](https://github.com/GreenNaugahyde/ZeldaWWHDRecompAndroid)** — Android base port (v0.9.9c base + v0.9.9f 60 fps interpolation fixes): Vulkan renderer, on-device LLVM recompilation, in-game Paper UI options menu, achievements, progress map, TWWHD Randomizer integration, mod packs, and Wi-Fi GamePad/Screen streaming.
- **[SSunnKing](https://github.com/SSunnKing/ZeldaWWHDRecompAndroid---ENHANCED)** — Enhanced Edition improvements integrated here: 40 fps (120 Hz) pacing with `AChoreographer` display VSync, ADPF/CPU core affinity selection, experimental `GX2DrawDone` modes, bloom intensity slider, and optional quick combat touch moves.
- **[Nycolazs / WindWakerHD-Android-Plus](https://github.com/Nycolazs/WindWakerHD-Android-Plus)** — GPU-generated 60 fps mode, bounded GPU memory improvements, and render-pass optimizations.
- **[Abssenta](https://github.com/Abssenta)** & **Pulpparty** — inverted camera controls and Nintendo Gallery cheat contributions.

## Russian Translation / Русификатор

- **[Zelda64RUS](https://shedevr.org.ru/zelda64rus/translations.html)** ([VK](https://vk.com/zelda64rus), `WW_HD_RUS_v1.03`):
  - **Anton299** (Антон) — текст, шрифты, тестирование
  - **FoX** — шрифты, тестирование
  - **САНЕК** — программное обеспечение, текстуры
  - *(Note: The public source repository contains only the attribution readme; the Russian overlay assets are packaged in official release builds and work automatically on USA/EUR dumps without modifying user game files.)*

## Embedded Third-Party Libraries & Tools

- **[Cemu](https://github.com/cemu-project/Cemu)** (MPL-2.0) — GPU address translation, shader decompiler, PPC patch assembler.
- **[LLVM Project](https://llvm.org/)** (Apache-2.0 with LLVM exceptions) — AArch64 static recompilation toolchain on device.
- **[TWWHD Randomizer](https://github.com/SuperDude88/TWWHD-Randomizer)** 1.2.0 by SuperDude88 & contributors (MIT).
- **[libadrenotools](https://github.com/bylaws/libadrenotools)** (BSD-2-Clause) — custom Adreno Vulkan driver loading.
- **[Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator)** (MIT) & **[volk](https://github.com/zeux/volk)** (MIT).
- **[glslang](https://github.com/KhronosGroup/glslang)** (BSD-3-Clause), **[zstd](https://github.com/facebook/zstd)** (BSD-3-Clause), **[{fmt}](https://github.com/fmtlib/fmt)** (MIT), **[fast_float](https://github.com/fastfloat/fast_float)** (MIT), **[libarchive](https://www.libarchive.org/)** (BSD-2-Clause), **XZ Utils liblzma** (0BSD).
- **[Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/)** — optional GPU frame generation using your own `Lossless.dll`.
