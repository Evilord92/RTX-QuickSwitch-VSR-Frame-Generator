# RTX QuickSwitch — VSR + Frame Generator

Tired of opening NVIDIA settings every time you want to turn RTX Video Super Resolution (VSR) on or off? Click the icon in the Windows system tray to toggle VSR. For smoother motion, you can also enable DLSS frame generation for the active window in compatible browsers, video players and other apps. The interface is available in English and Russian.

## Run the app

Download [RTXQuickSwitch.exe for Windows x64](https://github.com/Evilord92/RTX-QuickSwitch-VSR-Frame-Generator/releases/download/v0.1.0-beta/RTXQuickSwitch.exe) and double-click it. The icon appears in the notification area. The EXE includes the frame-generation worker and runtime. On first use it extracts them to a per-user folder under `%LOCALAPPDATA%\RTXQuickSwitch\Runtime`. Keep the EXE in a permanent location if you enable startup with Windows.

- Left-click the icon to toggle VSR. Right-click for quality, language and startup settings.
- Under **Frame generation**, choose **Enable with VSR**, then select a multiplier or **Target FPS…**. The next left-click switches VSR and frame generation together.
- Frame generation follows the foreground window. The selected output FPS is a target, constrained by source cadence, GPU performance, the display and supported hardware modes.

Tested on Windows 11 x64 with NVIDIA App installed, GeForce RTX 5070 Ti and Brave. VSR control uses the video-settings component installed by NVIDIA App. The frame-generation backend uses NVIDIA DLSS-G. NVIDIA lists single-frame generation (×2) on RTX 40/50 and multi-frame generation (×3/×4 here) on RTX 50. RTX 30 has no DLSS-G support. This project has been tested on RTX 5070 Ti only. [Hardware support](https://www.nvidia.com/en-us/geforce/graphics-cards/compare/).

## Русский

Надоело каждый раз открывать настройки NVIDIA, чтобы включить или выключить RTX Video Super Resolution (VSR)? Теперь достаточно одного клика по иконке в трее Windows. Если хочется более плавного движения, можно дополнительно включить генерацию кадров DLSS для активного окна — в совместимом браузере, видеоплеере или другом приложении.

Скачайте [RTXQuickSwitch.exe для Windows x64](https://github.com/Evilord92/RTX-QuickSwitch-VSR-Frame-Generator/releases/download/v0.1.0-beta/RTXQuickSwitch.exe) и запустите его. Программа появится в трее. Для переключения VSR нужна установленная NVIDIA App и совместимый драйвер.

Левый клик включает и выключает VSR. Правый клик открывает настройки. Чтобы одновременно включать генерацию, выберите **Генерация кадров → Включать вместе с VSR**, затем множитель или **Целевой FPS…**. Язык меняется через **Язык → Русский / English**. Настройки сохраняются после перезапуска. Компоненты генерации распаковываются автоматически в профиль пользователя.

## Build from source

Use Windows x64 with Visual Studio C++ Build Tools (MSVC x64 desktop tools), a recent Windows SDK including C++/WinRT and FXC, and the Windows .NET Framework 4.x compiler. From PowerShell in the source directory, run:

```powershell
.\build.ps1
```

The build downloads pinned files from the official NVIDIA DLSS SDK v310.9.16 and verifies their SHA-256 hashes against `sdk-lock.json`. A populated SDK cache supports offline builds. The single-file tray build is written to `dist\RTXQuickSwitch.exe`. The optional command-line utility is built in `build\vsr.exe`.

## Licenses

The original application code is available under the [MIT License](LICENSE). VSR switching is based on [VsrSwitcher](https://github.com/Alex-D-Green/VsrSwitcher), with its [MIT notice](licenses/VsrSwitcher-MIT.txt). The NVIDIA SDK and runtime are proprietary components governed by the [NVIDIA RTX SDK license](licenses/NVIDIA-RTX-SDK.txt), including its license grants, restrictions and intellectual property protections. These terms apply to NVIDIA components supplied with the application. The source repository includes the dependency lock and build instructions. The EXE includes the license texts under **Licenses / Лицензии**.
