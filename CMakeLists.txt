cmake_minimum_required(VERSION 3.16)
project(AnimeEffects VERSION 1.7.1 LANGUAGES C CXX)

# Reuse object results across this checkout's build trees and the other projects
# on the machine. ccache is optional: a checkout without it still builds
# normally, so the launcher is never a hard requirement.
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

# Linking, not compiling, is what an incremental Debug build spends its time on:
# 136 test binaries and the app link the whole static library set, and GNU ld
# takes ~3-4 s per test. MEASURED 2026-12-07 on this machine, relinking all 136
# test executables from unchanged objects: **135 s with GNU ld, 22 s with mold**;
# a single heavy test link is 3.47 s -> 0.43 s (filter_card_geometry) and
# 2.78 s -> 0.28 s (psd_relink_safety). mold is optional like ccache: a checkout
# without it links with the compiler default.
if(NOT MSVC)
    find_program(MOLD_PROGRAM mold)
    if(MOLD_PROGRAM)
        set(CMAKE_LINKER_TYPE MOLD)
    endif()
endif()

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# AddressSanitizer (with LeakSanitizer) opt-in: pretty bad perf hit.
# The known process-lifetime caches (fontconfig/Pango/GTK3 via the Qt
# gtk3 platform theme) are suppressed in-code via __lsan_default_suppressions()
# (see src/gui/LeakSuppressions.cpp), so no env vars or run scripts are
# needed — configure with -DAE_ENABLE_ASAN=ON and run the binary directly.
option(AE_ENABLE_ASAN "Build with AddressSanitizer and LeakSanitizer" OFF)
if(AE_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()

# Rule: a QString never appears implicitly from a const char*. Both defines
# delete QString's const char* constructor, its comparisons and its
# operator+(const char*), so `append('\n')`, `split(' ')` or `name != "0"`
# stop compiling instead of silently decoding the bytes as UTF-8 at run time:
# a literal has to say what it is (QStringLiteral for a new string,
# QLatin1String/QLatin1StringView for a comparison against an existing one,
# QLatin1Char for a single character, tr() for user-visible copy). This is a
# machine rule (AGENTS.md, "C++ string rule") and Mica carries it the same way;
# directory scope covers the app, every static library and every test target.
# The vendored pugixml is not a Qt consumer, so inheriting it costs nothing.
add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII)

include(GNUInstallDirs)
# You need to add the Qt directory to your path, otherwise you'll have a very bad time
# On MacOS Tahoe please remove AGL from the framework list when linking
# QuickControls2 is here for the migrated Qt Quick dialogs: their controls are
# QtQuick.Controls types with the design's own background/contentItem delegates.
# The Basic style is selected in Main.cpp (the default on Linux is Fusion, and
# Basic is the documented base for a customised look).
# THE Qt FLOOR IS 6.12. Canvas Painter is not an option any more: its QRhiWidget host is what the
# timeline and the graph panel paint through, and the module ships in 6.12 (on 6.11.2 that host
# crashed in its first flush - AGENTS.md, "Canvas Painter on this machine"). A tree configured
# against an older Qt fails HERE, by name, instead of building a second renderer nobody ships.
find_package(Qt6 6.12 REQUIRED COMPONENTS Core5Compat Core Gui OpenGL OpenGLWidgets Svg Xml Concurrent Widgets Multimedia Quick Qml QuickWidgets QuickControls2 LinguistTools Test CanvasPainter)
# Qt's i18n CMake support: declares the translated languages lupdate/lrelease
# operate on, and enables the qt_add_translations/update_translations targets.
# The translation sources live in assets/locale/translation_<locale>.ts.
qt_standard_project_setup(I18N_TRANSLATED_LANGUAGES es ja ko ru zh)

# The Exports dock reveals a written file in the desktop's file manager through
# org.freedesktop.FileManager1, a D-Bus service (gui::FileManagerReveal). QtDBus is
# OPTIONAL for the same reason X11 is (src/gui/CMakeLists.txt): Qt's Windows builds do
# not ship it, and a platform without it has no FileManager1 to ask either, so the
# class goes straight to its folder fallback (AE_HAVE_DBUS=0). AE_DBUS_LIBRARIES is
# empty in that case, so a target writes
# `target_link_libraries(... ${AE_DBUS_LIBRARIES})` and needs no condition of its own.
set(AE_HAVE_DBUS 0)
set(AE_DBUS_LIBRARIES "")
find_package(Qt6 QUIET COMPONENTS DBus)
if(Qt6DBus_FOUND)
    set(AE_HAVE_DBUS 1)
    set(AE_DBUS_LIBRARIES Qt6::DBus)
