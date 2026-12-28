# PlayStation Portal and PlayStation 5

**LunaONE has a PlayStation Portal edition since V2.1, and no PS5 version.** This page explains what the Portal edition changes and how it installs, then records where PS5 homebrew stands as of December 2026 and what a port would need. LunaONE does not ship or link to exploits.

## PlayStation Portal

**`LunaONE-V2.1-Android-PSPortal.apk`** is the Android app set up for the Portal:
- **landscape only**, for its 8-inch 1920 × 1080 screen;
- **PlayStation button names from the first screen**: ✕ ○ □ △, L1 and R1, in the hints and menus. The built-in controls are a DualSense, and LunaONE treats them as PlayStation controls even if they report no USB vendor;
- **no on-screen controller**, and none of its settings: the built-in controls are the controller. The touch screen still works in the menus;
- **updates from its own file** (`-Android-PSPortal.apk`) through **Settings › About**, so it stays the Portal edition.

Everything else is the regular Android app: the same package (`app.lunacore.android`), signature and settings. The V2.1 video engine measures the hardware decoder and picks a resolution and frame rate it can hold ([docs/ANDROID.md](ANDROID.md#video-engine-and-decoder-recovery-v21)).

**Installing it.** A PlayStation Portal as sold does not install Android apps: Sony's launcher only offers Remote Play and cloud streaming. The APK installs with `adb install` on a Portal that accepts apps, and on any Android 8+ device. On a phone or a tablet, the regular `LunaONE-V2.1-GoogleDevices-Android-GoogleTV.apk` is the better choice: it turns with the screen and has the on-screen controller.

**Where Portal homebrew stands:**
- [qLiteOut](https://onejailbreak.com/blog/ps-portal-jailbreak-scene-advances-with-8-0-0-root-and-steam-streaming/) gives temporary root and wireless ADB. It only works on older firmware, needs an ESP32-C3 board, and its root is lost at reboot.
- In December 2026, a developer [showed Steam Link and Moonlight](https://videocardz.com/newz/playstation-portal-reportedly-runs-steam-link-on-latest-jailbroken-firmware) running on firmware 8.0.0. The code is not released, and those claims have not been checked by anyone else.

**Not checked yet**, because no Portal has run this edition:
- whether Sony's launcher lets another app take the screen;
- whether the built-in controls reach apps as a gamepad;
- the Portal's MediaCodec decoder;
- the 1080p 60 Hz screen.

The Portal mode itself (landscape, PlayStation names, no on-screen controller) is the same code as on the other Android devices; only the manifest flag `app.lunacore.edition = psportal` turns it on.

## PlayStation 5

**No PS5 version.** LunaONE is only published for devices it has run on, and there is no PS5 to test it on. A contributor with a jailbroken PS5 could start from the notes below.

**Where homebrew stands:**
- Homebrew runs only on a console whose firmware has a public exploit. In December 2026 the highest fully jailbroken firmware was 13.60, through the Relapse chain ([status report](https://github.com/SocialMDev/ps5-14.10-research/blob/master/PS5-FW-14.10-Jailbreak-Status-Report.md), [news](https://www.playstationinfo.de/en/2026/12/10/ps5-jailbreak-sonys-latest-security-update-of-all-things-reportedly-already-overcome/)). Newer firmware has no public jailbreak.
- Homebrew are ELF payloads, sent to an ELF loader ([ps5-payload-elfldr](https://github.com/john-tornblom/ps5-payload-elfldr)) and built with the [ps5-payload-dev SDK](https://github.com/ps5-payload-dev/sdk): clang and lld, with a FreeBSD-based userland and stubs for Sony's system libraries.
- [PacBrew](https://github.com/ps5-payload-dev/pacbrew-repo) builds static PS5 ports of SDL2, FFmpeg, curl, Mbed TLS, Opus and FreeType for that SDK. Its SDL2 port draws through Sony's video output library and reads the DualSense through its pad library.
- Streaming clients already run: [ProsperoLight](https://github.com/jmarcelocjr/ProsperoLight), a Moonlight client, decodes H.264 and HEVC in hardware through Sony's VideoDec2 library.

**What in LunaONE would carry over:**
- **The core already builds for FreeBSD** (amd64 and aarch64): the Luna client, the sign-in, the HTTP client, WebRTC (libpeer), Mbed TLS, Opus and the library scene. The PS5's system is FreeBSD-based, so this is the starting point.
- **The KNULLI host** (`app/knulli/`) is the closest template. It is one SDL2 program that draws the library on the GPU (or in software), plays the game through a static software FFmpeg, and takes controller input from SDL. It needs no window system.
- **Sign-in with a QR code** on a phone, as on KNULLI, avoids needing a browser on the console.

**What would still have to be written:**
1. **A CMake toolchain** for the ps5-payload-dev SDK (`PS5_PAYLOAD_SDK`), linked against PacBrew's SDL2, FFmpeg, curl, Mbed TLS and Opus.
2. **Video:** a first version would decode in software with FFmpeg, as on KNULLI; one stream of H.264 at 1080p is light for the PS5's eight Zen 2 cores. VideoDec2, as ProsperoLight uses it, would come next.
3. **Sound and the DualSense** through PacBrew's SDL2, mapped to LunaONE's gamepad state as on KNULLI.
4. **Storage** for the sign-in and settings in the payload's data folder, kept private, as on the other platforms.
5. **Packaging** as a homebrew folder (`eboot.elf` and `sce_sys/icon0.png`) for the usual homebrew launchers.
6. **Testing** on a real console.

None of this is started in the code yet, on purpose. A PS5 target would be added as `LUNACORE_BUILD_PS5_APP` beside the KNULLI one, once each step above runs on a console.
