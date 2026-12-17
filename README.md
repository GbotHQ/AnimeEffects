English · [日本語](./README-ja.md) · [简体中文](./README-zh.md) · [正體中文](./README-zh-t.md) · [Español](./README-es.md)

# AnimeEffects

## Download

|                                                                                                                                                               Stable (v1.7.1)                                                                                                                                                               |                                                                                                                                                                                     Nightly                                                                                                                                                                                      |                                          Source code                                           |
| :---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: | :------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: | :--------------------------------------------------------------------------------------------: |
| [Windows](https://github.com/AnimeEffectsDevs/AnimeEffects/releases/download/v1.7.1/AnimeEffects-Windows.zip) - [MacOS](https://github.com/AnimeEffectsDevs/AnimeEffects/releases/download/v1.7.1/AnimeEffects-MacOS.zip) - [Linux](https://github.com/AnimeEffectsDevs/AnimeEffects/releases/download/v1.7.1/AnimeEffects-Linux.zip) | [Windows](https://nightly.link/AnimeEffectsDevs/AnimeEffects/workflows/build-windows.yaml/master/AnimeEffects-Windows-x64.zip) - [MacOS](https://nightly.link/AnimeEffectsDevs/AnimeEffects/workflows/build_mac_intel.yaml/master/AnimeEffects-MacOS.zip) - [Linux](https://nightly.link/AnimeEffectsDevs/AnimeEffects/workflows/build_linux.yaml/master/AnimeEffects-Linux.zip) | [Download ZIP](https://github.com/AnimeEffectsDevs/AnimeEffects/archive/refs/heads/master.zip) |

## Description

A 2D animation tool which doesn't require a carefully thought-out plan, it simplifies animation by providing various functions based on the deformation of polygon meshes.<br>
Originally developed by hidefuku, it is now being developed and maintained by its community.

- Official Website:<br>
  - <https://animeeffectsdevs.github.io/>
- Official socials:<br>

  - Discord: <a href='https://discord.gg/sKp8Srm'>AnimeEffects</a> (courtesy of [José Moreno](https://github.com/Jose-Moreno))<br>
  - X (Twitter): <a href='https://x.com/anime_effects'>@anime_effects</a> (courtesy of [p_yukusai](https://github.com/p-yukusai))<br>
  - Reddit: <a href='https://www.reddit.com/r/AnimeEffects/'>r/AnimeEffects</a> (courtesy of [visterical](https://www.tumblr.com/visterical))<br>

- You can support us through:<br><br>
  [![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/V7V04YLC3) &nbsp;&nbsp;
  <a href="https://yukusai.itch.io/animeeffects" target="_blank"> <img src="https://static.itch.io/images/badge-color.svg" alt="itch.io" style="width:100px" /> </a>

Note: For the present there may be incompatible changes made, these will be made known in the release affected should they occur.<br>
**_If you have any issues or wish to suggest new features, feel free to reach out to us on our socials!_**

## Releases

AnimeEffects will notify you of available stable releases as soon as they come out.

- Our stable builds are available [here](https://github.com/AnimeEffectsDevs/AnimeEffects/releases).<br>
- Our unstable builds are available [here](https://github.com/p-yukusai/AnimeEffects/releases).<br>
- Our nightly builds are available [here](https://github.com/AnimeEffectsDevs/AnimeEffects/actions).

## Requirements

- Windows/Linux/Mac
  - See compatible versions below
- Processor: 64-bit CPU
- RAM: 4 GB
- Graphics card: GPU/iGPU with support for OpenGL 4.0 or higher
- [FFmpeg](https://ffmpeg.org/download.html) (Necessary for video exporting. You can place it on your path or copy it to the "/tools" folder - create this folder alongside the executable if it doesn't exist)

## OS Targets

#### This are the OS versions we are compiling, testing and releasing the software in. It probably works in older versions but no support will be provided.

- Windows 11 or newer
- Ubuntu LTS or comparable distro
- MacOS 15 or newer (Intel is supported but we test on ARM chips)

## Development requirements

- Qt 6.12.0 or later (including the CanvasPainter module)
- Vulkan Headers
- CMake 3.21 or later
- MSVC/GCC/CLang (64-bit)
- Qt's `LinguistTools` CMake component (bundled with `aqtinstall`; install your distro's Qt `-dev` package when using a system Qt)

The shared libraries (`psd-core`, `command-core`, `brush-core`, `anie-ui`) are git submodules under `deps/` and are built with AnimeEffects by the top-level CMake. Initialize them with `git clone --recurse-submodules` (or `git submodule update --init --recursive` in an existing clone); a plain clone that skips submodules still configures, because CMake FetchContent fetches the pinned dependency commit when `deps/<name>/CMakeLists.txt` is missing. Catch2 v3 is found from the system when installed and otherwise fetched automatically for the test targets. Packagers who prefer preinstalled packages can pass `-DAE_USE_INSTALLED_DEPS=ON` with the version floors `psd-core` >= 0.2, `command-core` >= 0.1, `brush-core` >= 0.2 and `anie-ui` >= 0.2.1.

## Linux (Debian)

### Compilation and AppImage creation

- Most of these dependencies are unnecessary as they come with your distro so check against your own packages:

```
sudo apt update && sudo apt upgrade -y
sudo apt install -y software-properties-common g++ make cmake ninja-build wget rsync build-essential libglib2.0-0
sudo apt install -y libgl1-mesa-dev file libvulkan-dev openssl python3 python3-pip libxcb-cursor0 libxrandr2 wget
pip install -U pip
pip install aqtinstall
aqt install-qt linux desktop 6.12.0 linux_gcc_64 -m qtcanvaspainter qtimageformats qtmultimedia qt5compat

> If you use a distro system Qt instead of `aqtinstall`, also install
> `qt6-tools-dev` (provides the `LinguistTools` CMake component).

git clone --recurse-submodules https://github.com/AnimeEffectsDevs/AnimeEffects
cd AnimeEffects
cmake -S . -B build -G "Ninja Multi-Config"
cmake --build build --config Release
cd build/src/gui/Release
mkdir -p appdir
cp AnimeEffects appdir
cp -R ../../../../dist appdir/dist
cp ../../../../dist/AnimeEffects.png appdir
find appdir/
export APPIMAGE_EXTRACT_AND_RUN=1
wget -c -nv "https://github.com/p-yukusai/linuxdeployqt/releases/download/continuous/linuxdeployqt-continuous-x86_64.AppImage"
chmod a+x linuxdeployqt-continuous-x86_64.AppImage
./linuxdeployqt-continuous-x86_64.AppImage appdir/dist/AnimeEffects.desktop -extra-plugins=imageformats,multimedia,core5compat -appimage -verbose=2
chmod a+x AnimeEffects-x86_64.AppImage
```

## Windows

### Requirements

- Visual Studio 2022 (MSVC x64), CMake, Ninja, and Python 3 (for the i18n test checks)
- Qt 6.12.0 for `msvc2022_64` with the `qtcanvaspainter`, `qtimageformats`, `qtmultimedia` and `qt5compat` modules. With `aqtinstall`:
  `aqt install-qt windows desktop 6.12.0 win64_msvc2022_64 -m qtcanvaspainter qtimageformats qtmultimedia qt5compat`
- A shared Windows FFmpeg SDK with `lib/pkgconfig` (for example a BtbN GPL shared build; the H.264/H.265 export presets need the GPL encoders)
- `pkg-config`/`pkgconf` on `PATH`
- Git and network access for the first configure if the `deps/` submodules were not initialized (CMake fetches the pinned commits, plus Catch2 v3 if the system has none)

### Build and deploy

Run from a Visual Studio 2022 Developer PowerShell (or any shell where `cl.exe`, `cmake` and `ninja` resolve):

```powershell
git clone --recurse-submodules https://github.com/AnimeEffectsDevs/AnimeEffects
cd AnimeEffects
.\scripts\build-windows-msvc.ps1 `
    -QtDir C:\Qt\6.12.0\msvc2022_64 `
    -FfmpegDir C:\ffmpeg-sdk\ffmpeg-n9.0-latest-win64-gpl-shared-9.0 `
    -PkgConfig C:\tools\pkgconf\pkgconf.exe
```

The script configures AnimeEffects with `Ninja Multi-Config`, which builds the `deps/` shared libraries as part of the tree (or fetches them if the submodules are absent), builds the app, `AnieThumbnail.dll` and the tests, runs the unit and Windows thumbnail-provider gates, and assembles `build-win\Release\AnimeEffects-Windows-x64` with `windeployqt`, the `anie-ui` DLLs and the FFmpeg runtime DLLs. Pass `-SkipTests` to skip the ctest gates or `-SkipPackage` to stop after the build.

The manual equivalent, with the dependencies built from `deps/`, is:

```powershell
$env:PKG_CONFIG_PATH = "C:\ffmpeg-sdk\ffmpeg-n9.0-latest-win64-gpl-shared-9.0\lib\pkgconfig"
cmake -S . -B build-win -G "Ninja Multi-Config" `
    -DCMAKE_PREFIX_PATH="C:\Qt\6.12.0\msvc2022_64" `
    -DPKG_CONFIG_EXECUTABLE=C:\tools\pkgconf\pkgconf.exe `
    -DAE_ALLOW_FREE_CODECS_ONLY=ON
cmake --build build-win --config Release
ctest --test-dir build-win -C Release --output-on-failure -L unit
ctest --test-dir build-win -C Release --output-on-failure -R "^thumbnail_provider$"
```

`AE_ALLOW_FREE_CODECS_ONLY=ON` only relaxes the configure guard; when `PKG_CONFIG_PATH` points at a GPL FFmpeg SDK the linked codecs are still the SDK's. Both the Qt deployment and the application's own runtime DLLs (`anie-ui.dll`, `anie-ui-qml.dll` and `avcodec`/`avformat`/`avutil`/`swresample`/`swscale`) must be in the deployed folder; `scripts\build-windows-msvc.ps1` copies them.

### Installer

The Inno Setup script is `scripts\AEWinInstaller.iss`. It expects the deployed folder as `scripts\AnimeEffects-Win`:

```powershell
Copy-Item build-win\Release\AnimeEffects-Windows-x64 scripts\AnimeEffects-Win -Recurse
& "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" scripts\AEWinInstaller.iss
```

The installer registers `AnieThumbnail.dll` with Explorer on install and removes it on uninstall, per-user or all-users matching the install mode. For a portable copy, run `regsvr32 /s /n /i:user AnieThumbnail.dll` (or `regsvr32 /s AnieThumbnail.dll` as administrator) to get `.anie` thumbnails in Explorer without installing.

## MacOS

### Compilation and .app creation

- These steps assume xcode, brew, wget, python 3 and pip are installed on your system

```bash
brew install cmake ninja vulkan-headers
pip install -U pip
pip install aqtinstall
aqt install-qt mac desktop 6.12.0 clang_64 -m qtcanvaspainter qtimageformats qtmultimedia qt5compat
git clone --recurse-submodules https://github.com/AnimeEffectsDevs/AnimeEffects
cd AnimeEffects
cmake -S . -B build -G "Ninja Multi-Config"
cmake --build build --config Release
cd build/src/gui/Release
mkdir -p appdir/usr/lib
cp -R AnimeEffects.app appdir/AnimeEffects.app
cp -R ../../../../dist appdir/dist
find appdir/
cd appdir
macdeployqt AnimeEffects.app
# Fix script not necessary for ARM builds
wget https://raw.githubusercontent.com/OpenZWave/ozw-admin/master/scripts/macdeployqtfix.py && chmod a+x macdeployqtfix.py
./macdeployqtfix.py AnimeEffects.app /usr/local/Cellar/qt/*/
```
