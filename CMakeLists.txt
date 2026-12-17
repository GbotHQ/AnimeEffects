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
# Shared libraries: psd-core, command-core, brush-core and anie-ui.
#
# They live as git submodules under deps/ and are built as part of this tree by
# default. A clone that was not initialized with --recurse-submodules still
# configures: a missing submodule is fetched at its pinned commit with CMake
# FetchContent. (Keep the revisions below in step with the gitlinks in deps/;
# git submodule update --remote does not update the fallback pins.)
#
# -DAE_USE_INSTALLED_DEPS=ON keeps the packager/contributor path: find and use
# the installed CMake packages instead of the deps/ sources. The version floors
# are still enforced there (psd-core 0.2, command-core 0.1, brush-core 0.2,
# anie-ui 0.2.1; the installed anie-ui package must carry its QML module).
# ---------------------------------------------------------------------------
option(AE_USE_INSTALLED_DEPS
    "Use installed psd-core, command-core, brush-core and anie-ui packages instead of the deps/ sources"
    OFF)

if(AE_USE_INSTALLED_DEPS)
  # psd-core: the shared PSD/PSB reader (BSD-2), consumed as an installed CMake
  # package. ZLIB is not an AnimeEffects dependency: psd-core's package config
  # resolves whatever its build needs.
  if(NOT DEFINED PSD_CORE_PREFIX)
    set(PSD_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
        "Install prefix of psd-core (the directory holding lib/cmake/psd-core)")
  endif()
  find_package(psd-core 0.2 CONFIG REQUIRED HINTS "${PSD_CORE_PREFIX}")
  message(STATUS "psd-core: ${psd-core_VERSION} (${PSD_CORE_PREFIX})")

  # command-core: the core command catalogue, chord, binding store and dispatcher
  # (BSD-2). Its QML half is a separate package component and is not requested
  # here, so the Qt Quick stack does not arrive through the library.
  if(NOT DEFINED COMMAND_CORE_PREFIX)
    set(COMMAND_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
        "Install prefix of command-core (the directory holding lib/cmake/command-core)")
  endif()
  find_package(command-core 0.1 CONFIG REQUIRED HINTS "${COMMAND_CORE_PREFIX}")
  message(STATUS "command-core: ${command-core_VERSION} (${COMMAND_CORE_PREFIX})")

  # brush-core: the shared brush core (BSD-2), linking only the C++ standard
  # library. Version floor 0.2 is the brush::Dial API.
  if(NOT DEFINED BRUSH_CORE_PREFIX)
    set(BRUSH_CORE_PREFIX "$ENV{HOME}/.local" CACHE PATH
        "Install prefix of brush-core (the directory holding lib/cmake/brush-core)")
  endif()
  find_package(brush-core 0.2 CONFIG REQUIRED HINTS "${BRUSH_CORE_PREFIX}")
  message(STATUS "brush-core: ${brush-core_VERSION} (${BRUSH_CORE_PREFIX})")

  # anie-ui: the shared UI kit (`Anie.UI`, BSD-2), REQUIRED rather than optional:
  # the Qt Quick dialogs ARE this application's UI and every one imports
  # `Anie.UI`. The kit's version file is SameMinorVersion, so the version floor
  # is 0.2.1 and its QML import tree must be present for qmlcachegen.
  if(NOT DEFINED ANIE_UI_PREFIX)
    set(ANIE_UI_PREFIX "$ENV{HOME}/.local" CACHE PATH
        "Install prefix of anie-ui (the directory holding lib/cmake/anie-ui)")
  endif()
  set(AE_ANIE_UI_HINTS "${ANIE_UI_PREFIX}")
  if(DEFINED ENV{ANIE_UI_DIR} AND NOT "$ENV{ANIE_UI_DIR}" STREQUAL "")
    # A package prefix, the way Mica's discovery documents it; the directory
    # holding anie-uiConfig.cmake works too, so both spellings are offered.
    list(PREPEND AE_ANIE_UI_HINTS
        "$ENV{ANIE_UI_DIR}/lib/cmake/anie-ui" "$ENV{ANIE_UI_DIR}")
  endif()
  set(AE_ANIE_UI_MIN_VERSION 0.2.1)
  find_package(anie-ui ${AE_ANIE_UI_MIN_VERSION} CONFIG QUIET COMPONENTS QML HINTS ${AE_ANIE_UI_HINTS})
  set(AE_ANIE_UI_QML_IMPORT_DIR "")
  set(AE_ANIE_UI_LIB_DIR "")
  if(TARGET anie-ui::qml)
    # The package lives at <prefix>/lib/cmake/anie-ui; the shared module and
    # the QML import tree sit beside it. The application links `anie-ui::qml`,
    # so the binary needs that directory in its RUNPATH, and qmlcachegen/qmllint
    # only need the import tree.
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
        "Reconfigure with the default -DAE_USE_INSTALLED_DEPS=OFF to build the "
        "deps/ submodule sources, or install the kit and configure again:\n"
        "  cmake -S ~/dev/anie-ui -B ~/dev/anie-ui/build -DCMAKE_PREFIX_PATH=~/Qt/6.12.0/gcc_64\n"
        "  cmake --build ~/dev/anie-ui/build\n"
        "  cmake --install ~/dev/anie-ui/build --prefix ~/.local\n"
        "If it is installed elsewhere: -DANIE_UI_PREFIX=<prefix> or ANIE_UI_DIR=<prefix>. "
        "This tree asks for anie-ui ${AE_ANIE_UI_MIN_VERSION}; the kit's version file "
        "only matches the same major.minor, so a kit upgrade means moving "
        "AE_ANIE_UI_MIN_VERSION with it.")
  endif()