endif()

# ---------------------------------------------------------------------------
# psd-core: the shared PSD/PSB reader (BSD-2), consumed as an INSTALLED CMake
# package - never vendored into this repository, and never a second parser.
#
# The library is developed in ~/dev/psd-cores; every consumer pins a release and
# owns its own adapter (src/img/PsdImport.h is AnimeEffects': it maps psd-core's
# neutral model onto the flat record list this importer's object-tree walk is
# built on). Install it with
#     cmake -S ~/dev/psd-cores -B <build> -DCMAKE_INSTALL_PREFIX=<prefix> && \
#     cmake --build <build> && cmake --install <build>
# and point either CMAKE_PREFIX_PATH at <prefix> or the cache variable below.
#
# ZLIB is NOT an AnimeEffects dependency. A psd-core built with ZIP support
# records that in its own package config and resolves zlib itself (zlib is only
# needed to inflate a ZIP-compressed channel); a psd-core built with
# -DPSD_CORE_ENABLE_ZIP=OFF has no third-party dependency at all. Nothing here
# names zlib, and adding a find_package(ZLIB) here would make it ours.
#
# Version floor 0.2: PsdDocument uses Mask's accessors, compositeChannelIds and
# Header::colorChannels(), all added in 0.2.0.
if(NOT DEFINED PSD_CORE_PREFIX)
  set(PSD_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
      "Install prefix of psd-core (the directory holding lib/cmake/psd-core)")
endif()
find_package(psd-core 0.2 CONFIG REQUIRED HINTS "${PSD_CORE_PREFIX}")
message(STATUS "psd-core: ${psd-core_VERSION} (${PSD_CORE_PREFIX})")

# ---------------------------------------------------------------------------
# command-core: the shared command catalogue, chord, binding store and dispatcher
# (BSD-2), consumed as an INSTALLED CMake package - never vendored, and never a
# second copy of the key table's rules.
#
# The library is developed in ~/dev/command-core; its -core target links Qt Core and
# Gui only, which is what a widgets application consumes. Its QML half is a SEPARATE
# package component: `find_package(command-core)` here must NOT ask for it, or the
# Qt Quick stack would arrive through the library instead of through this
# application's own Qt Quick dialogs. Install it with
#     cmake -S ~/dev/command-core -B <build> -DCMAKE_PREFIX_PATH=~/Qt/6.12.0/gcc_64
#     cmake --build <build> && cmake --install <build> --prefix ~/.local
# and point either CMAKE_PREFIX_PATH at the prefix or the cache variable below.
if(NOT DEFINED COMMAND_CORE_PREFIX)
  set(COMMAND_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
      "Install prefix of command-core (the directory holding lib/cmake/command-core)")
endif()
find_package(command-core 0.1 CONFIG REQUIRED HINTS "${COMMAND_CORE_PREFIX}")
message(STATUS "command-core: ${command-core_VERSION} (${COMMAND_CORE_PREFIX})")

# ---------------------------------------------------------------------------
# brush-core: the shared brush core (BSD-2) - the stroke stabiliser, the dial and
# the preview geometry, each with its own tests - consumed as an INSTALLED CMake
# package, never vendored.
#
# THE DIAL IS THE LAW, NOT THIS TREE'S. The Alt+right size/hardness drag was
# copied into Mica, Sunder and this application and drifted twice; brush-core
# owns it now (`brush/dial.h`: the rules, the numbers, the per-movement axis, the
# travel clamps and the unit rule, pinned by `tests/tst_dial.cpp`), and
# ctrl::BrushDrag is an adapter that maps THIS tree's unit - a radius in content
# pixels - and its range onto the dial's (see the block comment on that struct).
#
# The library links nothing but the C++ standard library, which is what lets the
# plain-C++ harness and Sunder's headless tests use it; nothing else arrives here
# with it.
#
# Install it with
#     cmake -S ~/dev/brush-core -B <build>
#     cmake --build <build> && cmake --install <build> --prefix ~/.local
# and point either CMAKE_PREFIX_PATH at the prefix or the cache variable below.
#
# Version floor 0.2: brush::Dial (with its Units and the per-movement Step)
# arrived in 0.2.0. An older install refuses the version here rather than failing
# in the adapter.
if(NOT DEFINED BRUSH_CORE_PREFIX)
  set(BRUSH_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
      "Install prefix of brush-core (the directory holding lib/cmake/brush-core)")
