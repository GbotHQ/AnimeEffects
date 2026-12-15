# Windows Explorer thumbnails for .anie projects

This directory contains the `.anie` shell thumbnail provider and its legacy
project compositor. It is built and shipped with AnimeEffects: the application
installer places `AnieThumbnail.dll` beside `AnimeEffects.exe` and registers it
with the shell, and unregisters it on uninstall. There is no separate app or
installer.

## How a thumbnail is shown

New projects (format 0.30 and later) carry a `THMB` block near the start of the
file, before the resource tree. It contains a standard PNG of the first frame of
the project's frame range (at most 256 px on the long edge), so any image reader
can extract it from the `.anie` stream without understanding the project:

```
"THMB"              4 bytes
payloadLength       uint32 little-endian (12 + PNG size)
format              uint32 little-endian (0 = none, 1 = PNG)
width, height       uint32 little-endian (0 when format is 0)
image               PNG bytes when format is 1
```

`AnieThumbnailProvider.cpp` reads only the header, `GLBL`, the optional `AUDI`
block and the `THMB` block, decodes the PNG with Windows Imaging Component
(WIC), scales it to the request size and hands premultiplied BGRA to Explorer.

Projects written before format 0.30 have no `THMB` block. For those, and for a
0.30 file whose PNG cannot be decoded, the provider falls back to
`anie_format.cpp`: the dependency-free CPU compositor that reads the embedded
PSD/ORA artwork, object tree and first-frame transforms and composites the
thumbnail itself. That path has no Qt, OpenGL or AnimeEffects install
requirement.

`anie_thumbnail.cpp` is the portable `THMB` block reader (also compiled into
the application's tests), while `anie_thumbnail_wic.cpp` is the Windows decoder.
`anie_thumb_cli.cpp` is a developer-only command-line renderer for checking
both paths.

## Building and registering

On Windows the normal AnimeEffects build builds `AnieThumbnail` alongside the
application. To build just the provider:

```bat
cmake -S src/thumbnail -B build-thumbnail -G "Visual Studio 17 2022" -A x64
cmake --build build-thumbnail --config Release
```

The DLL registers itself with `regsvr32 /s AnieThumbnail.dll` (system) or
`regsvr32 /s /n /i:user AnieThumbnail.dll` (current user). The `/n` is required:
without it `regsvr32 /i` also calls `DllRegisterServer`, which would fail for a
non-admin user or write HKLM for an elevated one. The AnimeEffects installer
performs the matching registration and unregistration.