else()
  include(FetchContent)

  # Embedded defaults: tests, tools, examples and install rules belong to the
  # standalone dependency projects, not to an AnimeEffects build.
  set(PSD_CORE_BUILD_TESTS OFF)
  set(PSD_CORE_BUILD_TOOLS OFF)
  set(PSD_CORE_BUILD_FUZZERS OFF)
  set(PSD_CORE_WARNINGS_AS_ERRORS OFF)
  set(PSD_CORE_INSTALL OFF)
  # ZIP-compressed PSD channels need zlib. Use the system zlib when present and
  # otherwise let psd-core fetch its pinned zlib, so Windows does not silently
  # lose ZIP support on a stock toolchain.
  set(PSD_CORE_FETCH_ZLIB ON)

  set(COMMAND_CORE_BUILD_TESTS OFF)
  set(COMMAND_CORE_BUILD_EXAMPLES OFF)
  set(COMMAND_CORE_INSTALL OFF)

  set(BRUSH_CORE_BUILD_TESTS OFF)
  set(BRUSH_CORE_BUILD_TOOLS OFF)
  set(BRUSH_CORE_WARNINGS_AS_ERRORS OFF)
  set(BRUSH_CORE_INSTALL OFF)

  set(ANIE_UI_BUILD_TESTS OFF)
  set(ANIE_UI_BUILD_EXAMPLES OFF)
  set(ANIE_UI_INSTALL OFF)

  # FetchContent pins, matching the submodule gitlinks under deps/.
  set(AE_PSD_CORES_REV 89614c4d9a63475e578f9ac8795c664624d8e160)
  set(AE_COMMAND_CORE_REV 62ffaaca636db1a62374b9f74a202fa873d956bf)
  set(AE_BRUSH_CORE_REV efe88fc7e6881133c2aba1b9a6d1cfd552c76b8f)
  set(AE_ANIE_UI_REV 40dd7747862c705e39fc0ae77369d2c5d5f9c2f0)

  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/psd-cores/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/deps/psd-cores"
                     "${CMAKE_BINARY_DIR}/deps/psd-cores")
    message(STATUS "psd-core: bundled source (deps/psd-cores)")
  else()
    FetchContent_Declare(ae_psd_core
      GIT_REPOSITORY https://github.com/GbotHQ/psd-cores.git
      GIT_TAG ${AE_PSD_CORES_REV}
      GIT_PROGRESS TRUE)
    FetchContent_MakeAvailable(ae_psd_core)
    message(STATUS "psd-core: fetched ${AE_PSD_CORES_REV}")
  endif()

  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/command-core/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/deps/command-core"
                     "${CMAKE_BINARY_DIR}/deps/command-core")
    message(STATUS "command-core: bundled source (deps/command-core)")
  else()
    FetchContent_Declare(ae_command_core
      GIT_REPOSITORY https://github.com/GbotHQ/command-core.git
      GIT_TAG ${AE_COMMAND_CORE_REV}
      GIT_PROGRESS TRUE)
    FetchContent_MakeAvailable(ae_command_core)
    message(STATUS "command-core: fetched ${AE_COMMAND_CORE_REV}")
  endif()

  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/brush-core/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/deps/brush-core"
                     "${CMAKE_BINARY_DIR}/deps/brush-core")
    message(STATUS "brush-core: bundled source (deps/brush-core)")
  else()
    FetchContent_Declare(ae_brush_core
      GIT_REPOSITORY https://github.com/GbotHQ/brush-core.git
      GIT_TAG ${AE_BRUSH_CORE_REV}
      GIT_PROGRESS TRUE)
    FetchContent_MakeAvailable(ae_brush_core)
    message(STATUS "brush-core: fetched ${AE_BRUSH_CORE_REV}")
  endif()

  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/anie-ui/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/deps/anie-ui"
                     "${CMAKE_BINARY_DIR}/deps/anie-ui")
    message(STATUS "anie-ui: bundled source (deps/anie-ui)")
  else()
    FetchContent_Declare(ae_anie_ui
      GIT_REPOSITORY https://github.com/GbotHQ/anie-ui.git
      GIT_TAG ${AE_ANIE_UI_REV}
      GIT_PROGRESS TRUE)
    FetchContent_MakeAvailable(ae_anie_ui)
    message(STATUS "anie-ui: fetched ${AE_ANIE_UI_REV}")
  endif()

  # In an embedded build anie-ui writes its generated qmldir under
  # <build>/qml/Anie/UI; the app's qt_add_qml_module needs that import root for
  # qmlcachegen. Build-tree RPATHs for the linked shared libraries are handled
  # by CMake from the targets themselves.
  set(AE_ANIE_UI_QML_IMPORT_DIR "${CMAKE_BINARY_DIR}/qml")
  set(AE_ANIE_UI_LIB_DIR "")

  # The Windows deploy script reads this to copy the non-Qt runtime DLLs that
  # windeployqt cannot discover (anie-ui.dll and anie-ui-qml.dll).
  file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/ae-deps-runtime-$<CONFIG>.txt"
       CONTENT "$<TARGET_FILE:anie-ui>\n$<TARGET_FILE:anie-ui-qml>\n")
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
# The shared libraries under deps/ are added above, before this rule, and keep
# their own upstream string conventions; the vendored pugixml is not a Qt
# consumer, so inheriting it costs nothing.
add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII)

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