endif()
find_package(brush-core 0.2 CONFIG REQUIRED HINTS "${BRUSH_CORE_PREFIX}")
message(STATUS "brush-core: ${brush-core_VERSION} (${BRUSH_CORE_PREFIX})")

# ---------------------------------------------------------------------------
# anie-ui: the shared UI kit (`Anie.UI`, BSD-2) - one behaviour implementation per
# control, one API, one accessibility story, with the token interface the app
# supplies (qml/AeTokens.qml). The numeric field is its `NumberField`; Mica and
# Sunder draw with the same control.
#
# REQUIRED, not optional - and this is the corrected rule (Mica measured it on
# 2026-12-08, commit 8eb4630): the shell's Qt Quick dialogs ARE this
# application's UI, and every one of them imports `Anie.UI` for its numeric
# fields and row labels, so a checkout without the installed kit builds and
# cannot start. A soft dependency looked convenient and was worse than useless:
# the kit's minor version moved, the app still asked for the old one,
# find_package failed into the "optional" branch, the QML test entries were
# switched to DISABLED, and the suite kept reporting success with that quarter of
# the UI untested. A dependency the app cannot run without fails at configure
# time and names the install command.
#
# The kit's version file is COMPATIBILITY SameMinorVersion, so a minor bump of the
# kit is a breaking change on purpose: ask for the version whose API this tree
# uses and move this line when adopting. Nothing here is kept off the kit to make
# a kit-less build possible - see qml/AeTokens.qml and the wrappers for what the
# app supplies.
#
# The library is developed in ~/dev/anie-ui; install it with
#     cmake -S ~/dev/anie-ui -B <build> -DCMAKE_PREFIX_PATH=~/Qt/6.12.0/gcc_64
#     cmake --build <build> && cmake --install <build> --prefix ~/.local
# and point either CMAKE_PREFIX_PATH at the prefix, ANIE_UI_DIR at it, or the
# cache variable below.
#
# Version floor 0.2.1: 0.2 added `wheelScope` (this app's wheel rule: the field
# steps the value only while its editor is open, so a long form still scrolls
# from over its fields), `description` (the accessibility route for the hover
# help every row publishes) and the Escape ShortcutOverride that keeps a
# dialog's Escape shortcut from closing the window mid-edit. 0.2.1 accumulates a
# high-resolution wheel (a touchpad's 15/30-unit events) into whole notches,
# which is this app's shipped rule - a precision-0 field was unreachable on such
# a device without it. An older kit refuses the version rather than failing in
# QML at run time.
if(NOT DEFINED ANIE_UI_PREFIX)
  set(ANIE_UI_PREFIX "$ENV{HOME}/.local" CACHE PATH
      "Install prefix of anie-ui (the directory holding lib/cmake/anie-ui)")
endif()
set(AE_ANIE_UI_HINTS "${ANIE_UI_PREFIX}")
if(DEFINED ENV{ANIE_UI_DIR} AND NOT "$ENV{ANIE_UI_DIR}" STREQUAL "")
  # A package prefix, the way Mica's discovery documents it; the directory holding
  # anie-uiConfig.cmake works too, so both spellings are offered.
  list(PREPEND AE_ANIE_UI_HINTS
      "$ENV{ANIE_UI_DIR}/lib/cmake/anie-ui" "$ENV{ANIE_UI_DIR}")
endif()
set(AE_ANIE_UI_MIN_VERSION 0.2.1)
find_package(anie-ui ${AE_ANIE_UI_MIN_VERSION} CONFIG QUIET COMPONENTS QML HINTS ${AE_ANIE_UI_HINTS})
set(AE_ANIE_UI_QML_IMPORT_DIR "")
set(AE_ANIE_UI_LIB_DIR "")
if(TARGET anie-ui::qml)
  # The package lives at <prefix>/lib/cmake/anie-ui; the shared module and the QML
  # import tree sit beside it. The application links `anie-ui::qml` (its generated
  # registration registers `Anie.UI` in the process, like command-core), so the
  # binary needs that directory in its RUNPATH, and qmlcachegen/qmllint only need
  # the import tree.
  get_filename_component(AE_ANIE_UI_ROOT "${anie-ui_DIR}/../../.." ABSOLUTE)
  foreach(_libdir IN ITEMS lib lib64 lib/x86_64-linux-gnu lib/aarch64-linux-gnu)
    if(NOT AE_ANIE_UI_LIB_DIR AND EXISTS "${AE_ANIE_UI_ROOT}/${_libdir}/libanie-ui-qml.so")
      set(AE_ANIE_UI_LIB_DIR "${AE_ANIE_UI_ROOT}/${_libdir}")
    endif()
    if(NOT AE_ANIE_UI_QML_IMPORT_DIR AND EXISTS "${AE_ANIE_UI_ROOT}/${_libdir}/qml/Anie/UI/qmldir")
      set(AE_ANIE_UI_QML_IMPORT_DIR "${AE_ANIE_UI_ROOT}/${_libdir}/qml")
    endif()
  endforeach()
  if(AE_ANIE_UI_LIB_DIR)
    list(APPEND CMAKE_BUILD_RPATH "${AE_ANIE_UI_LIB_DIR}")
  endif()
  if(NOT AE_ANIE_UI_QML_IMPORT_DIR)
    # Without it qmlcachegen cannot resolve `import Anie.UI`, and the build would
    # fail later with a message that reads like a scene bug. Say the real cause.
    message(FATAL_ERROR
        "anie-ui's QML import directory was not found under the package prefix "
        "(looked for lib/qml/Anie/UI/qmldir and its multiarch spellings), so "
        "qmlcachegen cannot resolve `import Anie.UI` and the dialogs cannot load. "
        "Reinstall the kit:\n"
        "  cmake --install ~/dev/anie-ui/build --prefix ${ANIE_UI_PREFIX}")
  endif()
  message(STATUS "anie-ui: ${anie-ui_VERSION} - NumberField and the token interface (${anie-ui_DIR})")
else()
  message(FATAL_ERROR
      "anie-ui (the `Anie.UI` kit) was not found, and every Qt Quick dialog in "
      "this application imports it: the app would build and not start.\n"
      "Install it, then configure again:\n"
      "  cmake -S ~/dev/anie-ui -B ~/dev/anie-ui/build -DCMAKE_PREFIX_PATH=~/Qt/6.12.0/gcc_64\n"
      "  cmake --build ~/dev/anie-ui/build\n"
      "  cmake --install ~/dev/anie-ui/build --prefix ~/.local\n"
      "If it is installed elsewhere: -DANIE_UI_PREFIX=<prefix> or ANIE_UI_DIR=<prefix>. "
      "This tree asks for anie-ui ${AE_ANIE_UI_MIN_VERSION}; the kit's version file "
      "only matches the same major.minor, so a kit upgrade means moving "
      "AE_ANIE_UI_MIN_VERSION with it.")
endif()

# ---------------------------------------------------------------------------
# Warning policy for first-party code.
#
# This project compiled with no warning flags at all, which is why a test
# section could be defined and never called (`-Wunused-function` is not on by
# default; it needs -Wall) and why the compiler had nothing to say about it.
# The policy is a function each first-party directory calls explicitly rather
# than a global add_compile_options, so that:
#   - the flag set has exactly one definition, and
#   - vendored subprojects (src/deps/pugixml) do not inherit our flags and get
#     linted as if the warnings were ours.
#
# Deliberately NOT -Werror: this codebase is built by several compilers, and
# promoting warnings to errors turns a compiler difference into a broken build.
# The point is to see the warnings, not to be blocked by them.
#
# MSVC is not enabled here. It IS a supported path (the Windows CI uses
# win64_msvc2022_64, whose equivalent level is /W4), but that path cannot be
# verified from this machine, and switching on a warning level blind would put
# unverified noise into CI. Left as a documented gap rather than a guess.
# ---------------------------------------------------------------------------
function(ae_enable_warnings)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(-Wall -Wextra)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Precompiled headers (src/AePch.h carries the measurement).
#
# The TUs of this application cost 8-34 s each to compile in Debug and most of it
# is parsing the Qt headers every project header reaches, so the libraries and the
# executable each precompile one prelude. Per TARGET, not one shared header, because
# the include sets and the definitions differ: the executable's prelude carries the
# Qt Quick headers only it uses, its own AE_HAVE_DBUS/AE_HAVE_XCB values and
# AE_SAMPLE_PSD, and the libraries' preludes carry their own project headers. CMake
# builds one prelude per target per configuration either way, so a per-target list
# costs no more than a shared one and lets each library declare what it actually
# parses.
#
# -DAE_PCH=OFF is the control build and it must keep compiling: the prelude is only
# ever a cache of headers the sources include anyway, and a tree that builds only
# with it has a broken include chain hidden behind a faster build. The same switch
# governs the tests' prelude (tests/AeTestPch.h).
#
# AE_PCH lives here rather than in tests/CMakeLists.txt because the libraries are
# added before that directory is, and a cache option declared after its consumers
# reads as a default that cannot be `-D`-ed.
option(AE_PCH "Precompile one prelude per application target and the tests' prelude" ON)

function(ae_app_pch aTarget)
    if(NOT AE_PCH)
        return()
    endif()
    # The common prelude, then whatever this library's own TUs mostly include. The
    # list is per library because a header here is a header whose change rebuilds the
    # prelude: a library wants its hot, stable headers in it, not the tree's.
    #
    # An entry is written the way the compiler sees it: `core/Project.h` is what the
    # sources `#include`, resolved against src/ (the include root every library adds),
    # and `<QQuickWidget>` stays an angle-bracket include for the compiler to find.
    # CMake would otherwise read a plain relative name against the CALLING directory,
    # which silently names src/core/core/Project.h.
    set(_pch_headers "${CMAKE_SOURCE_DIR}/src/AePch.h")
    foreach(_header IN LISTS ARGN)
        if(_header MATCHES "^<.*>$")
            list(APPEND _pch_headers "${_header}")
        else()
            list(APPEND _pch_headers "${CMAKE_SOURCE_DIR}/src/${_header}")
        endif()
    endforeach()
    target_precompile_headers(${aTarget} PRIVATE ${_pch_headers})
endfunction()

# Windows Explorer thumbnail provider: a plain-C++ COM DLL built from
# src/thumbnail and installed beside AnimeEffects. Declared BEFORE link_libraries
# so it does not inherit Qt::CanvasPainter or any other application dependency.
if(WIN32)
    add_subdirectory(src/thumbnail)
endif()

# Get sources
# ---------------------------------------------------------------------------
# Canvas Painter is required by the find_package above; it is no longer an option.
set(AE_CANVAS_PAINTER 1)
# ...AND ITS HEADERS ARE PART OF A PUBLIC CHAIN. gui/TimeLineEditorWidget.h IS a
# QCanvasPainterWidget, and it is reachable from gui/MainWindow.h (TargetWidget ->
# TimeLineWidget), which tests and several gui units include without wanting to paint. Linking
# the module here keeps them building instead of teaching a dozen targets about the panel's
# base class; the two hosts link it anyway, so nothing new is dragged into the binaries.
link_libraries(Qt6::CanvasPainter)
message(STATUS "Canvas Painter: REQUIRED (Qt ${Qt6Core_VERSION})")

add_subdirectory(src/util)
add_subdirectory(src/thr)
add_subdirectory(src/cmnd)
add_subdirectory(src/gl)
add_subdirectory(src/img)
add_subdirectory(src/core)
add_subdirectory(src/media)
add_subdirectory(src/ctrl)
add_subdirectory(src/gui)
add_subdirectory(src/deps/pugixml)

# ctest is the test runner (TEST-RULES R6). tests/CMakeLists.txt registers every gate
# with its label, timeout and platform; nothing else keeps a list of them. Run:
#     cmake --build build --config Debug
#     ctest --test-dir build -C Debug -j4 --output-on-failure
enable_testing()
add_subdirectory(tests)

if(APPLE)
    set_target_properties( ${PROJECT_NAME}
            PROPERTIES
            MACOSX_BUNDLE_NAME                             ${PROJECT_NAME}
            MACOSX_BUNDLE_VERSION                          ${PROJECT_VERSION}
            MACOSX_BUNDLE_GUI_IDENTIFIER                   org.AnimeEffectsDevs.${PROJECT_NAME}
            MACOSX_BUNDLE_ICON_FILE                        AnimeEffects.icns
            MACOSX_BUNDLE                                  TRUE
            XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY             AnimeEffectsDevs
            XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED          NO
    )
endif ()