# The tests are first-party code, so they use the project warning policy
# (see ae_enable_warnings in the top-level CMakeLists.txt): a test whose
# sections can silently not run is a test that reads as coverage.
ae_enable_warnings()

# Tests that compile gui/AppStyle.cpp (or include PopupWindow.h) call
# DwmSetWindowAttribute directly on Windows. The app target links this privately;
# the test targets compile the same GUI sources without linking the gui library.
if(WIN32)
    link_libraries(dwmapi user32)
endif()

# Catch2 v3 for the QCoreApplication-level gates (the QCoreApplication tier of
# TEST-RULES R10: no window, no GL). `Catch2::Catch2` is the library without
# main: every converted gate supplies its own main so it can create the
# application (and, where needed, a GL context) before Catch runs the cases.
# Catch2 is a build-time test dependency. Use an installed Catch2 v3 when the
# system has one and otherwise fetch the same pinned release the Windows CI
# uses, so a fresh clone configures without a manual Catch2 install.
find_package(Catch2 3 CONFIG QUIET)
if(NOT Catch2_FOUND)
    message(STATUS "Catch2 3 not found; fetching Catch2 v3.8.1 for the test targets")
    include(FetchContent)
    set(CATCH_DEVELOPMENT_BUILD OFF)
    set(CATCH_INSTALL_DOCS OFF)
    set(CATCH_INSTALL_EXTRAS OFF)
    set(CATCH_BUILD_TESTING OFF)
    set(BUILD_TESTING OFF)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.8.1
        GIT_SHALLOW TRUE
        GIT_PROGRESS TRUE)
    FetchContent_MakeAvailable(Catch2)
endif()

# On Windows, shared dependencies built in this tree (anie-ui.dll and
# anie-ui-qml.dll) sit in their own target directories, not beside every test
# executable. Put those directories on PATH for each CTest child; Linux finds
# them through the build-tree RPATH. The installed-deps path already has its
# prefix bin directory on PATH from the build script.
set(AE_TEST_DEPS_ENV_ARGS "")
if(WIN32 AND NOT AE_USE_INSTALLED_DEPS AND TARGET anie-ui AND TARGET anie-ui-qml)
    set(_aeTestPath "$<TARGET_FILE_DIR:anie-ui>;$<TARGET_FILE_DIR:anie-ui-qml>;$ENV{PATH}")
    string(REPLACE ";" "\\;" _aeTestPath "${_aeTestPath}")
    set(AE_TEST_DEPS_ENV_ARGS "PATH=${_aeTestPath}")
endif()

# ---------------------------------------------------------------------------
# How a test binary is declared, and therefore how it is registered
#
# Every binary in this directory is declared with
#
#     ae_test_binary(<class> <name> [FRAMEWORK Catch2|QtTest]
#                    <sources...> [ARGS <test argument>...])
#
# instead of add_executable(<name> <sources...>). The class IS the ctest entry:
# its LABELS, its TIMEOUT, and the platform it runs on. Declaring a binary
# therefore registers it, so there is no second target list to keep in step, no
# custom suite runner and no skip table (TEST-RULES R6), and the completeness
# check at the end of this file fails the CONFIGURE on a target that escaped the
# macro - a test that silently stops running is the failure this file exists to
# end. The class of every binary here was measured, not guessed: AGENTS.md,
# "Verifying", holds the run that decided it (each binary was run offscreen, then
# without any platform plugin, then on a display, then on a software rasteriser).
#
#   unit      needs no QPA platform plugin: 12 construct no application object at all
#             and 16 only a QCoreApplication (which needs none); no window, no GL.
#   headless  constructs a QApplication/QGuiApplication and runs on
#             QT_QPA_PLATFORM=offscreen: widget-free models and QML scenes, and GL
#             paths that make their own context. persist_state is one because it
#             constructs a QApplication and forces the offscreen plugin itself.
#   display   needs a DISPLAY SERVER: a QOpenGLWidget/QRhiWidget has no context on
#             the offscreen plugin. tests/support/headless-x.sh supplies one - sway's
#             headless backend plus Xwayland on it, which has DRI3, so the gate renders
#             on the GPU - and REFUSES a software renderer (R5: 176 ms a frame on
#             llvmpipe against 20 ms on the device, and blind to driver regressions).
#             These entries also carry RESOURCE_LOCK ae_display: one GPU-backed display
#             at a time, so a display gate never shares the device with another one.
#   e2e       display, plus the whole pipeline: encoders, real files, real codecs.
#   gpu       display, and the contract needs the DEVICE for its numbers or its
#             features (the wrapper asserts which device every display gate got, so a
#             `gpu` label now states a contract rather than an aspiration). No target is
#             one today: the pixel gates assert pixels that are identical on both, and
#             AGENTS.md lists them.
#   tool      a HARNESS, not a gate: it needs an argument the runner cannot supply,
#             or it writes artefacts instead of asserting. It is still built (a tool
#             nothing compiles rots) but NOT registered, and the line above its
#             declaration says why. `ctest -N` must never list it.
#
# `bench` / `soak` / `golden` are extra labels for work that stays out of the
# per-integration run (`ctest -LE "bench|soak|golden"`, R7). Nothing needs one yet.
#
# TIMEOUT is 2x the budget TEST-RULES R11 sets for the class: unit 2 s -> 4 s,
# headless and display 10 s -> 20 s, e2e/gpu 60 s -> 120 s. A gate that outgrows
# its class budget is a finding to report, not a reason to raise the number.
#
# The environment is pinned here, not inherited: QT_QPA_PLATFORMTHEME is UNSET for
# every entry (an exported cosmic/qt5ct theme calls back into Qt after teardown and
# killed offscreen tests with exit 134/139 AFTER they printed PASS - measured
# 2026-10-12), and QT_QPA_PLATFORM is set per class, so an inherited
# `wayland;xcb` cannot decide the platform (the wrapper forces xcb again for the
# display classes, because it has to). WORKING_DIRECTORY is the source tree,
# which is where the tests' relative fixture paths (tests/fixtures/...,
# tests/psd_parity/golden) are written against.
# One precompiled header for every test binary (tests/AeTestPch.h has the
# measurement: a test TU costs 23.6 s to compile, 7.0 s with this prelude, and
# this directory has 130+ binaries). `REUSE_FROM` needs the reusing target's
# compile options, compile definitions and compile features to match the PCH
# target's, so the definitions here are the ones every test sets for itself
# (ae_test_binary() cannot add them, the caller does), and the include
# directories are the two every test adds.
#
# -DAE_PCH=OFF is the control build: with the prelude gone, a header that relies
# on it for an include it is missing stops compiling. That is the whole reason
# the option exists - a PCH that hides a broken include chain would make the
# build faster and the code worse. The option itself is declared in the top-level
# CMakeLists.txt, because the application libraries read it before this directory
# is added (they precompile their own preludes, via ae_app_pch()).

if(AE_PCH)
    add_library(ae_test_pch STATIC AeTestPch.cpp)
    target_include_directories(ae_test_pch PRIVATE .. ../src)
    target_compile_definitions(ae_test_pch PRIVATE
        AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
    target_precompile_headers(ae_test_pch PRIVATE AeTestPch.h)
    # The prelude includes src/ headers, so this target needs the same include
    # environment the tests have: the libraries are linked (not used) precisely
    # so their INTERFACE include directories apply.
    # The standard is stated here and on every test binary because a target
    # that only links a non-Qt library (cmnd_gesture links `cmnd`) defaulted to
    # gnu++17 while the rest of the tree compiled as gnu++20: a C++20 PCH cannot
    # be reused by a C++17 TU, and cmake's autogen target is part of the target.
    target_compile_features(ae_test_pch PUBLIC cxx_std_20)
    target_link_libraries(ae_test_pch PRIVATE
        Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL
        Qt6::OpenGLWidgets Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
        cmnd core ctrl gl img thr util pugixml
    )
endif()

function(ae_test_binary aClass)
    # `ARGS` separates the executable from the ctest command line: only a gate
    # that needs an input file has anything after it.
    set(_exe ${ARGN})
    set(_testArgs "")
    list(FIND _exe "ARGS" _argsAt)
    if(NOT _argsAt EQUAL -1)
        math(EXPR _argsFrom "${_argsAt} + 1")
        list(SUBLIST _exe ${_argsFrom} -1 _testArgs)
        list(SUBLIST _exe 0 ${_argsAt} _exe)
    endif()
    # A framework binary reports per CASE, not only per binary. The reporter
    # writes a JUnit file under build/test-results/<name>.xml while the console
    # logger keeps the binary's own output in ctest's log. See tests/README.md.
    set(_framework "")
    list(FIND _exe "FRAMEWORK" _fwAt)
    if(NOT _fwAt EQUAL -1)
        math(EXPR _fwFrom "${_fwAt} + 1")
        list(GET _exe ${_fwFrom} _framework)
        list(REMOVE_AT _exe ${_fwAt} ${_fwFrom})
    endif()
    if(NOT _exe)
        message(FATAL_ERROR "ae_test_binary(${aClass}): no target name")
    endif()
    list(GET _exe 0 _name)
    add_executable(${_exe})
    set_property(GLOBAL APPEND PROPERTY AE_TEST_BINARIES "${_name}:${aClass}")
    if(AE_PCH)
        # No visibility keyword here: `REUSE_FROM <target>` is the form.
        target_compile_features(${_name} PRIVATE cxx_std_20)
        target_precompile_headers(${_name} REUSE_FROM ae_test_pch)
    endif()

    if(aClass STREQUAL "tool")
        return()
    endif()

    # Every gate may use Qt Test (the R10 tier for a gate that needs a
    # QApplication) without repeating the module on its own link line: the
    # conversion is then a single-file change and two agents converting
    # different ranges never touch this file. Harmless for a gate that does not
    # include <QTest>.
    target_link_libraries(${_name} PRIVATE Qt6::Test)

    set(_needsDisplay OFF)
    set(_labels "")
    if(aClass STREQUAL "unit")
        set(_labels unit)
        set(_platform offscreen)
        set(_timeout 4)
    elseif(aClass STREQUAL "headless")
        set(_labels headless)
        set(_platform offscreen)
        set(_timeout 20)
    elseif(aClass STREQUAL "display")
        set(_labels display)
        set(_platform xcb)
        set(_timeout 20)
        set(_needsDisplay ON)
    elseif(aClass STREQUAL "e2e")
        set(_labels "e2e;display")
        set(_platform xcb)
        set(_timeout 120)
        set(_needsDisplay ON)
    elseif(aClass STREQUAL "gpu")
        set(_labels "gpu;display")
        set(_platform xcb)
        set(_timeout 120)
        set(_needsDisplay ON)
    else()
        message(FATAL_ERROR "ae_test_binary(${_name}): unknown class '${aClass}' "
                            "(unit|headless|display|e2e|gpu|tool)")
    endif()

    set(_targetFile "$<TARGET_FILE:${_name}>")
    if(WIN32)
        # Windows uses its own platform plugin and desktop instead of the X11
        # wrapper. Headless widget/Qt Quick gates run on the offscreen plugin
        # with the software scene graph: a `windows` platform window in a
        # non-interactive runner (CI, a scheduled test task) never receives an
        # expose event, so every qWaitForWindowExposed/wait-for-frame gate hangs.
        # The four headless gates that create a real offscreen GL context cannot
        # use the Windows offscreen plugin, which has no WGL implementation.
        set(_windowsHeadlessGl bone_scale_render scene_picker gl_sampler_audit project_thumbnail ffd_space transform_affine)
        if(_needsDisplay OR _name IN_LIST _windowsHeadlessGl)
            set(_platform windows)
            if(_needsDisplay)
                # The display gates compare logical pixels and ship-metric row heights
                # at DPR 1; a 150% desktop scaling changes both the framebuffer size
                # and the platform font size (measured: 18px default font on the
                # laptop against a 14px ruler row). State the test display's scale
                # and font DPI instead of inheriting the reviewer's desktop.
                set(_aeExtraEnv QT_ENABLE_HIGHDPI_SCALING=0 QT_SCALE_FACTOR=1 QT_FONT_DPI=96)
            endif()
        else()
            set(_platform offscreen)
            # The offscreen plugin's basic font database ships no fonts; point it at
            # the Windows font directory so text metrics and glyph painting are real.
            set(_aeWinFontDir "$ENV{SystemRoot}/Fonts")
            if(NOT EXISTS "${_aeWinFontDir}")
                set(_aeWinFontDir "C:/Windows/Fonts")
            endif()
            file(TO_CMAKE_PATH "${_aeWinFontDir}" _aeWinFontDir)
            set(_aeExtraEnv QSG_RHI_BACKEND=software QT_QPA_FONTDIR=${_aeWinFontDir})
        endif()
        set(_cmd ${_targetFile})
    elseif(_needsDisplay)
        # The device probe is a second statement of which device this run got: the gate
        # itself may create no GL context (the Canvas Painter hosts make theirs through
        # Qt's RHI), and a run that cannot state its device is not run at all.
        set(_cmd
            ${AE_HEADLESS_X}
            --device-probe $<TARGET_FILE:device_probe>
            ${_targetFile}
        )
        # A targeted build of one display gate must still produce the probe, or the
        # gate fails on a missing executable instead of on what it asserts.
        add_dependencies(${_name} device_probe)
    else()
        set(_cmd ${_targetFile})
    endif()

    set(_frameworkArgs "")
    if(_framework STREQUAL "Catch2")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test-results")
        list(APPEND _frameworkArgs
             -r console
             -r "junit::out=${CMAKE_BINARY_DIR}/test-results/${_name}.xml")
    elseif(_framework STREQUAL "QtTest")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test-results")
        # Two loggers: "-" is stdout (what ctest shows on failure) and the file
        # is the per-case JUnit report. Measured on Qt 6.12: `-o` may be repeated.
        list(APPEND _frameworkArgs
             -o "-,txt"
             -o "${CMAKE_BINARY_DIR}/test-results/${_name}.xml,junitxml")
    elseif(NOT _framework STREQUAL "")
        message(FATAL_ERROR
            "ae_test_binary(${_name}): unknown framework '${_framework}' (Catch2|QtTest)")
    endif()

    # Each gate owns a HOME and the XDG roots under the build tree. A gate that
    # touches QSettings (ten of them do: geometry, recent files, the tool panel)
    # used to write into the developer's own config and then read whatever a
    # previous run left there, which is how a suite passes alone and fails in a
    # batch. The cache is shared on purpose: it is Qt's font and shader cache,
    # which carries no state between gates, and a private copy cost ~5 s of the
    # suite re-reading system fonts 137 times. Same shape as Sunder's
    # sunder_add_test(), plus this one difference.
    set(_session "${CMAKE_BINARY_DIR}/session/${_name}")
    add_test(NAME ${_name}
             COMMAND ${CMAKE_COMMAND} -E env --unset=QT_QPA_PLATFORMTHEME
                     QT_QPA_PLATFORM=${_platform}
                     ${_aeExtraEnv}
                     HOME=${_session}/home
                     XDG_CONFIG_HOME=${_session}/config
                     XDG_DATA_HOME=${_session}/data
                     XDG_CACHE_HOME=${CMAKE_BINARY_DIR}/session/cache
                     ${AE_TEST_DEPS_ENV_ARGS}
                     ${_cmd} ${_frameworkArgs} ${_testArgs})
    set_tests_properties(${_name} PROPERTIES
        LABELS "${_labels}"
        TIMEOUT ${_timeout}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    )
    if(_needsDisplay)
        # One display gate at a time: each holds a GPU-backed compositor, and two
        # windowed GL tests on one device is the shape that faulted the driver on
        # 2026-12-08 (AGENTS.md, "GPU runs").
        set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK ae_display)
    endif()
endfunction()

# The render platform every display class runs on: a private X11 server that has the GPU
# (sway's headless backend + Xwayland on it, DRI3 present), with the device ASSERTED -
# the server must have DRI3, the probe below must report a hardware renderer, and a gate
# whose own output names llvmpipe/softpipe/swrast/SwiftShader fails instead of passing
# slowly on a CPU rasteriser. TEST-RULES R5; the measurements are in the script's header.
if(NOT WIN32)
    set(AE_HEADLESS_X "${CMAKE_CURRENT_SOURCE_DIR}/support/headless-x.sh")
    if(NOT EXISTS "${AE_HEADLESS_X}")
        message(FATAL_ERROR
            "tests/support/headless-x.sh is missing: it IS the display the display/e2e/gpu "
            "classes run on, so every one of those gates would fail.")
    endif()
endif()

# The device statement for a gate that creates no GL context of its own, and the
# up-front check that this display can render on the GPU at all. A harness, not a gate:
# ctest never runs it alone (class `tool` registers nothing), tests/support/headless-x.sh
# does, and that script owns the rule about which renderers count as software.
ae_test_binary(tool device_probe support/device_probe.cpp)
target_include_directories(device_probe PRIVATE .. ../src)
target_compile_definitions(device_probe PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(device_probe PRIVATE Qt6::Core Qt6::Gui)

# The shared edge-autoscroll rule (ctrl/AutoScroll.h) used by the timeline and
# the graph panel's marquee drags. Pure geometry, no widget and no GL.
ae_test_binary(unit autoscroll FRAMEWORK QtTest autoscroll.cpp)
target_include_directories(autoscroll PRIVATE .. ../src)
target_compile_definitions(autoscroll PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(autoscroll PRIVATE Qt6::Core Qt6::Gui)

# The per-layer mesh content level (img::MeshContentLevel): the mapping and its no-measurement
# fallback, and the creator's content threshold. Pure pixel math, no GL.
ae_test_binary(unit mesh_content_level FRAMEWORK Catch2 mesh_content_level.cpp)
target_include_directories(mesh_content_level PRIVATE .. ../src)
target_compile_definitions(mesh_content_level PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(mesh_content_level PRIVATE Qt6::Core Qt6::Gui img util Catch2::Catch2)

# BoneKey stream compatibility gate: the <= 0.20 derived influence-cache section
# must be discarded byte-exactly, and 0.21 must carry no such section. It grew
# out of the old deserialize use-after-free regression (dangling
# &mBindingCaches.back() captured into a deferred IDSolver lambda); the discard
# path no longer stores those caches. See bonekey_regression.cpp.
ae_test_binary(headless bonekey_regression FRAMEWORK QtTest bonekey_regression.cpp)
target_include_directories(bonekey_regression PRIVATE ..)
target_compile_definitions(bonekey_regression PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bonekey_regression PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The packed skinning attributes: 4 x uint8 indices + 4 x float32 weights per
# set = 40 B/vertex (from 64). Pins the layout and the default weights. The
# uint16 weight variant was measured and rejected; see the influence plan.
ae_test_binary(headless bone_influence_storage FRAMEWORK QtTest bone_influence_storage.cpp)
target_include_directories(bone_influence_storage PRIVATE ..)
target_compile_definitions(bone_influence_storage PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_influence_storage PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Stable bone ids (format 0.22): fresh ids, reservation, copy/clone/shadow
# semantics, and the version gate that keeps a 0.21 Bone2 block readable. See
# bone_ids.cpp.
ae_test_binary(headless bone_ids FRAMEWORK QtTest bone_ids.cpp)
target_include_directories(bone_ids PRIVATE ..)
target_compile_definitions(bone_ids PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_ids PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# core::SkinWeights: BakedBone presence is the state (an empty baked field is
# Baked, not Envelope), entries stay sorted/sparse, node records are
# life-linked, and bakeBone evaluates the build's exact float. See
# skin_weights.cpp.
ae_test_binary(headless skin_weights FRAMEWORK QtTest skin_weights.cpp)
target_include_directories(skin_weights PRIVATE ..)
target_compile_definitions(skin_weights PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(skin_weights PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The baked build branch and the bake command: a bake is bit-identical to the
# envelope at the bake frame, a missing baked vertex is 0 (never the envelope),
# and two keys with divergent same-id geometry refuse with their frame named.
# See weight_bake.cpp.
ae_test_binary(headless weight_bake FRAMEWORK QtTest weight_bake.cpp)
target_include_directories(weight_bake PRIVATE ..)
target_compile_definitions(weight_bake PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(weight_bake PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Format 0.22 weight block round trip: a 0.21 object tree with no block loads,
# a 0.22 save/reload keeps empty Baked records and descendant references, and
# corrupt counts/weights/node references fail the load. See weight_roundtrip.cpp.
ae_test_binary(headless weight_roundtrip FRAMEWORK QtTest weight_roundtrip.cpp)
target_include_directories(weight_roundtrip PRIVATE ..)
target_compile_definitions(weight_roundtrip PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(weight_roundtrip PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Format 0.26: the project's own audio tracks (the .aemus sidecar's replacement).
# See audio_project.cpp.
ae_test_binary(headless audio_project FRAMEWORK QtTest audio_project.cpp)
target_include_directories(audio_project PRIVATE ..)
target_compile_definitions(audio_project PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(audio_project PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Format 0.30: the project's embedded PNG thumbnail block (THMB), its portable
# reader used by the Windows shell provider, and the first-frame render path.
# See project_thumbnail.cpp.
ae_test_binary(headless project_thumbnail FRAMEWORK QtTest project_thumbnail.cpp
    ../src/thumbnail/anie_thumbnail.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(project_thumbnail PRIVATE .. ../src ../src/thumbnail)
target_compile_definitions(project_thumbnail PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(project_thumbnail PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The shipped Windows Explorer thumbnail provider, exercised as the shell uses
# it: load AnieThumbnail.dll, DllGetClassObject -> IClassFactory ->
# IThumbnailProvider, through IInitializeWithFile and IInitializeWithStream.
# See thumbnail_provider.cpp. Windows only.
if(WIN32)
    ae_test_binary(headless thumbnail_provider FRAMEWORK QtTest thumbnail_provider.cpp)
    add_dependencies(thumbnail_provider AnieThumbnail)
    target_include_directories(thumbnail_provider PRIVATE .. ../src)
    target_compile_definitions(thumbnail_provider PRIVATE
        AE_MAJOR_VERSION=1
        AE_MINOR_VERSION=7
        AE_MICRO_VERSION=1
        USE_GL_CORE_PROFILE
        AE_THUMBNAIL_DLL="$<TARGET_FILE:AnieThumbnail>"
    )
    target_link_libraries(thumbnail_provider PRIVATE
        Qt6::Core Qt6::Core5Compat Qt6::Widgets
        Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
        Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
        ole32 uuid shlwapi
    )
endif()

# The viewport-context half of the THMB save path: ctrl::System saving while
# gl::Global is the shown QOpenGLWidget. See project_thumbnail_viewport.cpp.
ae_test_binary(display project_thumbnail_viewport FRAMEWORK QtTest
    project_thumbnail_viewport.cpp
    ../src/thumbnail/anie_thumbnail.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(project_thumbnail_viewport PRIVATE .. ../src ../src/thumbnail)
target_compile_definitions(project_thumbnail_viewport PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(project_thumbnail_viewport PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The frozen in-memory document clone the export queue worker renders: a real
# GL-backed project with keys, filters, matte and FFD renders identically to the
# live document and stays frozen after live edits. See project_clone.cpp.
ae_test_binary(display project_clone FRAMEWORK QtTest
    project_clone.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(project_clone PRIVATE .. ../src)
target_compile_definitions(project_clone PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(project_clone PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Phase 2's authored-weight actions: the Envelope/Baked/Mixed state, one-step
# Bake/Rebake/Revert/Clear, the one-command stroke rewrite, the structural mesh
# remap and duplication's field copy. See weight_paint_commands.cpp.
ae_test_binary(display weight_paint_commands FRAMEWORK QtTest weight_paint_commands.cpp)
target_include_directories(weight_paint_commands PRIVATE ..)
target_compile_definitions(weight_paint_commands PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(weight_paint_commands PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Phase 3's multi-selection scope: the paint target set follows the tree
# selection, Bake/Rebake/Revert/Clear write only those layers in one undo step,
# and the panel's state is computed over the same set. See weight_selection.cpp.
ae_test_binary(display weight_selection FRAMEWORK QtTest weight_selection.cpp
    # ctrl::Driver owns ctrl::GraphEditor and creates ctrl::TimeLineEditor's
    # neighbours; the ctrl archive leaves gui/theme symbols unresolved. These two
    # leaf sources are what the linker keeps, as pose_pull_crash documents.
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
    # The --save-fixture mode builds real LayerNodes for the live probe; a
    # LayerNode's mesh transformer is compiled from :/shaders, so the gate needs
    # the app's shader resource. The rule checks themselves still use folders.
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(weight_selection PRIVATE ..)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(weight_selection PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(weight_selection PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(weight_selection PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(weight_selection PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# A per-bone SCALE must reach the pixels: a scaled pose is not a rigid
# transform, so the skinning path switches to the matrix uniform block. Renders
# a one-layer rig through ctrl::Driver::renderGL, stretches it with a Scale X
# key, and requires the unscaled frame back byte-for-byte after the key is
# removed. Needs a live GL context. See bone_scale_render.cpp.
ae_test_binary(headless bone_scale_render FRAMEWORK QtTest bone_scale_render.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(bone_scale_render PRIVATE ..)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(bone_scale_render PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(bone_scale_render PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(bone_scale_render PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_scale_render PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The FFD tool's target set: the selected subtrees, not one node. Drives the
# real Driver/FFDEditor path and one real brush stroke across two layers and two
# frames (one command, one undo). assets.qrc supplies the FFD shaders the task
# compiles. See ffd_selection.cpp.
ae_test_binary(display ffd_selection FRAMEWORK QtTest ffd_selection.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    # ctrl::Driver owns ctrl::GraphEditor and creates ctrl::TimeLineEditor's
    # neighbours; the ctrl archive leaves gui/theme symbols unresolved. These two
    # leaf sources are what the linker keeps, as pose_pull_crash documents.
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(ffd_selection PRIVATE ..)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(ffd_selection PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(ffd_selection PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(ffd_selection PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(ffd_selection PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# FFD Edit points: direct shaping through the visible cage, weighted selection
# across all target layers, box/lasso feather, move/rotate/scale around a pivot,
# key semantics/reset/spacing and overlay. Drives the real Driver/FFDEditor path.
# See ffd_edit_points.cpp.
ae_test_binary(display ffd_edit_points FRAMEWORK QtTest ffd_edit_points.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(ffd_edit_points PRIVATE ..)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(ffd_edit_points PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(ffd_edit_points PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(ffd_edit_points PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(ffd_edit_points PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The skeleton bone cap: 33 bones (the dataset's largest rig) must keep their
# last bone in the influence build and in the pose palette, and 65 must still
# stop at kMaxCount. Drives makeBoneList/writeWeights and the palette's
# matrices/dual quaternions through the production holder (BoneKey::Cache), so
# the cap cannot drift from the shader's MAX_BONES variation. See bone_cap.cpp.
ae_test_binary(headless bone_cap FRAMEWORK QtTest bone_cap.cpp)
target_include_directories(bone_cap PRIVATE ..)
target_compile_definitions(bone_cap PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_cap PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The skinning palette's uniform block at a bone index the old default-block
# array could not address: a 201-bone palette, one point on bone 200. Compiles
# the real shader and skins through transform feedback, so the block binding,
# the std140 layout and the high-index fetch are pinned together. Needs a live
# GL context; as a `display` gate it gets a real device through headless-x.sh
# (Xwayland over headless sway, DRI3) - never llvmpipe. See mesh_palette_block.cpp.
ae_test_binary(display mesh_palette_block FRAMEWORK QtTest mesh_palette_block.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(mesh_palette_block PRIVATE ..)
target_compile_definitions(mesh_palette_block PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(mesh_palette_block PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# BoneShape's precomputed polygon containment must return exactly what
# QPolygonF::containsPoint(point, OddEvenFill) returns: the influence build is
# bit-identical only while it does. One .cpp and Qt Gui, so this gate needs no
# project, no GL and no core library.
# Measured 0.09-0.10 s in Debug alone (0.13-0.17 s in the documented `-j4` suite), well inside the
# unit class budget. It used to rebuild the index for every point (77,889 builds for the same 77,889
# comparisons), which cost 2.7 s alone and timed out at -j8 under load. One index is reused and
# rebuilt per POLYGON now, which also exercises the header's "calling build() again replaces the
# data" contract; the comparisons and their count are unchanged.
ae_test_binary(unit bone_polygon_index FRAMEWORK Catch2
    bone_polygon_index.cpp
    ${CMAKE_SOURCE_DIR}/src/core/BonePolygonIndex.cpp
)
target_include_directories(bone_polygon_index PRIVATE .. ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(bone_polygon_index PRIVATE Qt6::Core Qt6::Gui Catch2::Catch2)

# The per-channel track primitive: ChannelSpec's defaults/clamps/interpolation,
# ChannelTrack's base/hold/ease/step/loop sampling and stable key ids. Compiled
# from its own sources so it needs no core::Project, no GUI audio stub and no GL.
ae_test_binary(unit channel_track FRAMEWORK Catch2 channel_track.cpp)
target_include_directories(channel_track PRIVATE ..)
target_compile_definitions(channel_track PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(channel_track PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml
 Catch2::Catch2)

# The rest rig: per-bone channels, sampled pose, legacy conversion and the
# timeline's slot addressing.
ae_test_binary(unit skeleton_animation FRAMEWORK QtTest skeleton_animation.cpp)
target_include_directories(skeleton_animation PRIVATE ..)
target_compile_definitions(skeleton_animation PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(skeleton_animation PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# The live PoseEditor path on a rest rig, through the real Focuser and modes.
ae_test_binary(headless pose_skeleton_editor FRAMEWORK QtTest pose_skeleton_editor.cpp)
target_include_directories(pose_skeleton_editor PRIVATE ..)
target_compile_definitions(pose_skeleton_editor PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(pose_skeleton_editor PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Global auto-key on skeletal channels: static base edits, forced playhead keys,
# two-component property grouping and mixed multi-bone selections.
ae_test_binary(headless pose_keying FRAMEWORK QtTest pose_keying.cpp)
target_include_directories(pose_keying PRIVATE ..)
target_compile_definitions(pose_keying PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(pose_keying PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Pose onion skin: neighboring evaluated poses become muted rig ghosts without
# authoring keys or leaving the Skeleton on a ghost frame.
ae_test_binary(headless pose_onion_skin FRAMEWORK QtTest pose_onion_skin.cpp)
target_include_directories(pose_onion_skin PRIVATE ..)
target_compile_definitions(pose_onion_skin PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(pose_onion_skin PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# FFD WorldSpace: the content -> world map used by Edit points' cage, picking
# and deltas must match the renderer for SRT/shear, rigid bone bindings, and a
# scaled-pose skeleton using the matrix skinning variation. See ffd_space.cpp.
ae_test_binary(headless ffd_space FRAMEWORK QtTest ffd_space.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(ffd_space PRIVATE ..)
target_compile_definitions(ffd_space PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(ffd_space PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Cross-rig sockets: a node outside the rig owner's subtree follows one of its
# bones (the binding matrix is ownerWorld^-1 * nodeWorld), and a rig with only
# bindings still rebuilds its binding caches. See bone_socket.cpp.
ae_test_binary(headless bone_socket FRAMEWORK QtTest bone_socket.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(bone_socket PRIVATE ..)
target_compile_definitions(bone_socket PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_socket PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# A pose drag must survive its own key announcement through the real Driver:
# Driver::updateKey tells the editor synchronously, and PoseEditor's isEditing
# guard is what keeps the mode alive between samples. See pose_driver_drag.cpp.
ae_test_binary(headless pose_driver_drag FRAMEWORK QtTest pose_driver_drag.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(pose_driver_drag PRIVATE ..)
target_compile_definitions(pose_driver_drag PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(pose_driver_drag PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Persistent stable-id bone visibility/lock: block v12, outliner projection,
# canvas/render filtering, undoable commands and edit protection.
ae_test_binary(headless bone_display FRAMEWORK QtTest bone_display.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(bone_display PRIVATE ..)
target_compile_definitions(bone_display PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_display PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Numeric influence-envelope radii: both ends, width/height, one-command scrubs.
ae_test_binary(headless bone_envelope_fields FRAMEWORK QtTest bone_envelope_fields.cpp)
target_include_directories(bone_envelope_fields PRIVATE ..)
target_compile_definitions(bone_envelope_fields PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_envelope_fields PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Precise rest-bone Position/Rotation fields: world edits derive local geometry,
# replay exact locals, and rebuild influence caches without authoring keys.
ae_test_binary(headless bone_rest_transform FRAMEWORK QtTest bone_rest_transform.cpp)
target_include_directories(bone_rest_transform PRIVATE ..)
target_compile_definitions(bone_rest_transform PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_rest_transform PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# IK authoring through the real BoneEditor/IkMode: two clicks set the effector
# and its target, a right click clears it, and the shared validity predicate
# refuses a target inside the chain. See bone_ik_mode.cpp.
ae_test_binary(headless bone_ik_mode FRAMEWORK QtTest bone_ik_mode.cpp)
target_include_directories(bone_ik_mode PRIVATE ..)
target_compile_definitions(bone_ik_mode PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_ik_mode PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml ctrl
)

# Move's per-channel evaluator: the spatial spline while X/Y share key frames,
# independent scalar sampling when they do not, and the hidden centroid pair.
ae_test_binary(unit move_evaluator FRAMEWORK Catch2 move_evaluator.cpp)
target_include_directories(move_evaluator PRIVATE ..)
target_compile_definitions(move_evaluator PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(move_evaluator PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml
 Catch2::Catch2)

# Opacity's WORLD value over a real folder/layer tree, read out of the same
# core::TimeKeyExpans the renderer multiplies its present alpha by. The reported
# defect (anything above 0 opaque, a folder's opacity inert) is this product:
# see opacity_world.cpp.
ae_test_binary(headless opacity_world opacity_world.cpp)
target_include_directories(opacity_world PRIVATE ..)
target_compile_definitions(opacity_world PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(opacity_world PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The first TimeLine migration: Opacity channel storage, component addressing,
# move/adopt and the 0.23 channel-track round trip.
ae_test_binary(headless channel_timeline FRAMEWORK QtTest channel_timeline.cpp)
target_include_directories(channel_timeline PRIVATE ..)
target_compile_definitions(channel_timeline PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(channel_timeline PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml
)

# Regression test for the util::TreeUtil::deleteAll use-after-free write (the
# pre-fix body cleared the child list only AFTER deleting the children, so
# TreeChildren::clear() wrote 24 bytes into every already-freed child). Catches
# it with no sanitizer via a poison-and-leak Node allocator. See
# treeutil_delete_uaf.cpp.
#
# It exercises only header-only code (util/TreeUtil.h + util/TreeNodeBase.h), so
# it needs no library beyond Qt6::Core -- no `util` (which would drag in Widgets/
# Gui/OpenGL) and no other module. The `../src` include dir is what resolves
# "XCAssert.h" and "util/...", the same way the `util` target exports it.
ae_test_binary(unit treeutil_delete_uaf FRAMEWORK Catch2 treeutil_delete_uaf.cpp)
target_include_directories(treeutil_delete_uaf PRIVATE ../src)
target_link_libraries(treeutil_delete_uaf PRIVATE Qt6::Core Catch2::Catch2)

# Regression test for the PackBits noop packet (util::PackBits::decode,
# src/util/PackBits.cpp): a 0x80 header is one byte of "copy nothing" and has to
# consume that byte, but the loop re-read it forever -- so a single 0x80 anywhere
# in a project's image data hung the load on one core with no progress instead of
# reporting a decode error. PackBits.cpp is compiled in directly, so, like
# treeutil above, this needs no library beyond Qt6::Core. See packbits_decode.cpp.
ae_test_binary(unit packbits_decode FRAMEWORK QtTest packbits_decode.cpp ../src/util/PackBits.cpp)
target_include_directories(packbits_decode PRIVATE ../src)
target_link_libraries(packbits_decode PRIVATE Qt6::Core)

# Regression test for the line length check in core::Deserializer::readImage: the
# length comes from the file and nothing compared it with the per-line buffer
# sized from the image width, so a damaged project made the loader copy an
# arbitrary length into that block. Drives the real Deserializer over a crafted
# stream and asserts the refusal (and, as a control, that a well-formed stream is
# accepted). See readimage_line_length.cpp.
ae_test_binary(unit readimage_line_length FRAMEWORK Catch2 readimage_line_length.cpp)
target_include_directories(readimage_line_length PRIVATE ..)
target_compile_definitions(readimage_line_length PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(readimage_line_length PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
 Catch2::Catch2)

# Regression test for the noop packet in the RLE reader the PSD import reaches
# (psd-core's, through img::readPsd; the importer used to carry its own
# img::PSDUtil::decodePlanePackBits with the same defect): a 0x80 header was
# re-read forever, so a damaged .psd hung the import instead of failing it. See
# psd_rle_noop.cpp.
ae_test_binary(unit psd_rle_noop FRAMEWORK QtTest psd_rle_noop.cpp)
target_include_directories(psd_rle_noop PRIVATE ..)
target_compile_definitions(psd_rle_noop PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(psd_rle_noop PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    gl img thr util pugixml
)

# Contract test for the picker's fuzzy search (src/gui/qml/FuzzyMatch.h): each rule
# that must fire, the two that must not (rule 6's length gate and span guard), the
# ordering between rules, and the rule that is deliberately absent -- no rule may
# match a subsequence spanning several words, because " capped size limit" sits on
# every capped haystack and a cross-word subsequence would stop the search narrowing.
# The header is header-only, so, like treeutil above, this needs no library beyond
# Qt6::Core. `..` is the repository root (the header lives under src/gui/qml).
ae_test_binary(unit fuzzy_match FRAMEWORK Catch2 fuzzy_match.cpp)
target_include_directories(fuzzy_match PRIVATE ..)
target_link_libraries(fuzzy_match PRIVATE Qt6::Core Catch2::Catch2)

# Contract test for the cmnd::Gesture seam (src/cmnd/Gesture.h): the open edit that
# owns one coalescing command. Pins the semantics every editor relies on -- the
# builder runs inside the edit's macro, the gate (continues()) survives in-place
# rewrites, undo/redo/clear close the edit, the grabbed listener executes once per
# commit, and a gesture that is never committed pushes nothing. Headless: QtCore
# only, no display, no assets. See cmnd_gesture.cpp.
ae_test_binary(unit cmnd_gesture FRAMEWORK Catch2 cmnd_gesture.cpp)
target_include_directories(cmnd_gesture PRIVATE ..)
target_link_libraries(cmnd_gesture PRIVATE cmnd Catch2::Catch2)

# Round-trip project loader/saver harness (open -> serialize -> reload -> close).
# Takes .anie paths on the command line; used to exercise real project files.
#
# It needs the embedded resources: loading a project initialises GL, which reads
# :/shaders/*.glsl. Without assets.qrc the harness dies with
# "XC_FATAL FileIO Error No such file or directory :/shaders/MeshTransformVert.glsl"
# on the first real project — i.e. the one tool whose job is to round-trip real
# projects could not open one. The sibling GL harness (media_exporter_e2e) has
# always embedded them; this one was left behind when the assets moved from a
# data directory on disk into the binary.
# TOOL, not a gate: it takes .anie paths on the command line and exits 2 without them,
# so a runner cannot give it a contract. The suite's loader round trips are
# timekey_roundtrip, weight_roundtrip and audio_project.
ae_test_binary(tool roundtrip roundtrip_main.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(roundtrip PRIVATE ..)
target_compile_definitions(roundtrip PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(roundtrip PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Right-click key selection: an unselected key becomes the selection for
# the context menu; also pins the surface->model coordinate mapping the
# widget must apply to context-menu positions. See
# rightclick_transient_selection.cpp. Compiles the real theme::TimeLine so
# ctrl's renderer links without pulling in the whole gui library.
ae_test_binary(headless rightclick_transient_selection FRAMEWORK QtTest rightclick_transient_selection.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(rightclick_transient_selection PRIVATE ..)
target_compile_definitions(rightclick_transient_selection PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(rightclick_transient_selection PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Contract test for the "creation selects its output" rule: pushing/copying a
# key (via the project timeline-modified signal) replaces the current selection
# with the created keys, and never does so on an undo or a non-creation event.
# See creation_select_keys.cpp.
ae_test_binary(headless creation_select_keys FRAMEWORK QtTest creation_select_keys.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(creation_select_keys PRIVATE ..)
target_compile_definitions(creation_select_keys PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(creation_select_keys PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Proportional-key EDIT contract: a frame move, a value edit and a toggle each
# stay one undo step and restore the selected keys AND the proportional keys
# between their bounds. Drives the real TimeLineUtil commands; headless.
# See mask_mapping.cpp: the ONE content<->screen inverse the brush and the rubylith
# share. Pure matrix maths, so it needs nothing but the camera and the node transform.
# See layer_thumbnails.cpp: the object tree's cached layer thumbnails - a cell always,
# the art inside it, keyed on the pixels so a reimport updates.
ae_test_binary(headless layer_thumbnails FRAMEWORK QtTest layer_thumbnails.cpp
    ../src/gui/ThumbnailCache.cpp)
target_include_directories(layer_thumbnails PRIVATE .. ../src ../src/gui)
target_compile_definitions(layer_thumbnails PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(layer_thumbnails PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::OpenGL Qt6::OpenGLWidgets
    img util
)

# See brush_tip_pixels.cpp. The brush tip is a fragment shader (gl::PrimitiveDrawer's
# Type_BrushTip), so its contract - a flat core, a brushFalloff band, nothing past the rim -
# is only measurable by reading pixels back from the overlay's own drawing path.
ae_test_binary(display brush_tip_pixels FRAMEWORK QtTest brush_tip_pixels.cpp)
target_include_directories(brush_tip_pixels PRIVATE .. ../src)
target_compile_definitions(brush_tip_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(brush_tip_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Gui Qt6::Widgets
    Qt6::OpenGL Qt6::OpenGLWidgets
    ctrl core gl img util
)

# See viewport_input.cpp. The viewport's pointer router: hover feeds the tool, a brush stroke is
# applied per sample, a state-only drag once per frame. Two live defects (the brush ring only moving
# while a button was held, and a stroke that painted ONE dab) had no gate; this is it.
ae_test_binary(unit viewport_input FRAMEWORK Catch2 viewport_input.cpp
    ../src/gui/ViewportInput.cpp
    ../src/gui/PointerSmoothing.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(viewport_input PRIVATE .. ../src ../src/gui)
target_compile_definitions(viewport_input PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(viewport_input PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Gui Qt6::Widgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
 Catch2::Catch2)

ae_test_binary(headless mask_mapping FRAMEWORK QtTest mask_mapping.cpp)
target_include_directories(mask_mapping PRIVATE .. ../src)
target_compile_definitions(mask_mapping PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(mask_mapping PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::OpenGL Qt6::OpenGLWidgets
    cmnd core gl util
)

ae_test_binary(headless proportional_edits FRAMEWORK QtTest proportional_edits.cpp
    ../src/gui/theme/TimeLine.cpp)

# See layer_mask_commands.cpp. The four edits every mask surface calls, on the same
# Project + node fixture proportional_edits uses.
ae_test_binary(headless layer_mask_commands FRAMEWORK QtTest layer_mask_commands.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(layer_mask_commands PRIVATE ..)
target_compile_definitions(layer_mask_commands PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(layer_mask_commands PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)
target_include_directories(proportional_edits PRIVATE ..)
target_compile_definitions(proportional_edits PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(proportional_edits PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The 0.16 key record on disk: stable id + proportional bound ids/weights survive
# TimeLine serialize/deserialize. Headless, in-memory stream.
ae_test_binary(headless timekey_roundtrip FRAMEWORK QtTest timekey_roundtrip.cpp)
target_include_directories(timekey_roundtrip PRIVATE ..)
target_compile_definitions(timekey_roundtrip PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(timekey_roundtrip PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml
)

# Headless reproduction of the "Pull bones" (PoseEditMode_Draw -> pose::
# DrawBoneMode) crash. Loads a real RIGGED .anie (a node with a BoneKey - the
# Pose tool has nothing to edit otherwise), builds the real ctrl::Driver with the
# Pose tool, and feeds synthetic left-button press/drag/release frames through
# core::AbstractCursor. Run under gdb, in a real-device X server (headless-x.sh,
# never xvfb - R5):
#   ../.agent-work/tools/headless-x.sh -- gdb -batch -ex run -ex "bt 25" --args \
#       build/tests/Debug/pose_pull_crash <file.anie>
# See pose_pull_crash.cpp.
# TOOL, not a gate: EXCLUDE_FROM_ALL, needs a .anie on the command line, and is meant
# to be run under gdb. tests/treeutil_delete_uaf.cpp is the gate for that fix.
ae_test_binary(tool pose_pull_crash pose_pull_crash.cpp
    # ctrl::Driver owns ctrl::GraphEditor, whose renderQt() calls theme::Graph, and
    # the ctrl library leaves that symbol unresolved (the same reason graph_drag
    # and graph_render_pixels compile it). Without this the target links the graph
    # editor's object and fails on theme::Graph::from / keyColor.
    ../src/gui/theme/Graph.cpp
    # ctrl::TimeLineEditor is one TU that also references gui and theme symbols from code
    # this tool never calls (the clipboard paste path, the FFD mesh lookup, the timeline
    # renderer's theme). theme::TimeLine is a leaf and is linked; the rest is dropped by
    # --gc-sections, which is why the function sections are on for this target only.
    ../src/gui/theme/TimeLine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(pose_pull_crash PRIVATE ..)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pose_pull_crash PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(pose_pull_crash PRIVATE -Wl,--gc-sections)
endif()
# NOT part of the default build: this is the reproduction tool AGENTS.md describes, not a
# gate, and its link depends on how much of the single ctrl::TimeLineEditor TU the linker
# keeps - which pulls gui and theme symbols this tool never calls. Build it explicitly
# (`ninja -C build pose_pull_crash:Debug`) when reproducing the pose-tool crash.
set_target_properties(pose_pull_crash PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_compile_definitions(pose_pull_crash PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(pose_pull_crash PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Regression test for the custom-bezier easing solver swap (WebKit UnitBezier
# port) and its control-point solver cache. See easing_regression.cpp.
find_package(Threads REQUIRED)
ae_test_binary(unit easing_regression FRAMEWORK Catch2 easing_regression.cpp)
target_include_directories(easing_regression PRIVATE ..)
target_compile_definitions(easing_regression PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(easing_regression PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    util
    Threads::Threads
 Catch2::Catch2)

# Code-based layout verification for the locked EasingPickWidget. Compiles the
# widget source directly (not the whole gui lib) so it links only util + Qt
# Widgets; the layout is asserted against tests/golden/easing_picker_geometry.json
# (the geometry measured from the browser reference).
ae_test_binary(headless easing_picker_layout FRAMEWORK QtTest
    easing_picker_layout.cpp
    ../src/gui/prop/EasingPickWidget.cpp
    ../src/gui/prop/bezierCurveEditor.cpp
    ../src/gui/AppStyle.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/prop/EasingPickWidget.h)
target_include_directories(easing_picker_layout PRIVATE .. ../src/gui)
target_compile_definitions(easing_picker_layout PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(easing_picker_layout PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    util
)

# Interactive behavior probe for the EasingPickWidget (mode switch, slider
# drag-outside, knob clip, bezier spin input). Same source set as the layout
# gate; prints PASS/FAIL lines for each behavior.
# What the destination picker shows, offscreen: the list's own state, which is the
# part a person is affected by (what is selected when it opens, what typing selects,
# whether a platform can become an answer). It drives gui::DestinationPickerModel
# directly - no QWidget, no QTreeWidget, no QML engine - because the model is where
# the behaviour now lives and the Qt Quick scene binds to the same object. No
# display: the GUI probes ask the same question and need a bus and a window manager
# to do it, which is why this went unnoticed.
ae_test_binary(headless export_preview_frames FRAMEWORK QtTest
    export_preview_frames.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp)
target_include_directories(export_preview_frames PRIVATE .. ../src)
target_compile_definitions(export_preview_frames PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE)
target_link_libraries(export_preview_frames PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml Qt6::Svg
    media)

ae_test_binary(headless destination_picker FRAMEWORK QtTest
    destination_picker.cpp
    ../src/gui/export/DestinationListModel.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp)
target_include_directories(destination_picker PRIVATE .. ../src/gui)
target_compile_definitions(destination_picker PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
    # The .qm are build artifacts (not sources) and they are what the app actually
    # loads, so the language assertions need the built catalog and a dependency on
    # it: without release_translations this test would read a stale file and pass.
    AE_I18N_QM_DIR="${PROJECT_BINARY_DIR}/src/gui"
)
add_dependencies(destination_picker release_translations)
target_link_libraries(destination_picker PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml Qt6::Svg
    media
)

# The picker's KEYBOARD contract, offscreen and windowless: which key belongs to the
# search field's caret and which one moves the list. Neither of the two tests above
# can ask it - the model test has no scene, so nothing routes a key, and the GUI
# probes cannot inject a keystroke without a window manager. Measured before relying
# on it: a key sent straight to a Qt Quick item reaches the item's Keys filter with NO
# window and NO active focus, and everything the filter does not consume still reaches
# the editor. So this loads the real DestinationPicker.qml, injects the keys, and
# reads the model - the same object the scene binds to.
ae_test_binary(headless picker_keyboard FRAMEWORK QtTest
    picker_keyboard.cpp
    ../src/gui/export/DestinationListModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp)
target_include_directories(picker_keyboard PRIVATE .. ../src ../src/gui)
target_compile_definitions(picker_keyboard PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
add_dependencies(picker_keyboard release_translations)
target_link_libraries(picker_keyboard PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test
    media
)

# The new-project dialog, headless: the model's defaults and clamps, and the scene's
# own wiring. The form used to be a QWidget/QFormLayout, so only a shown widget could
# be driven; it is a Qt Quick scene now, and both halves of the contract are asked
# without a window - the model directly, and the REAL NewProjectDialog.qml loaded and
# clicked so the "Live link" checkbox is proven to write back (the kit CheckBox records that
# setting `checked` does not fire toggled(), so a click is the only honest driver).
# The MASK CARD, headless: the real PropertiesPanel.qml with the real
# gui::InspectorViewModel over a real Project + node. It is also the only check that
# the whole inspector scene still loads, which is what a card's binding error breaks.
ae_test_binary(headless inspector_mask_card FRAMEWORK QtTest inspector_mask_card.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(inspector_mask_card PRIVATE .. ../src ../src/gui)
target_compile_definitions(inspector_mask_card PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(inspector_mask_card PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2)
set_target_properties(inspector_mask_card PROPERTIES AUTOMOC ON)

ae_test_binary(headless new_project_form FRAMEWORK QtTest new_project_form.cpp
    ../src/gui/qml/NewProjectViewModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(new_project_form PRIVATE .. ../src ../src/gui)
target_compile_definitions(new_project_form PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(new_project_form PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# The project-settings dialog, headless: the model's defaults and clamps (canvas
# dimensions bounded by the device buffer, fps floor, the frame range's
# start <= end invariant) and the scene's own wiring. Same shape as
# new_project_form: the model directly, and the REAL ProjectSettingDialog.qml
# loaded so the fields are proven to write back.
ae_test_binary(headless project_setting_form FRAMEWORK QtTest project_setting_form.cpp
    ../src/gui/qml/ProjectSettingViewModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(project_setting_form PRIVATE .. ../src ../src/gui)
target_compile_definitions(project_setting_form PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(project_setting_form PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# THE BINDING EDITOR'S GATE (command-core migration, step A4): every catalogue command
# has a row (including the menu's own, which the old form never listed), the tab strip is
# the catalogue's categories, the capture rules are command-core's (replace, refuse a
# chord another command holds, ignore an auto-repeat, Escape cancels, Delete/Backspace
# clears), a captured chord fires in the SAME TURN, a captured Shift+] is the chord the
# key path resolves, the accept mirrors only the changed rows into KeyCommandMap (the
# two-key entry nobody touched survives it), a menu-only command's key survives the
# post-dialog resync, and the REAL KeyBindingDialog.qml switches rows by category and
# writes the row from a key pressed in its chord field. Widgets are needed for
# KeyCommandMap's QWidget parent and the offscreen scene, so it runs headless.
# ctrl/KeyBinding.cpp is compiled in directly (KeyCommandMap's chord type).
ae_test_binary(headless binding_editor FRAMEWORK QtTest binding_editor.cpp
    ../src/gui/qml/KeyBindingEditorModel.cpp
    ../src/gui/CommandCatalogue.cpp
    ../src/gui/KeyCommandMap.cpp
    ../src/gui/MenuCommandTable.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/ctrl/KeyBinding.cpp)
target_include_directories(binding_editor PRIVATE .. ../src ../src/gui)
target_compile_definitions(binding_editor PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(binding_editor PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    command-core::command-core
    media
)

# THE BINDING STORE'S GATE (command-core migration, step A5): command-core's
# BindingStore owns persisted keybindings. A rebind on an ordinary command and on a
# MENU-ONLY command (the one the old [keybindings] table could not hold) survives a
# restart; the legacy group is imported exactly once, so clearing a binding does not
# resurrect the old chord; and an engaged empty entry ("no key") stays unbound. The
# editor's route is driven through the same BindingEditorModel the dialog hosts, and the
# store's file is a scratch one per case, so a case cannot inherit another's keys.
# Widgets are needed for KeyCommandMap's QWidget parent; offscreen, no display, no QML.
# See binding_store.cpp.
ae_test_binary(headless binding_store FRAMEWORK QtTest binding_store.cpp
    ../src/gui/qml/KeyBindingEditorModel.cpp
    ../src/gui/CommandCatalogue.cpp
    ../src/gui/KeyCommandMap.cpp
    ../src/gui/MenuCommandTable.cpp
    ../src/gui/KeyCommandDelivery.cpp
    ../src/ctrl/KeyBinding.cpp)
target_include_directories(binding_store PRIVATE .. ../src ../src/gui)
target_compile_definitions(binding_store PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(binding_store PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    command-core::command-core
)

# The general-settings dialog, headless: the model's defaults and that each edit
# flips the matching has-changed predicate the shell reports to the menu bar, plus
# the REAL GeneralSettingDialog.qml loaded so a control is proven to write back.
ae_test_binary(headless general_setting_form FRAMEWORK QtTest general_setting_form.cpp
    ../src/gui/qml/GeneralSettingViewModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    # The model now builds its easing list from util::Easing's own display table (the
    # one place the names live, so they translate - see GeneralSettingViewModel.cpp).
    # The two files are header-only in their dependencies, so the light target stays
    # light; the `util` library would drag the whole Qt/GL stack in for two symbols.
    ../src/util/Easing.cpp
    # Easing.cpp's solver funnels go through EasingSegment (the prepared curve), so a
    # target that compiles Easing.cpp directly needs it beside it.
    ../src/util/EasingSegment.cpp
    ../src/util/EasingName.cpp
    ../src/gui/MouseSetting.cpp
    # The model's UI-scale setter clamps through this Core-only helper.
    ../src/gui/UiScale.cpp)
target_include_directories(general_setting_form PRIVATE .. ../src ../src/gui)
target_compile_definitions(general_setting_form PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(general_setting_form PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# The numeric fields' Escape contract (F34, decided 2026-09-30): Escape restores
# the value from when THIS edit began - not the value the property happens to hold
# at Escape time (the owner can re-sync it mid-edit) and not the session's opening
# value - with the AeNumberField sentinel ("Auto") as part of the same line.
# Loads the REAL ScrubSpinBox.qml and AeNumberField.qml and drives the edit
# lifecycle through a real offscreen window, because the lifecycle IS focus:
# beginEdit() focuses the editor, Escape blurs it, and onActiveFocusChanged is
# where the edit starts and ends. See scrub_escape.cpp for the measured routing
# facts this rests on.
ae_test_binary(headless scrub_escape FRAMEWORK QtTest
    scrub_escape.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(scrub_escape PRIVATE .. ../src ../src/gui)
target_compile_definitions(scrub_escape PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(scrub_escape PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# C21's hover-fade rule (item 21): no wrong intermediate colour. The ghost
# button's rest fill must fade through its OWN RGB at varying alpha - the old
# "transparent" endpoint made the ColorAnimation pass through semi-transparent
# black ("Add range hover flashes black"). Samples the ANIMATED background.color
# property per frame (a grabToImage is blind here: it composites over opaque
# black and hides alpha - measured). See hover_parity.cpp.
ae_test_binary(headless hover_parity FRAMEWORK QtTest
    hover_parity.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(hover_parity PRIVATE .. ../src ../src/gui)
target_compile_definitions(hover_parity PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(hover_parity PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# The tooltip contract (E26/E27/E28/E29, decided 2026-09-30): WHICH controls
# keep a tooltip (the set is explicit - the Auto/Reset affordances and truncated
# picker rows), WHERE the bubble sits (below-first, flipping above at the bottom
# edge) and that it is NEVER clipped at the dialog's edge. Hosts the REAL
# call-site files and the real ExportDialog.qml (so the set cannot silently
# grow) with the real view model. See tooltip_contract.cpp.
ae_test_binary(headless tooltip_contract FRAMEWORK QtTest
    tooltip_contract.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/export/ExportFormModel.cpp
    ../src/gui/export/ExportSummary.cpp
    ../src/ctrl/export/ExportPlanner.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    # The embedded destination table (see export_form below: the dialog's own
    # lookups go through the static loaders to ":/export/ExportTargets.txt").
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(tooltip_contract PRIVATE .. ../src ../src/gui)
target_compile_definitions(tooltip_contract PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
add_dependencies(tooltip_contract release_translations)
target_link_libraries(tooltip_contract PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
    media
)

# The export form's overflow contract (D25 + Q9): the content scrolls by wheel,
# drag and keys while the Cancel/Export row stays pinned and reachable, every
# control is scrolled into view on focus, the bar appears only on overflow, and
# the tooltip/combo popups inside the scrolling content are clipped by NOTHING
# (E28's clamp narrows to the visible viewport). Hosts the REAL ExportDialog.qml
# with the real view model. See form_layout.cpp.
# A FILTER CARD'S HEADER DOES NOT MOVE WHEN THE CARD EXPANDS (notes.md, 2026-10-26).
# The rule - "expansion may change ink, never geometry" - is a QML geometry fact that no
# model test can see: inspector_view_model pins the STATE, and this pins the pixels it
# must not move, through the marker each card publishes for its own disclosure.
ae_test_binary(display filter_card_geometry FRAMEWORK QtTest
    filter_card_geometry.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorViewModel.h
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/InspectorRowModel.h
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/qml/FilterStackModel.h
    ../src/gui/qml/QmlFormAccessibility.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(filter_card_geometry PRIVATE .. ../src ../src/gui)
target_compile_definitions(filter_card_geometry PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(filter_card_geometry PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml media
)

ae_test_binary(headless form_layout FRAMEWORK QtTest
    form_layout.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/export/DestinationListModel.cpp
    ../src/gui/export/ExportFormModel.cpp
    ../src/gui/export/ExportSummary.cpp
    ../src/ctrl/export/ExportPlanner.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(form_layout PRIVATE .. ../src ../src/gui)
target_compile_definitions(form_layout PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
)
add_dependencies(form_layout release_translations)
target_link_libraries(form_layout PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test
    media
)

# Persistence: C17 (group expansion remembered across sessions) and A5 (the
# dialog remembers its size). Drives the MACHINERY (DestinationPickerModel's
# expandedIds/applyExpandedIds) and the WIRING (gui::DestinationPicker and
# gui::ExportDialog reading and writing QSettings) through the real dialog
# classes. Their QML scenes live in the application's qml module and are not
# linked here (the scene routes are picker_keyboard's and the probes' job).
ae_test_binary(headless persist_state FRAMEWORK QtTest
    persist_state.cpp
    ../src/gui/export/DestinationListModel.cpp
    ../src/gui/export/ExportFormModel.cpp
    ../src/gui/export/ExportSummary.cpp
    ../src/gui/export/ExportPreferences.cpp
    ../src/ctrl/export/ExportPlanner.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(persist_state PRIVATE .. ../src ../src/gui)
target_compile_definitions(persist_state PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
add_dependencies(persist_state release_translations)
target_link_libraries(persist_state PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickWidgets Qt6::QuickControls2
    media
)

# The export dialog, headless: what it STATES and what it OFFERS per destination.
# This is the coverage hole the session named twice: every export-form bug was either
# a fact contradicting a control or a control the destination did not decide, and both
# are questions about state and text rather than about pixels. Since the port to Qt
# Quick it drives gui::ExportViewModel directly - no QWidget, no offscreen show, no
# isVisible() - so its sources compile GUI-free: no GL, no Widgets, no Quick. See
# tests/export_form.cpp.
ae_test_binary(unit export_form FRAMEWORK QtTest
    export_form.cpp
    ../src/gui/export/ExportFormModel.cpp
    ../src/gui/export/ExportSummary.cpp
    ../src/ctrl/export/ExportPlanner.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    # The destination TABLE, embedded the way the application embeds it.
    #
    # The table is loaded two ways: this test passes a path (AE_EXPORT_TARGETS_PATH) for
    # the plan and the facts, while the DIALOG's own lookups - the codec's quality span,
    # the quality buckets, the time budgets - call the static loaders, whose default path
    # is the embedded ":/export/ExportTargets.txt". Without this resource the test's
    # dialog sees an EMPTY table: every codec looks like it has no quality knob, the
    # override control is never offered (measured: 0 of 56 rows), and the assertions that
    # ask about it were skipped for every row while the suite stayed green. A dialog test
    # that reads a different table than the application is not testing the application.
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(export_form PRIVATE .. ../src ../src/gui)
target_compile_definitions(export_form PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_RESOURCE_DIR="${CMAKE_SOURCE_DIR}/assets"
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
    AE_EXPORT_STRINGS_PATH="${CMAKE_SOURCE_DIR}/src/ctrl/ExportTargetStrings.h"
    # .qm are build artifacts (release_translations); the runtime translation
    # assertion loads one from the build output, never from source.
    AE_I18N_QM_DIR="${PROJECT_BINARY_DIR}/src/gui"
)
target_link_libraries(export_form PRIVATE
    Qt6::Core Qt6::Gui Qt6::Xml Qt6::Svg
    media
)

# Its own TIMEOUT: measured 2.04/2.06/2.16 s in Debug: 1.04x the unit budget (it walks every
# destination in the catalogue). Windows measures 7.46 s alone and crossed 10 s while sharing
# the machine with another heavy test in `-j2`; 30 s keeps the CPU-bound walk from turning into
# a timeout on slower/parallel runners without weakening any assertion.
set_tests_properties(export_form PROPERTIES TIMEOUT 30)
# The runtime translation assertion reads a BUILT catalog, so the test has to depend on
# the catalog being rebuilt: without this it can run against a stale .qm and report that
# the table arrives untranslated, which is exactly what happened the first time.
add_dependencies(export_form release_translations)

ae_test_binary(headless picker_probe FRAMEWORK QtTest
    picker_probe.cpp
    ../src/gui/prop/EasingPickWidget.cpp
    ../src/gui/prop/bezierCurveEditor.cpp
    ../src/gui/AppStyle.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/prop/EasingPickWidget.h)
target_include_directories(picker_probe PRIVATE .. ../src/gui)
target_compile_definitions(picker_probe PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    AE_ICONS_DIR="${CMAKE_SOURCE_DIR}/assets/icons"
    USE_GL_CORE_PROFILE
)
target_link_libraries(picker_probe PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    util
)

# Screenshot harness for the EasingPickWidget: renders the popup with every
# text glyph hidden (setHideText, alpha-0 text so the geometry is unchanged)
# in the normal In-Out state and in the Custom (bezier) state, writing the two
# PNGs so the Qt replica can be compared with the browser mock at a glance.
# Same source set as the layout gate / behavior probe.
# TOOL, not a gate: it renders the popup to two PNGs for an at-a-glance comparison and
# exits 0 whatever it drew (measured 2026-12-07: exit 0, no assertions), so it cannot
# fail; easing_picker_layout is the gate for that widget. Its default outputs,
# qt-popup-inout-hidden.png and qt-popup-custom-hidden.png, are written into the WORKING
# directory and are not gitignored - a ctest entry would litter the tree on every run.
ae_test_binary(tool easing_picker_shot
    easing_picker_shot.cpp
    ../src/gui/prop/EasingPickWidget.cpp
    ../src/gui/prop/bezierCurveEditor.cpp
    ../src/gui/AppStyle.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/prop/EasingPickWidget.h)
target_include_directories(easing_picker_shot PRIVATE .. ../src/gui)
target_compile_definitions(easing_picker_shot PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(easing_picker_shot PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    util
)

# Popup-position probe for the EasingPickWidget: shows the picker as a real
# top-level Qt::Popup, toggles Custom<->normal, and asserts the left edge does
# not drift rightward (the width is fixed; only the height should change).
# TOOL, not a gate: it REPORTS the popup's horizontal drift and bottom-clip on
# whatever screen it finds and always returns 0 (measured 2026-12-06: exit 0
# offscreen and on a software server), so as a ctest entry it could only ever be green.
# Making it a gate is an exit code in the probe, not a registration here.
ae_test_binary(tool picker_pos_probe
    picker_pos_probe.cpp
    ../src/gui/prop/EasingPickWidget.cpp
    ../src/gui/prop/bezierCurveEditor.cpp
    ../src/gui/AppStyle.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/prop/EasingPickWidget.h)
target_include_directories(picker_pos_probe PRIVATE .. ../src/gui)
target_compile_definitions(picker_pos_probe PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(picker_pos_probe PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    util
)

# Observable project attribute: setting an attribute value drives
# onProjectAttributeModified (and an unchanged set does not), so a settings
# dialog can apply a value live and scope undo to a separate command grain. See
# attribute_observable.cpp.
ae_test_binary(headless attribute_observable FRAMEWORK QtTest attribute_observable.cpp)
target_include_directories(attribute_observable PRIVATE ..)
target_compile_definitions(attribute_observable PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(attribute_observable PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Model 2 at the accessor layer: static properties edit their base value, and
# animated properties edit/create a key at the playhead. The unified Inspector
# depends on this split; see key_accessor_model2.cpp.
# The visual-selection pick's crop camera. See camera_pick.cpp.
ae_test_binary(headless camera_pick FRAMEWORK QtTest camera_pick.cpp)
target_include_directories(camera_pick PRIVATE ..)
target_compile_definitions(camera_pick PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
target_link_libraries(camera_pick PRIVATE
    Qt6::Core Qt6::Gui
    core util
)

# The Transform tool's key policy (tested with the real SRTEditor/MoveMode): a
# static channel edits its base value, an animated one auto-keys at the playhead,
# and a checked "Create ... key" box forces exactly that channel. See srt_keys.cpp.
ae_test_binary(headless srt_keys FRAMEWORK QtTest srt_keys.cpp ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(srt_keys PRIVATE .. ../src)
target_compile_definitions(srt_keys PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_keys PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The Transform multiselection translation-first slice: target roots/routing,
# group AABB/move-only symbol, exact affine-parent translation, channel-aware
# position keys/centroid preservation, one aggregate command/event per sample,
# reentrancy/tree safety, and skip/refuse policies. See srt_multiselect.cpp.
ae_test_binary(headless srt_multiselect FRAMEWORK QtTest srt_multiselect.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    # ctrl::Driver owns GraphEditor/TimeLineEditor neighbours; the ctrl archive
    # leaves these gui/theme symbols unresolved (same two leaves as ffd_selection).
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(srt_multiselect PRIVATE .. ../src)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(srt_multiselect PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(srt_multiselect PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(srt_multiselect PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_multiselect PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Exact single-target world-space Rotate/Scale gestures on the affine
# foundation. See srt_affine_gesture.cpp.
ae_test_binary(headless srt_affine_gesture FRAMEWORK QtTest srt_affine_gesture.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(srt_affine_gesture PRIVATE .. ../src)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(srt_affine_gesture PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(srt_affine_gesture PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(srt_affine_gesture PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_affine_gesture PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Exact multi-root group Rotate/Scale on the local affine foundation: world
# gesture math through rotated/nonuniform/sheared parents, group pivot/frame,
# mixed aggregate keying/undo/events, forced/no-op, skip policies and
# press-frame/param freeze/abort. See srt_group_affine.cpp.
ae_test_binary(headless srt_group_affine FRAMEWORK QtTest srt_group_affine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
)
target_include_directories(srt_group_affine PRIVATE .. ../src)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(srt_group_affine PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(srt_group_affine PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(srt_group_affine PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_group_affine PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# General local affine foundation (Stage 1): canonical Linear2/Linear2 shear
# math, Shear channel/storage/blender/format, Inspector scalar Shear, clipboard
# and duplicate fixes, cache/parent shear animation, SRT pivot/matrix/symbol and
# render/pick. See transform_affine.cpp.
ae_test_binary(headless transform_affine FRAMEWORK QtTest transform_affine.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(transform_affine PRIVATE .. ../src)
if(UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(transform_affine PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(transform_affine PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(transform_affine PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(transform_affine PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The Transform gizmo's geometry, hit targets, hover state and theme-aware ink.
# See srt_symbol.cpp.
ae_test_binary(headless srt_symbol FRAMEWORK QtTest srt_symbol.cpp ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(srt_symbol PRIVATE .. ../src)
target_compile_definitions(srt_symbol PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_symbol PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGL Qt6::Svg
    ctrl core util
)

# Folder content bounds: the Transform box's source of truth. Headless and
# independent of the gizmo painting.
ae_test_binary(unit srt_content_bounds FRAMEWORK Catch2 srt_content_bounds.cpp)
target_include_directories(srt_content_bounds PRIVATE .. ../src)
target_compile_definitions(srt_content_bounds PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(srt_content_bounds PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Multimedia
    ctrl core util
 Catch2::Catch2)

# The brush ring is ONE item with two states (recovery rows 82/83): the footprint at rest,
# the hard core only while the Alt+right size/hardness dial runs, and never both. CPU
# QPainter read-back of WHERE the ink is, through the same ctrl::paintBrushRing the four
# painting tools draw with, plus one case through the real bone/pose renderer.
ae_test_binary(headless brush_ring FRAMEWORK QtTest brush_ring.cpp)
target_include_directories(brush_ring PRIVATE .. ../src)
target_compile_definitions(brush_ring PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(brush_ring PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGL
    ctrl core util
)

# The canvas's resting pointer is a crosshair (recovery row 83), the pan's hand outranks
# it and a gizmo's own cursor outranks that. A pure decision with no window and no GPU; the
# on-screen half is scripts/gui/probe_brush_cursor.sh. headless, not unit, because a QCursor
# owns a QPixmap and Qt refuses one without a QGuiApplication (measured: the APPLESS rung
# aborted in the first case).
ae_test_binary(headless canvas_cursor FRAMEWORK QtTest canvas_cursor.cpp)
target_include_directories(canvas_cursor PRIVATE .. ../src)
target_compile_definitions(canvas_cursor PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(canvas_cursor PRIVATE Qt6::Core Qt6::Gui)

# The rig overlay's theme-aware hierarchy, selection/focus states and control
# handles. CPU QPainter; optional output directory writes review states.
ae_test_binary(headless bone_overlay_visual FRAMEWORK QtTest bone_overlay_visual.cpp)
target_include_directories(bone_overlay_visual PRIVATE .. ../src)
target_compile_definitions(bone_overlay_visual PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(bone_overlay_visual PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGL
    ctrl core util
)

ae_test_binary(headless key_accessor_model2 FRAMEWORK QtTest
    key_accessor_model2.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(key_accessor_model2 PRIVATE .. ../src)
target_compile_definitions(key_accessor_model2 PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(key_accessor_model2 PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)


# The QML inspector's document model: model-2 writes, key dots, filter stack and
# undo. See inspector_view_model.cpp.
ae_test_binary(headless inspector_view_model FRAMEWORK QtTest
    inspector_view_model.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_view_model PRIVATE .. ../src)
target_compile_definitions(inspector_view_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_view_model PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Inspector multi-edit value contract: target resolution, mixed values, model-2
# per-target keying, state placement, key ownership, reflow, attributes, Image.
ae_test_binary(headless inspector_multi_edit_values FRAMEWORK QtTest
    inspector_multi_edit_values.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_multi_edit_values PRIVATE .. ../src)
target_compile_definitions(inspector_multi_edit_values PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_multi_edit_values PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Inspector multi-edit GL-backed structural paths: real ImageKey/GridMesh
# buffers, ImageKeyUpdater resource swap, GridMeshUpdater plus FFD transitions,
# and Pose/FFD structural key dots across two targets (display: live context).
ae_test_binary(display inspector_multi_edit_structural FRAMEWORK QtTest
    inspector_multi_edit_structural.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_multi_edit_structural PRIVATE .. ../src)
target_compile_definitions(inspector_multi_edit_structural PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_multi_edit_structural PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Inspector multi-edit QML panel: explicit mixed states, scope notes, filter
# cards, mask card and single-target regression through the real scene.
ae_test_binary(headless inspector_multi_edit_panel FRAMEWORK QtTest
    inspector_multi_edit_panel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ../src/gui/qml/QmlFormAccessibility.cpp)
target_include_directories(inspector_multi_edit_panel PRIVATE .. ../src ../src/gui)
target_compile_definitions(inspector_multi_edit_panel PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(inspector_multi_edit_panel PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Xml
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Concurrent Qt6::Multimedia
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test
    cmnd core ctrl gl img thr util pugixml
)

# Inspector multi-edit live preview, cancel and lifecycle contract.
ae_test_binary(headless inspector_multi_edit_preview FRAMEWORK QtTest
    inspector_multi_edit_preview.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_multi_edit_preview PRIVATE .. ../src)
target_compile_definitions(inspector_multi_edit_preview PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_multi_edit_preview PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Inspector multi-edit filter stack and layer matte contract.
ae_test_binary(headless inspector_multi_edit_filters FRAMEWORK QtTest
    inspector_multi_edit_filters.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_multi_edit_filters PRIVATE .. ../src)
target_compile_definitions(inspector_multi_edit_filters PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_multi_edit_filters PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# A scrubbed inspector field previews the DOCUMENT live and stays ONE undo step:
# position/rotate/opacity/HSV/image offset, and the filter stack's blur (amount,
# X, Y, angle) and wave channels, through the real KeyAccessor. The image's mesh
# spacing is the one field that still commits on release (its write rebuilds the
# grid mesh). See inspector_live_scrub.cpp.
ae_test_binary(headless inspector_live_scrub
    inspector_live_scrub.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(inspector_live_scrub PRIVATE .. ../src)
target_compile_definitions(inspector_live_scrub PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(inspector_live_scrub PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The Tools dock's MODEL: the tool registry, each tool's own parameters, which rows a
# mode shows, the brush retargeting, the mask targets and the signals the host acts on.
# Headless and widget-free - the same split as inspector_view_model, on the other side
# of the dock. See tool_view_model.cpp.
ae_test_binary(unit tool_view_model FRAMEWORK Catch2
    tool_view_model.cpp
    ../src/gui/qml/ToolViewModel.cpp
    ../src/ctrl/PoseParam.cpp)
target_include_directories(tool_view_model PRIVATE .. ../src)
target_compile_definitions(tool_view_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(tool_view_model PRIVATE
    Qt6::Core Qt6::Gui Qt6::OpenGL
    # brush-core is a PUBLIC dependency of the header this test includes:
    # ctrl/Brush.h declares a brush::Dial member, and this target does not link ctrl.
    brush-core::brush_core
 Catch2::Catch2)

# The dialogs' placement rule: centered over the window that asked for them and
# clamped inside the screen. See dialog_placement.cpp.
ae_test_binary(headless dialog_placement FRAMEWORK QtTest
    dialog_placement.cpp
    ../src/gui/DialogPlacement.cpp)
target_include_directories(dialog_placement PRIVATE .. ../src)
target_compile_definitions(dialog_placement PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
target_link_libraries(dialog_placement PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
)

# The header's widget-free models: menu commands, the view settings that moved out
# of the Tools dock, and the slot toggles. See header_model.cpp.
ae_test_binary(unit header_model FRAMEWORK Catch2
    header_model.cpp
    ../src/gui/qml/MenuCommand.cpp
    ../src/gui/qml/ViewSettingsModel.cpp
    ../src/gui/qml/DockSlotsModel.cpp)
target_include_directories(header_model PRIVATE .. ../src)
target_compile_definitions(header_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
target_link_libraries(header_model PRIVATE
    Qt6::Core Qt6::Gui Qt6::Test
    command-core::command-core
 Catch2::Catch2)

# The header SCENE: the MenuBar, its delegates and the Action<->MenuCommand bridge,
# loaded offscreen with a fake registry. See header_scene.cpp.
ae_test_binary(headless header_scene FRAMEWORK QtTest
    header_scene.cpp
    ../src/gui/qml/MenuCommand.cpp
    ../src/gui/qml/ViewSettingsModel.cpp
    ../src/gui/qml/DockSlotsModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(header_scene PRIVATE .. ../src ../src/gui)
target_compile_definitions(header_scene PRIVATE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(header_scene PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Widgets Qt6::Test
    command-core::command-core
)

# AeComboBox's popup geometry: the optional scrollbar lane is reserved only when
# the list actually scrolls, and it is flush with the popup's inner edge. See
# combo_geometry.cpp.
ae_test_binary(headless combo_geometry FRAMEWORK QtTest
    combo_geometry.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
)
target_include_directories(combo_geometry PRIVATE .. ../src ../src/gui)
target_compile_definitions(combo_geometry PRIVATE
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    USE_GL_CORE_PROFILE
)
target_link_libraries(combo_geometry PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Widgets
)

# The Tools dock's SCENE: loads the REAL ToolsPanel.qml and drives its controls through
# QAccessible, i.e. the same route a screen reader and scripts/gui/ae_ui.py take. Every
# assertion is a defect the widget dock had (unaddressable icons, the seventh tool
# wrapped onto its own row, unlabeled mask glyphs, a read-only hardness readout, no
# scrollbar). See tools_panel.cpp.
ae_test_binary(headless tools_panel FRAMEWORK QtTest
    tools_panel.cpp
    ../src/gui/qml/ToolViewModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/qml/QmlFormAccessibility.cpp
    ../src/gui/theme/Icons.cpp
    ../src/ctrl/PoseParam.cpp)
target_include_directories(tools_panel PRIVATE .. ../src ../src/gui)
target_compile_definitions(tools_panel PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(tools_panel PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test Qt6::OpenGL
    # ctrl/Brush.h is reached through gui/qml/ToolViewModel.h and ctrl/PoseParam.h,
    # and this target does not link ctrl (see the note there).
    brush-core::brush_core
)

# A scrubbed numeric field's QML wiring: the REAL InspectorNumberField/ScrubSpinBox
# previews on every pointer step and commits once on release (a click with no drag
# commits nothing). The document half is inspector_live_scrub. See
# inspector_scrub_preview.cpp.
ae_test_binary(headless inspector_scrub_preview
    inspector_scrub_preview.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(inspector_scrub_preview PRIVATE .. ../src ../src/gui)
target_compile_definitions(inspector_scrub_preview PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(inspector_scrub_preview PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test Qt6::OpenGL
)

# The CANVAS PICK (core::ScenePicker): the visual-selection answer "which layer is
# under this pixel", taken by rendering each candidate unit alone into a crop
# framebuffer and reading its alpha. The fixture builds the real document - an
# overlap, a transparent hole, a hidden layer, a scaled layer, a painted matte, a
# clip group and a blurred composite folder - and proves the pick agrees with the
# renderer on each. Needs a GL context (the same offscreen bootstrap render_probe
# uses). See scene_picker.cpp.
ae_test_binary(headless scene_picker FRAMEWORK QtTest
    scene_picker.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(scene_picker PRIVATE .. ../src ../src/gui)
target_compile_definitions(scene_picker PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(scene_picker PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The Animation dock's TREE, as a model: the rows (height-identical to the lane blocks the
# timeline draws), the selection's anchor/cursor rules, the keyboard verbs, the drop target a
# drag computes, and that every action is ONE undo step. Headless apart from the GL a
# core::LayerNode needs to exist. See object_tree_model.cpp.
ae_test_binary(display object_tree_model FRAMEWORK QtTest    object_tree_model.cpp
    ../src/gui/qml/ObjectTreeModel.cpp
    ../src/gui/ThumbnailCache.cpp
    # a core::LayerNode compiles its mesh shader from :/shaders, which only the app's resource
    # bundle provides (the same reason asset_remove_layers links it)
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(object_tree_model PRIVATE .. ../src ../src/gui)
target_compile_definitions(object_tree_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(object_tree_model PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The Animation dock's tree SCENE: loads the real ObjectTreePanel.qml over the real model and
# drives it through QAccessible - the route a screen reader and scripts/gui/ae_ui.py take. The
# row protocol (marker "aeAccessibleRow", role Cell so AT-SPI still says "table cell") is what
# makes the tree addressable at all: a Qt Quick item's own accessible object reports itself
# invisible here. See object_tree_panel.cpp.
ae_test_binary(display object_tree_panel FRAMEWORK QtTest
    object_tree_panel.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    ../src/gui/qml/ObjectTreeModel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/qml/QmlFormAccessibility.cpp
    ../src/gui/ThumbnailCache.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(object_tree_panel PRIVATE .. ../src ../src/gui)
target_compile_definitions(object_tree_panel PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(object_tree_panel PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test Qt6::OpenGL
    Qt6::OpenGLWidgets Qt6::Svg Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Filter stack command grain: add creates the entry and a key as one undo step,
# remove drops the entry and its explicit keys together, and reorder/eye are
# independently undoable. See filter_stack_model.cpp.
ae_test_binary(headless filter_stack_model FRAMEWORK QtTest
    filter_stack_model.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(filter_stack_model PRIVATE .. ../src)
target_compile_definitions(filter_stack_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(filter_stack_model PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Filter mask/stack copy and removal lifecycle: removing a filter drops its
# painted masks and state keys with one undo restoring them exactly; duplicating a
# folder, child layer or standalone layer preserves its filter stack, masks, base
# values and state. See filter_copy_lifecycle.cpp.
ae_test_binary(headless filter_copy_lifecycle FRAMEWORK QtTest
    filter_copy_lifecycle.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(filter_copy_lifecycle PRIVATE .. ../src)
target_compile_definitions(filter_copy_lifecycle PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(filter_copy_lifecycle PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The shared brush model (ctrl/Brush.h): the falloff every painting target
# deposits with, the stroke sampler that turns cursor samples into spaced stamps and
# the size/hardness drag's ADAPTER (the dial's law itself is brush-core's, pinned by
# its own tests/tst_dial.cpp; this file keeps the unit and the range). Headless. See
# brush_stroke.cpp.
ae_test_binary(unit brush_stroke FRAMEWORK Catch2 brush_stroke.cpp
    ../src/ctrl/Brush.cpp)
target_include_directories(brush_stroke PRIVATE .. ../src)
target_compile_definitions(brush_stroke PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(brush_stroke PRIVATE
    Qt6::Core Qt6::Gui
    util
    # ctrl/Brush.h declares a brush::Dial member, and this target does not link ctrl.
    brush-core::brush_core
 Catch2::Catch2)

# The Wave deform filter: the key's data contract and clamps, the five graph
# channels, playback (each channel eased, the shape step-held, a base value
# playing), the 0.18 record on disk and the pass mapping. See wave_deform.cpp.
ae_test_binary(headless wave_deform FRAMEWORK QtTest wave_deform.cpp)
target_include_directories(wave_deform PRIVATE ..)
target_compile_definitions(wave_deform PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(wave_deform PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Animation-settings ViewModel session undo/redo: discrete edits record one
# step, a scrub gesture coalesces into one, and reset() clears history per open.
# See anim_settings_undo.cpp.
# The wave deform PASS on a real GL context: identity copy, the sine field, the
# two deform modes' axes, the content clamp and that every field reaches the
# shader. Needs a context and its own FBO, so it is a `display` gate: ctest supplies
# a real-device X server through headless-x.sh (DRI3) and serialises it with the
# other display entries.
# See wave_pass_pixels.cpp.
# assets.qrc: the pass shaders live in :/shaders, exactly as they do in the app
# (FilterFrame compiles the layer fragment shader for its HSV/present variants).
ae_test_binary(display wave_pass_pixels FRAMEWORK QtTest wave_pass_pixels.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)

# See layer_mask_pixels.cpp. The LAYER MASK's contract is a pixel fact (a field
# sampled in content space, multiplied into the present alpha), so it is measured on
# a real context through the SHIPPED shader variant table (core::ShaderHolder).
ae_test_binary(display layer_mask_pixels FRAMEWORK QtTest layer_mask_pixels.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(layer_mask_pixels PRIVATE .. ../src)
target_compile_definitions(layer_mask_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(layer_mask_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Opacity's PIXEL contract: 50% is the half blend, 0% draws nothing, and a
# folder's opacity changes its child's composite. Renders a real folder/layer
# document through LayerNode::render into its own FBO. See opacity_pixels.cpp.
ae_test_binary(display opacity_pixels
    opacity_pixels.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(opacity_pixels PRIVATE .. ../src)
target_compile_definitions(opacity_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(opacity_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# A filter field's scrub changes the RENDERED frame while the drag moves: the
# real FilterRowModel, a real document, and core::ObjectTree::render around a
# preview that has not been released (a commit-on-release field fails here). See
# filter_live_pixels.cpp.
# Outline filter product contract: catalog/labels/summary, content-space width,
# opacity and colour editing (RGB as one undo step), keying, fixed-padding Amount
# mask rect and timeline serialization/old-version tolerance.
ae_test_binary(headless outline_filter FRAMEWORK QtTest
    outline_filter.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp)
target_include_directories(outline_filter PRIVATE .. ../src)
target_compile_definitions(outline_filter PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(outline_filter PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Outline filter rendered pixels (JFA): the full acceptance matrix against the
# CPU disk-dilation oracle (geometry/thin/holes/frame/DPR/non-uniform/posed-bone,
# fractional alpha/colour/soft gradients, Amount mask, matte before filter and
# preview, stack order, blend/opacity, live preview/undo, direct dust, GL
# fallback). One process, no fixed sleeps; its own 120 s TIMEOUT because it is
# the complete matrix and the oracle is exact CPU sampling (test-budget line in
# outline_filter_pixels.cpp: measured ~27 s Linux/AMD, 75.0 s Windows/Intel).
ae_test_binary(display outline_filter_pixels
    outline_filter_pixels.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(outline_filter_pixels PRIVATE .. ../src)
target_compile_definitions(outline_filter_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(outline_filter_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

set_tests_properties(outline_filter_pixels PROPERTIES TIMEOUT 120)

ae_test_binary(display filter_live_pixels
    filter_live_pixels.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(filter_live_pixels PRIVATE .. ../src)
target_compile_definitions(filter_live_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(filter_live_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The wave deform filter's five SHAPE fields (speed, crest, ripple-vs-sway, the
# dual wave's direction and scale) change the RENDERED frame: they are the
# property's STATE track, not graph channels, and this file pins per field that a
# write moves pixels, that the release renders like the last preview and that one
# undo restores the frame byte-for-byte. See filter_wave_shape_pixels.cpp.
ae_test_binary(display filter_wave_shape_pixels
    filter_wave_shape_pixels.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(filter_wave_shape_pixels PRIVATE .. ../src)
target_compile_definitions(filter_wave_shape_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(filter_wave_shape_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The instrument behind the numbers quoted in FilterRowModel::previewValue and
# KeyAccessor::previewChannelValue: one live filter step's write, blend and frame,
# on the SAME document filter_live_pixels gates. See live_step_cost.cpp.
# TOOL, not a gate: it reports a cost and asserts nothing (a ctest entry could only
# ever be green), and it needs a display for its GL context.
#   tests/support/headless-x.sh -- build/tests/Debug/live_step_cost --both
ae_test_binary(tool live_step_cost
    live_step_cost.cpp
    ../src/gui/qml/InspectorViewModel.cpp
    ../src/gui/qml/InspectorRowModel.cpp
    ../src/gui/qml/FilterStackModel.cpp
    ../src/gui/prop/prop_KeyAccessor.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(live_step_cost PRIVATE .. ../src)
target_compile_definitions(live_step_cost PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(live_step_cost PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)
target_include_directories(wave_pass_pixels PRIVATE .. ../src)
target_compile_definitions(wave_pass_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(wave_pass_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# See density_meter.cpp. The density pass (core::MeshTransformer::callGL filling
# gl::FrameStats::dens / dens_max) is a MEASUREMENT, so its gate hands it deformations
# whose answer is known - undeformed, 2x in x, 4x in both - through the same mesh path an
# image layer uses (GridMesh::createFromImage), and reads the frame line back. A wrong uv
# space, a transposed matrix or a readback that never arrives fails there. It needs a real
# context (transform feedback, a geometry shader, an FBO, a PBO), so it runs under Xvfb.
# assets.qrc supplies :/shaders/MeshTransformVert.glsl, the pass's own shader.
ae_test_binary(display density_meter FRAMEWORK QtTest density_meter.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(density_meter PRIVATE .. ../src)
target_compile_definitions(density_meter PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(density_meter PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

ae_test_binary(unit anim_settings_undo FRAMEWORK Catch2
    anim_settings_undo.cpp
    ../src/gui/qml/AnimationSettingViewModel.cpp
    ../src/gui/qml/AnimationSettingViewModel.h)
target_include_directories(anim_settings_undo PRIVATE .. ../src ../src/gui)
target_compile_definitions(anim_settings_undo PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(anim_settings_undo PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
 Catch2::Catch2)

# QML-module i18n: the Animation settings dialog's qsTr() strings must resolve
# through the SAME QTranslator the app installs on QCoreApplication, using the
# module's explicit pragma Translator context (AnimeEffects.Dialogs). Verifies
# the catalog content under that context AND that a QML qsTr() under the same
# pragma renders the translation at runtime. See anim_setting_i18n.cpp. Run
# from the repo root:
#   QT_QPA_PLATFORM=offscreen ./build/tests/Debug/anim_setting_i18n ja
ae_test_binary(headless anim_setting_i18n FRAMEWORK QtTest anim_setting_i18n.cpp)
target_include_directories(anim_setting_i18n PRIVATE ..)
target_compile_definitions(anim_setting_i18n PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    # .qm are build artifacts (release_translations); load them from the build
    # output dir, never from the committed source data/.
    AE_I18N_QM_DIR="${PROJECT_BINARY_DIR}/src/gui"
)
target_link_libraries(anim_setting_i18n PRIVATE
    Qt6::Core Qt6::Gui
    Qt6::Qml Qt6::Quick
)
# Mirror the app: the .qm are build artifacts embedded under :/i18n, so the
# test exercises the same resource path the app loads at runtime (not just a
# raw file from the build dir).
qt_add_resources(anim_setting_i18n "translations"
    PREFIX "/i18n"
    BASE "${PROJECT_BINARY_DIR}/src/gui"
    FILES
        ${PROJECT_BINARY_DIR}/src/gui/translation_en.qm
        ${PROJECT_BINARY_DIR}/src/gui/translation_es.qm
        ${PROJECT_BINARY_DIR}/src/gui/translation_ja.qm
        ${PROJECT_BINARY_DIR}/src/gui/translation_ko.qm
        ${PROJECT_BINARY_DIR}/src/gui/translation_ru.qm
        ${PROJECT_BINARY_DIR}/src/gui/translation_zh.qm
)
add_dependencies(anim_setting_i18n release_translations)

# V0 — build/link gate for the media (libav*) rearchitecture. Links the `media`
# module directly (GL-free) and asserts the libav* libraries link + report a
# usable encoder set, and whether GPL encoders (libx264/libx265) are available.
# Headless; no QApplication. See media_link_probe.cpp.
# TOOL, not a gate: it reports which libav* the build linked, and its one assertion
# is that fact (it fails on the documented free-codec configuration, where the GPL
# encoders are absent). A machine report, not a product contract.
ae_test_binary(tool media_link_probe media_link_probe.cpp)
target_include_directories(media_link_probe PRIVATE ..)
target_compile_definitions(media_link_probe PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(media_link_probe PRIVATE
    Qt6::Core
    media
)

# V1 — media::VideoEncoder correctness + edge cases. Uses the `media` module
# (libav*) to encode and round-trips output back through the same linked
# decode path, asserting pixel-exact lossless fidelity + structural/metadata
# edge cases. Headless (offscreen). See media_video_encoder.cpp.
ae_test_binary(headless media_video_encoder FRAMEWORK QtTest media_video_encoder.cpp)
target_include_directories(media_video_encoder PRIVATE ..)
target_compile_definitions(media_video_encoder PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(media_video_encoder PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Test
    media
)

# V2 — media::AudioMixer multi-track correctness + edge cases. Uses the `media`
# module (libav*) to decode/mix real PCM WAV tracks, asserting the mixed output
# against the analytic sum (offsets/volumes/overlap) plus edge cases and rate
# conversion. Headless. See media_audio_mixer.cpp.
ae_test_binary(unit media_audio_mixer FRAMEWORK QtTest media_audio_mixer.cpp)
target_include_directories(media_audio_mixer PRIVATE ..)
target_compile_definitions(media_audio_mixer PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(media_audio_mixer PRIVATE
    Qt6::Core
    media
)

# Export-destination table prototype: loads assets/export/ExportTargets.txt,
# validates every row against the linked libav* build, checks the size/cap
# rules, resolves the codec ladder, and encodes real files from resolved plans.
# Compiles ExportTarget.cpp directly (GL-free) so it links only media + Qt
# Core/Gui/Xml. Headless. See media_export_target.cpp.
#
# ITS COST IS THE ENCODERS', AND IT IS THE ONE GATE HERE WHOSE SUBJECT IS 66 REAL
# ENCODES. Measured 2026-12-07: 36.8 s under ctest (33.4 s standalone), down from
# 122.7 s, after the encode loops were re-fixtured onto rows whose plan size follows
# the fixture (`free` size rules) and onto caps derived from a measurement taken in
# the same run. What remains is the catalogue loop itself (44 rows, each encoded
# with its OWN declared codec - alpha, audio and the codec tag are the row's facts,
# so the row's codec is not substitutable) plus ten fit-loop cases whose contract is
# an attempt count. The algorithm's own gate, with a byte model instead of a real
# encoder, is export_cap; this one closes the loop from the table to a decodable file,
# which is a different fact and cannot be measured with a fake encoder.
ae_test_binary(headless media_export_target FRAMEWORK Catch2
    media_export_target.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/ExportTarget.h
    # exportWithFit() lives in the fit controller now; it writes through the
    # same sinks the job uses, so this gate exercises the product writer.
    ../src/ctrl/export/CapController.cpp
    ../src/ctrl/export/CapController.h
    ../src/ctrl/export/ExportPlanner.cpp
    ../src/ctrl/export/ExportPlanner.h
    ../src/ctrl/export/EncoderOptions.cpp
    ../src/ctrl/export/EncoderOptions.h
    ../src/ctrl/export/EncoderSink.h
    ../src/ctrl/export/VideoSink.cpp ../src/ctrl/export/VideoSink.h
    ../src/ctrl/export/GifSink.cpp ../src/ctrl/export/GifSink.h
    ../src/ctrl/export/StillSink.cpp ../src/ctrl/export/StillSink.h
    ../src/ctrl/export/SequenceSink.cpp ../src/ctrl/export/SequenceSink.h
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(media_export_target PRIVATE ..)
target_compile_definitions(media_export_target PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_EXPORT_TARGETS_PATH="${CMAKE_SOURCE_DIR}/assets/export/ExportTargets.txt"
    AE_EXPORT_STRINGS_PATH="${CMAKE_SOURCE_DIR}/src/ctrl/ExportTargetStrings.h"
)
target_link_libraries(media_export_target PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Xml
    media
    Catch2::Catch2
)

# Its own TIMEOUT: measured 36.8/36.8/36.8 s in Debug under ctest (three full suite runs,
# 2026-12-07), 3.7x the 10 s headless budget for the reason above; a standalone run of the
# same binary measures 33-37 s depending on what else is on the machine. 80 s is 2.2x that and
# 1.6x the 50.1 s it measures in the documented `-j4` run (three other gates share the machine,
# 2026-12-07), so a stalled encoder is still caught, and the class default (20 s) cannot hold it.
set_tests_properties(media_export_target PROPERTIES TIMEOUT 80)
# (Warning flags come from the directory-wide ae_enable_warnings() call at the
# top of this file; this target used to set -Wall -Wextra on its own, from when
# it was the only target that had them.)

# The export engine's own gates: the output transaction, the four writers, the
# job lifecycle (with a fake renderer/sink, so no GL or codec is needed), the
# audio timeline, and the fit controller as a stage. One target per concern, as
# the refactor plan names them. Each is its own ctest entry, so a failure names
# the concern.

ae_test_binary(headless export_output FRAMEWORK QtTest export_output.cpp)
target_include_directories(export_output PRIVATE ..)
target_compile_definitions(export_output PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_output PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml)

ae_test_binary(headless gif_quality FRAMEWORK QtTest gif_quality.cpp)
target_include_directories(gif_quality PRIVATE .. ../src)
target_compile_definitions(gif_quality PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(gif_quality PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    media)

# The encoder's Advanced controls, verified against the FILE (ffprobe + the
# decoded luma plane), not against the option dictionary.
ae_test_binary(unit video_encoder_controls FRAMEWORK Catch2 video_encoder_controls.cpp
    ../src/ctrl/export/EncoderOptions.cpp ../src/ctrl/export/EncoderOptions.h)
target_include_directories(video_encoder_controls PRIVATE .. ../src)
target_compile_definitions(video_encoder_controls PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(video_encoder_controls PRIVATE
    Qt6::Core Qt6::Gui
    media
    Catch2::Catch2)

ae_test_binary(headless export_sink FRAMEWORK QtTest export_sink.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(export_sink PRIVATE ..)
target_compile_definitions(export_sink PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_sink PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml)

ae_test_binary(headless export_job FRAMEWORK QtTest export_job.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(export_job PRIVATE ..)
target_compile_definitions(export_job PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_job PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml)

# Independent acceptance slice for the core formats kept regardless of product
# calls: every artifact is inspected by external ffprobe/ffmpeg/ImageMagick,
# not only by the exporter's own planner/verifier. Tiny synthetic frames, real
# sinks/encoders, no GL and no window; external tool absence fails the gate.
ae_test_binary(headless export_acceptance FRAMEWORK QtTest
    export_acceptance.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(export_acceptance PRIVATE .. ../src)
target_compile_definitions(export_acceptance PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_acceptance PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml)

# The English numerus catalog: the source language's plural table is what makes
# "%n frame(s)" read "1 frame", and it is the fallback for a system language with
# no catalog. Loads the SAME :/i18n file the app loads.
ae_test_binary(unit export_i18n FRAMEWORK Catch2 export_i18n.cpp)
target_include_directories(export_i18n PRIVATE ..)
target_compile_definitions(export_i18n PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_i18n PRIVATE Qt6::Core Catch2::Catch2)
qt_add_resources(export_i18n "translations"
    PREFIX "/i18n"
    BASE "${PROJECT_BINARY_DIR}/src/gui"
    FILES
        ${PROJECT_BINARY_DIR}/src/gui/translation_en.qm
)

# Its own TIMEOUT: measured 2.07/2.10/2.10 s in Debug: 1.05x the unit budget (real encodes).
# 10 s is 4.8x the measurement alone; 3.3 s at `-j4` and 6.4 s at `-j8`, and 10.73 s (killed) at
# `-j20` - the same parallel-width dependence export_form has.
set_tests_properties(video_encoder_controls PROPERTIES TIMEOUT 10)
add_dependencies(export_i18n release_translations)

# The queue's item lifecycle on every machine: with no share context the same job
# runs inline, and "one at a time, one result per item, in order" is still true.
# The worker path itself is gated by media_exporter_e2e §14, where a viewport
# context exists.
ae_test_binary(unit export_queue FRAMEWORK QtTest
    export_queue.cpp
    ../src/gui/export/ExportQueue.cpp
    ../src/gui/export/ExportQueueModel.cpp
    ../src/gui/export/ExportFormModel.cpp
    ../src/gui/export/ExportSummary.cpp
    ../src/gui/export/ExportHistoryModel.cpp
    ../src/gui/export/ExportJobController.cpp)
target_include_directories(export_queue PRIVATE .. ../src ../src/gui)
target_compile_definitions(export_queue PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_queue PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    Qt6::Qml Qt6::Quick
    media cmnd core ctrl gl img thr util pugixml)

# The Exports record: what was written, in what state, and that it survives a
# restart. A GUI model with no GL and no widgets, so it links the two sources its
# rows are built from rather than the application.
ae_test_binary(unit export_history FRAMEWORK Catch2
    export_history.cpp
    ../src/gui/export/ExportHistoryModel.cpp
    ../src/ctrl/export/ExportTypes.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp)
target_include_directories(export_history PRIVATE .. ../src/gui)
target_compile_definitions(export_history PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_history PRIVATE
    Qt6::Core Qt6::Gui Qt6::Xml Qt6::Svg
    media Catch2::Catch2)

# The Exports dock's SCENE: the row keeps its hover while the pointer is on one of
# its own actions, "Open destination folder" makes the freedesktop FileManager1
# call that SELECTS the file (with the folder as its fallback), the export log is
# the row's context menu instead of its first button, a successful row says
# nothing, and the header is the export verb rather than a record count.
#
# harness: QTEST_MAIN — the contract is hover ink and a click on a row's action, so
# it needs a real QQuickWindow; the platform is offscreen (no display, no GL). The
# two side effects are recorded through production seams, so the gate needs neither
# a file manager nor a session bus and never launches anything.
ae_test_binary(headless exports_panel
    exports_panel.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/export/ExportHistoryModel.cpp
    ../src/gui/export/FileManagerReveal.cpp
    ../src/ctrl/export/ExportTypes.cpp
    ../src/ctrl/ExportTarget.cpp
    ../src/ctrl/export/EncoderOptions.cpp)
target_include_directories(exports_panel PRIVATE .. ../src ../src/gui)
target_compile_definitions(exports_panel PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    # The same answer the application gets (see the top-level CMakeLists): with no
    # QtDBus, FileManagerReveal's primary path is compiled out and only the folder
    # fallback exists, which is what the gate's fake exercises either way.
    AE_HAVE_DBUS=${AE_HAVE_DBUS})
target_link_libraries(exports_panel PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml Qt6::Svg
    Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Test
    ${AE_DBUS_LIBRARIES}
    media)

ae_test_binary(unit export_audio FRAMEWORK Catch2 export_audio.cpp)
target_include_directories(export_audio PRIVATE ..)
target_compile_definitions(export_audio PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_audio PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml Catch2::Catch2)

ae_test_binary(headless export_cap FRAMEWORK QtTest export_cap.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(export_cap PRIVATE ..)
target_compile_definitions(export_cap PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE)
target_link_libraries(export_cap PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml)

# THE APPLICATION QUITS CLEANLY. A spawned app, closed through the window manager's
# own WM_DELETE_WINDOW, must exit 0 and finish Main.cpp's teardown. The defect it guards
# is a DESTRUCTION-ORDER one (gui::ToolWidget reads MainWindow's ViaPoint member, which
# members destroy before the QWidget child sweep), so only a real quit can see it - the
# probe that found it was never registered. Needs the display and the application
# binary, hence class e2e and the build dependency below.
#
# The window manager's close is sent as an X11 ClientMessage on WM_PROTOCOLS: openbox
# cannot BE the window manager on the display the suite provides (sway's Xwayland
# integration owns the X11 root; measured 2026-12-09, no _NET_SUPPORTING_WM_CHECK for
# 80 s on a fresh display). The message is the one Xwayland's window manager sends when
# the compositor closes an X11 client, and the app-side path is identical. See the note
# above the file's gate for what is asserted.
find_package(X11 QUIET)
if(TARGET X11::X11)
    ae_test_binary(e2e app_quit_clean FRAMEWORK QtTest app_quit_clean.cpp)
    add_dependencies(app_quit_clean AnimeEffects)
    target_include_directories(app_quit_clean PRIVATE .. ../src)
    target_compile_definitions(app_quit_clean PRIVATE
        AE_MAJOR_VERSION=1
        AE_MINOR_VERSION=7
        AE_MICRO_VERSION=1
        USE_GL_CORE_PROFILE
        AE_APP_BINARY="$<TARGET_FILE:AnimeEffects>"
    )
    target_link_libraries(app_quit_clean PRIVATE
        Qt6::Core Qt6::Test X11::X11)
endif()

# End-to-end export harness: offscreen (GL via a QOpenGLWidget) render of a real
# project -> ExportJob -> real files, verified with ffprobe/QImage. This is the
# end-to-end gate for the export engine (the unit suites drive it with fakes).
# It NEEDS a project on the command line (it prints usage and exits 2 without one),
# so its ctest entry names the committed fixture - the same argument the old script
# passed to every GL-branch target. AE_E2E_PROJECT was that branch's override; as a
# ctest entry the command line is fixed, so pass a real .anie by running the binary
# directly instead.
ae_test_binary(e2e media_exporter_e2e FRAMEWORK QtTest media_exporter_e2e.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    # The GUI's own queue, so the worker path (shared context, thread-local
    # gl::Global, queued result) is gated against a real project, not a model.
    ${CMAKE_SOURCE_DIR}/src/gui/export/ExportQueue.cpp
    ${CMAKE_SOURCE_DIR}/src/gui/export/ExportPreview.cpp
    ARGS tests/fixtures/e2e_stage.png
)
target_include_directories(media_exporter_e2e PRIVATE ..)
target_compile_definitions(media_exporter_e2e PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(media_exporter_e2e PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml
)

# Portable export-worker gate: the preview and queue workers on an independent GL
# context with a pageable project, decoded with QImage (no POSIX shell), so the
# Windows WGL worker path is covered too. See export_worker.cpp.
ae_test_binary(display export_worker FRAMEWORK QtTest export_worker.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
    ${CMAKE_SOURCE_DIR}/src/gui/export/ExportQueue.cpp
    ${CMAKE_SOURCE_DIR}/src/gui/export/ExportPreview.cpp
)
target_include_directories(export_worker PRIVATE .. ../src ../src/gui)
target_compile_definitions(export_worker PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(export_worker PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml
)

# Regression test for the encoder open-time fallback (src/ctrl/Exporter.cpp): a
# hardware encoder that passes the small capability probe can still be refused at
# the real resolution/option set, and the export must step down to the same family's
# software encoder instead of aborting. The test makes nvenc fail device-independently
# by handing it an option only libx264 knows, so it stays red on a box that has working
# NVENC. See export_encoder_fallback.cpp.
ae_test_binary(display export_encoder_fallback FRAMEWORK QtTest export_encoder_fallback.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(export_encoder_fallback PRIVATE ..)
target_compile_definitions(export_encoder_fallback PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(export_encoder_fallback PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    media cmnd core ctrl gl img thr util pugixml
)

# Regression test for the PSD layer identity defects (src/img/PSDFormat.h,
# Util.cpp, ResourceData, ResourceNode, core/ImageKey.cpp; the reader they were
# found through was src/img/PSDReader.cpp, now replaced by psd-core):
# identity was the display name, the lazy loader captured a pointer into a
# stack-owned PSDFormat, and JSON resolution took the LAST matching tree. Drives
# the real psd-core import and loader through a crafted PSD. See psd_layer_identity.cpp.
ae_test_binary(display psd_layer_identity FRAMEWORK QtTest psd_layer_identity.cpp
    # The importer constructs core::LayerNode, whose MeshTransformer reads
    # :/shaders/MeshTransformVert.glsl (and whose shaders are then compiled), so
    # the loader cases need the embedded assets exactly like `roundtrip` above.
    # Without the resource the harness aborts on the first imported layer.
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(psd_layer_identity PRIVATE ..)
target_compile_definitions(psd_layer_identity PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(psd_layer_identity PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Contract test for the PSD live-link safety rules (src/gui/res/res_ResourceUpdater.cpp,
# src/gui/ResourceTreeWidget.cpp, src/core/ImageKeyUpdater.cpp, src/util/IDSolver.h):
# a relink had to be transactional (the failure paths returned out of a ScopedMacro
# whose destructor committed half a batch), forceReload compared the live tree with
# itself and then freed it, a layer missing from the source was silently kept or
# dropped, a name-colliding rename re-pointed one layer's content onto another's
# live node, and the file watcher ignored which file changed while accumulating a
# handler per watch cycle. Headless: QApplication, no GL. See psd_relink_safety.cpp.
ae_test_binary(headless psd_relink_safety FRAMEWORK QtTest psd_relink_safety.cpp
    ../src/gui/ResourceTreeWidget.cpp
    ../src/gui/ThumbnailCache.cpp
    ../src/gui/ProjectHook.cpp
    # ViaPoint::pushLog / pushCommandLog dispatch to the concrete log view, so this
    # target links the real one (its own ViaPoint subclass overrides pushLog, but
    # ViaPoint's body - and the vtable that names it - still needs the symbol).
    ../src/gui/CommandLogView.cpp
    ../src/gui/CommandLogView.h
    ../src/gui/ViaPoint.cpp
    ../src/gui/EasyDialog.cpp
    # The real ResourceDialog, not a stub: ViaPoint::requireOneResource's modal
    # picker needs its vtable and moc key functions. AssetsWidget supplies the
    # method res_Notifier calls after a file-path change.
    ../src/gui/ResourceDialog.cpp
    ../src/gui/AssetsWidget.cpp
    ../src/gui/res/res_ResourceUpdater.cpp
    ../src/gui/res/res_Item.cpp
    ../src/gui/res/res_Notifier.cpp)
target_include_directories(psd_relink_safety PRIVATE .. ../src ../src/gui)
target_compile_definitions(psd_relink_safety PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(psd_relink_safety PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
    # gui/MainWindow.h names the key path (command-core) and ViaPoint holds its
    # pointer; the delivery itself is stubbed here (no window is built).
    command-core::command-core
)

# Contract test for the animation graph's value model: ctrl::graph::Channel,
# ctrl::graph::Curve and ctrl::graph::Scaler (src/ctrl/graph). The sampler is
# compared against the real core::TimeKeyBlender over a real core::TimeLine and
# read out of the same core::TimeKeyExpans the renderer reads, so the graph can
# only pass by drawing what playback evaluates. Headless: no widgets, no GL, no
# .anie fixture, no extra source files (the one property that needs a GL
# context, the image-offset staircase, reports itself as a skip). See
# graph_curve.cpp.
ae_test_binary(headless graph_curve FRAMEWORK QtTest graph_curve.cpp)
target_include_directories(graph_curve PRIVATE ..)
target_compile_definitions(graph_curve PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(graph_curve PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The frame axis' zoom ladder: the two limits it used to have (1 and 16 px/frame) are gone, its
# inverse rounds to the sparsest rung that fits, and the tick stride the ruler and the panel
# iterate with never skips a drawn tick. Headless: the scaler and Qt6::Core only.
ae_test_binary(unit time_scaler FRAMEWORK Catch2 time_scaler.cpp)
target_include_directories(time_scaler PRIVATE ..)
target_compile_definitions(time_scaler PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
target_link_libraries(time_scaler PRIVATE
    Qt6::Core ctrl util
 Catch2::Catch2)

# Proportional keys: stable ids/state and the atomic multi-key batch move at the
# core::TimeLine layer. Headless QApplication only; no widgets, no GL.
ae_test_binary(headless timekey_proportional FRAMEWORK QtTest timekey_proportional.cpp)
target_include_directories(timekey_proportional PRIVATE ..)
target_compile_definitions(timekey_proportional PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
target_link_libraries(timekey_proportional PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core gl img thr util pugixml
)

# Proportional keys: the stored-weight solver (bounds, rebase, drift-free
# projection) and the value reflow, over a real core::TimeLine. Headless.
ae_test_binary(headless proportional_keys FRAMEWORK QtTest proportional_keys.cpp)
target_include_directories(proportional_keys PRIVATE ..)
target_compile_definitions(proportional_keys PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(proportional_keys PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# ---------------------------------------------------------------------------
# THE PANEL'S PIXEL CONTRACT (tests/graph_panel_pixels.cpp): gui::drawPanel through the
# SHIPPING host - a QCanvasPainterWidget painted by gui::ink::InkCanvas - with its own
# 400x320 frame read back by grabFramebuffer(). It asserts the pixels the model's geometry
# promises, including the INVERSE assertion that a plot area holding no geometry is left
# untouched ("no background, no grid" in pixels), and runs the same models through
# InkQPainter for the two-backend parity block. Needs a window system with a real GL
# implementation: it is a `display` ctest entry (headless-x.sh, real device; RESOURCE_LOCK
# ae_display) or runs under scripts/gui/gpu_headless.sh.
#
# There is no `gui` library to link against - the application target compiles these files
# itself - so the panel's own units come along as sources.
# ---------------------------------------------------------------------------
ae_test_binary(display graph_panel_pixels FRAMEWORK QtTest graph_panel_pixels.cpp
    ../src/gui/GraphPanelFrame.cpp
    ../src/gui/GraphPanelModel.cpp
    ../src/gui/InkQPainter.cpp
    ../src/gui/InkCanvas.cpp
    ../src/gui/FrameRuler.cpp
    ../src/gui/PanelA11y.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(graph_panel_pixels PRIVATE .. ../src)
target_compile_definitions(graph_panel_pixels PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_CANVAS_PAINTER=1
)
target_link_libraries(graph_panel_pixels PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia Qt6::CanvasPainter
    cmnd core ctrl gl img thr util pugixml
)

# The accessibility bridge for the panel's framebuffer-drawn content: pure QAccessible over
# a plain item model, and the live AT-SPI dump (scripts/gui/probe_graph_overlay.sh) is what
# finally checks it against a screen reader's view. See PanelA11y.h.
ae_test_binary(headless panel_a11y FRAMEWORK QtTest panel_a11y.cpp
    ../src/gui/PanelA11y.cpp)
target_include_directories(panel_a11y PRIVATE .. ../src)
target_compile_definitions(panel_a11y PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(panel_a11y PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
)

# The timeline's pixel contract for the row tint, the key fill/ring, the lane
# label's ink and the pill's column. Drives the real ctrl::TimeLineEditor::render
# into an offscreen QImage - no GL, no window - and reads its geometry off the
# editor's own public mapping, so a change to the scale cannot silently move it.
# Compiles theme::TimeLine directly because ctrl's renderer names that class and
# leaves its symbols unresolved (the same reason graph_panel_model compiles
# theme::Graph). See timeline_visuals.cpp.

# THE FRAME RULER'S CONTRACT: the one model both rulers read (src/gui/FrameRuler.h).
# It drives the real ctrl::TimeLineEditor through the shared builder and painter into an
# offscreen QImage, and pins the tick tiers, the boundary/merged labels, the one-frame
# range publishing none, the playhead's column, the playback window's geometry and the
# two signed-off rules (clip-never-shift, and the project range as the formatter's
# basis). No GL, no widget. See frame_ruler.cpp.
ae_test_binary(headless frame_ruler FRAMEWORK QtTest frame_ruler.cpp
    ../src/gui/FrameRuler.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(frame_ruler PRIVATE .. ../src)
target_compile_definitions(frame_ruler PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(frame_ruler PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Timeline ruler scrubbing at the frame range's ends: with free out-of-range
# navigation and a sub-pixel zoom rate, boundary ticks must still map to their
# exact frames (and an overshoot just past the range snaps back) while interior
# frames keep their own pixels and far outside stays free. Drives the real
# ctrl::TimeLineEditor cursor gesture; headless QApplication, no GL.
ae_test_binary(headless timeline_scrub FRAMEWORK QtTest timeline_scrub.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(timeline_scrub PRIVATE .. ../src)
target_compile_definitions(timeline_scrub PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(timeline_scrub PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

ae_test_binary(headless timeline_visuals FRAMEWORK QtTest timeline_visuals.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(timeline_visuals PRIVATE .. ../src)
target_compile_definitions(timeline_visuals PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(timeline_visuals PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The panel model: what the overlay draws, as engine-neutral geometry computed from
# ctrl::GraphEditor - and, crucially, asserted CONSISTENT with the editor's own
# panelRect/scale, because a model that computed its own rects would silently
# desync the pixels from the hit-test. Compiles theme::Graph for the same reason
# graph_drag does. See graph_panel_model.cpp.
ae_test_binary(headless graph_panel_model FRAMEWORK QtTest graph_panel_model.cpp
    ../src/gui/GraphPanelModel.cpp
    ../src/gui/FrameRuler.cpp
    ../src/gui/theme/Graph.cpp
    # The model now reaches the timeline renderer's theme through the shared easing
    # rewrite path; theme::TimeLine is a leaf, so it is linked rather than stubbed.
    ../src/gui/theme/TimeLine.cpp
    # Section 17 of the test paints the APPLICATION'S scroll bar: gui::AppStyle's
    # CC_ScrollBar into a transparent QImage, so the pill the style draws is measured
    # against the same ctrl::graph::scrollBar::pill the panel's lanes draw from.
    # AppStyle.cpp names theme::iconDir() for the tree branch caret, hence Icons.cpp.
    ../src/gui/AppStyle.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(graph_panel_model PRIVATE .. ../src/gui)
target_compile_definitions(graph_panel_model PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(graph_panel_model PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Contract test for the animation graph's EDIT path (ctrl::GraphEditor): one
# handle drag must be exactly ONE undo step, and it must edit the grabbed key's
# own util::Easing::Param. Drives the real editor with synthetic
# core::AbstractCursor frames and proves the command count by undo/redo rather
# than by inspection. Headless: offscreen, no GL, no .anie. Compiles the real
# theme::Graph because GraphEditor names it and the ctrl library leaves that
# symbol unresolved - the same reason the timeline tests compile
# theme/TimeLine.cpp. gui/CanvasMover.cpp is here for the wheel's DIRECTION:
# the panel's notch must move the same way as the canvas', and comparing against
# the real mover is the only way that stays true (see graph_drag's section 0b-ii;
# ../src is on the include path for the gui/ header, which `ctrl` does not export).
ae_test_binary(headless graph_drag FRAMEWORK QtTest graph_drag.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/CanvasMover.cpp)
target_include_directories(graph_drag PRIVATE .. ../src)
target_compile_definitions(graph_drag PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(graph_drag PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# The panel's pixels used to be pinned here, by driving the raster QPainter
# renderer (ctrl::graph::Renderer) into a QImage. That renderer is gone: the panel
# is drawn by gui::drawPanel on its shipping Canvas Painter host, and its pixel contract
# lives in tests/graph_panel_pixels.cpp, which reads the host's own frame and asserts the
# same primitives - plus the inverse assertion that an area with no geometry in it is
# untouched, which no test of the painter path could make.

# The image-offset channel's step-hold, in the one environment where it can be
# observed: constructing a core::ImageKey binds a GL buffer for its GridMesh, so
# tests/graph_curve.cpp (headless, offscreen) has to report that section as a
# skip. This test creates a context and asserts the staircase for real - the
# offset holds the last preceding key's value across the whole span, with no
# trace of the Custom easing the first key carries. A `display` gate: real device
# through headless-x.sh.
ae_test_binary(display graph_image_step FRAMEWORK QtTest graph_image_step.cpp)
target_include_directories(graph_image_step PRIVATE ..)
target_compile_definitions(graph_image_step PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(graph_image_step PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# GUARD test for the paint engine that draws every viewport overlay
# (ctrl::PainterHandle -> GLCorePaintEngine in a USE_GL_CORE_PROFILE build). It
# drives the real ctrl::PainterHandle into its OWN offscreen framebuffer and
# counts pixels per probe, so the engine's ACTUAL primitive subset is pinned
# rather than assumed: the primitives the gizmos and the graph panel rely on must
# paint, and two silent traps must keep behaving as documented - a QPainterPath
# paints nothing (drawPath is `{ (void)aPath; }`), and a text draw with no brush
# scheduled paints nothing (pushDrawCommand drops usePen=false draws unless a
# brush is scheduled). Both cost real defects on 2026-10-12; see the measured
# notes in AGENTS.md. It reads its own FBO with glReadPixels, never
# QOpenGLWidget::grabFramebuffer() (which re-enters Qt's render and invalidates
# the buffer). Needs a real GL context, so it runs on a device X server (headless-x.sh;
# see the GL branch
# as a `display` ctest entry). assets.qrc is embedded for the engine's shaders.
ae_test_binary(display overlay_engine_primitives FRAMEWORK QtTest overlay_engine_primitives.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(overlay_engine_primitives PRIVATE ..)
target_compile_definitions(overlay_engine_primitives PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(overlay_engine_primitives PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Regression test for removing an asset that layers still use
# (core::ObjectTree::findNodesUsingResource, ctrl::tree::appendDeleteNodes,
# gui::res::ResourceUpdater::remove): the removal used to be refused outright when
# any layer rendered from the asset. It now deletes those layers in the same undo
# step, so the search must walk the asset's whole subtree, the resource must be
# released before its tree is removed, and ONE undo must restore both the asset and
# its layers IN ORDER. Builds the real object tree and asset tree and drives the
# real removal; needs a GL context for core::LayerNode's default ImageKey, so it
# runs on a real device through headless-x.sh (cf. psd_layer_identity). See
# asset_remove_layers.cpp.
#
# It builds no tree VIEW at all any more: the layer deletions are DOCUMENT commands
# (ctrl/TreeActions.h), and the QML tree derives its rows from the document, so there is
# no view state to keep in step - which is why the host source is not in this list.
ae_test_binary(display asset_remove_layers FRAMEWORK QtTest asset_remove_layers.cpp
    ../src/gui/GUIResources.cpp
    ../src/gui/AppStyle.cpp
    ../src/gui/ProjectHook.cpp
    # ViaPoint's log dispatch goes through the concrete view (see psd_relink_safety).
    ../src/gui/CommandLogView.cpp
    ../src/gui/CommandLogView.h
    ../src/gui/ViaPoint.cpp
    ../src/gui/EasyDialog.cpp
    ../src/gui/ResourceDialog.cpp
    ../src/gui/AssetsWidget.cpp
    ../src/gui/ResourceTreeWidget.cpp
    ../src/gui/ThumbnailCache.cpp
    ../src/gui/res/res_ResourceUpdater.cpp
    ../src/gui/res/res_Item.cpp
    ../src/gui/res/res_Notifier.cpp
    ../src/gui/theme/Theme.cpp
    ../src/gui/theme/Icons.cpp
    ../src/gui/theme/TimeLine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc)
target_include_directories(asset_remove_layers PRIVATE .. ../src ../src/gui)
target_compile_definitions(asset_remove_layers PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(asset_remove_layers PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
    # gui/MainWindow.h names the key path (command-core) and ViaPoint holds its
    # pointer; the delivery itself is stubbed here (no window is built).
    command-core::command-core
)

# THE CANVAS PAINTER RULER'S PARITY GATE: one model painted by QPainter and by Canvas
# Painter, compared pixel by pixel (text coverage is reported separately - two glyph
# rasterizers never agree). QA: only built when the Qt in use provides the module AND is
# 6.12+, which the default Fedora 6.11.2 toolchain is not. See frame_ruler_canvas.cpp.
ae_test_binary(display frame_ruler_canvas FRAMEWORK QtTest frame_ruler_canvas.cpp
    ../src/gui/FrameRuler.cpp
    ../src/gui/FrameRulerCanvas.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(frame_ruler_canvas PRIVATE .. ../src)
target_compile_definitions(frame_ruler_canvas PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(frame_ruler_canvas PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    Qt6::CanvasPainter
    cmnd core ctrl gl img thr util pugixml
)

# THE CANVAS PAINTER BODY'S PARITY GATE (Qt >= 6.12 + AE_CANVAS_PAINTER only).
# NOT PASSING YET: 268 of 76,800 px differ in the "geometry" class - see AGENTS.md ("the body's
# Canvas port is SHORT"). Registered so the remaining gap has a number to close.
ae_test_binary(display time_body_canvas FRAMEWORK QtTest time_body_canvas.cpp
    ../src/gui/TimeBodyCanvas.cpp
    ../src/gui/InkCanvas.cpp
    ../src/gui/theme/TimeLine.cpp)
target_include_directories(time_body_canvas PRIVATE .. ../src)
target_compile_definitions(time_body_canvas PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1 USE_GL_CORE_PROFILE
    AE_CANVAS_PAINTER=1)
target_link_libraries(time_body_canvas PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia Qt6::CanvasPainter
    cmnd core ctrl gl img thr util pugixml)

# THE COMMAND LOG'S CONTRACT (src/gui/CommandLogView.{h,cpp}): badges instead of the
# old "Undone : X" strings, and - the load-bearing half - a selection that still
# crosses entries, so the clipboard gets the whole log as plain text. Compiles the
# real view and the real theme tokens; headless, no GL. See command_log.cpp.
ae_test_binary(headless command_log FRAMEWORK QtTest command_log.cpp
    ../src/gui/CommandLogView.cpp
    ../src/gui/CommandLogView.h)
target_include_directories(command_log PRIVATE .. ../src)
target_link_libraries(command_log PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)

# MIPMAP VERIFICATION GATE (tests/verify_mipmap.cpp, README beside it): the layer texture's mip
# chain against an analytic CPU reference, and the production render path that consumes it. Four
# suites: M1 (the chain is the premultiplied box, with the straight chain as the positive control),
# M2 (the production ImageKey texture is the CONTENT's own size and its levels are the area average
# of the premultiplied content), M18 (every level, every size, odd sides included, plus the raw
# driver chain as the mutation control) and M3 (a minified layer renders source*coverage, and a
# 1-texel checkerboard at 1:1 comes back at full contrast, which is the texel-phase/UV check). The
# other fourteen suites are the paged path's own contracts (V1, P1/P2, CL1, MX1/MX3, MA1, AM1, FM1,
# DR1, DF1); the probe's SUITES header lists them.
#
# It is a registered target rather than a hand-rolled script because tools/verify_blur rotted into not
# compiling at all when nothing kept building it. Needs a real GL context, so it is a `display` ctest
# entry (headless-x.sh; measured 2026-12-06: the offscreen plugin has no QOpenGLWidget at all) - the same
# binary still runs with QT_QPA_PLATFORM=offscreen by hand; exit code 0 = pass, 1 = test failures,
# 2 = GL bootstrap failure. assets.qrc is embedded because core::LayerNode compiles its shaders from
# :/shaders. The source lives in tests/ rather than tools/ for one mechanical reason: R11's budget
# exception is read from the first 40 lines of the gate's source, and the checker finds that source
# as tests/<ctest name>.cpp (tests/psd_parity.cpp and its golden/ directory are the same shape).
ae_test_binary(display verify_mipmap FRAMEWORK QtTest
    verify_mipmap.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(verify_mipmap PRIVATE ..)
target_compile_definitions(verify_mipmap PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(verify_mipmap PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Its own TIMEOUT and a STATED BUDGET EXCEPTION (R11). MEASURED 2026-12-08 on this tree: 26.9 s as a
# ctest entry (ctest --output-junit) and 26.7 s standalone on an Xvfb software server, against the 10 s
# `display` budget - which the gate's first 40 lines declare, because the cost is coverage and not
# waste, and a 3x cut means deleting contracts. Profile of the 18 suites (temporary per-suite timer,
# 24.2 s of work + 2.5 s of process/GL bootstrap): V1 5.29 s, MX1 3.68 s, DF1 2.79 s, M18 2.67 s,
# FM1 2.24 s, AM1 1.99 s, DR1 1.87 s, CL1 1.57 s, M3 1.39 s, MX2 1.00 s, MA1 0.87 s, P1/P2 0.31 s,
# MX4 0.23 s, MX3 0.06 s, M2 0.02 s, M1 0.12 s, M4 0.05 s, and nothing is shared between them -
# each is a paged path against its own full-resolution control or a CPU reference against the GPU
# chain, at sizes its contract names. Measured 31.0/31.2/31.0 s on 2026-12-07 and 39.7 s in the
# documented `-j4` run, so the number tracks how much else the machine is doing. What was tried and
# rejected: one process per subsystem (the bootstrap above is 2.5 s each, so three entries cost more
# in total), a software-GL-only label (it already runs on llvmpipe: it is a `display` entry), and
# shrinking the 320x320 render sizes (the pixel contracts are the gate). 90 s is 2.9x the measurement.
set_tests_properties(verify_mipmap PROPERTIES TIMEOUT 90)

# THE PSD IMPORT PARITY HARNESS (tests/psd_parity.cpp): what the importer does
# with every PSD/PSB in the consumer checkouts' corpus - the object tree, the
# resource tree, the layer images, the masks, the warnings - compared per file
# against the FROZEN record of the deleted hand-written reader under
# tests/psd_parity/golden/. The corpus is NOT in this repository (see
# tests/psd_parity/corpus.json); with no arguments it checks the AE-owned files
# and reports which other roots are absent, so it is a gate for what is present
# and never a false green. assets.qrc is embedded because core::LayerNode
# compiles its shaders from :/shaders, and a 4x4 QOpenGLWidget provides the
# context core::ImageKey's mesh binds.
#
# ONE project for the run, reset between files (the file's header has the
# measurement): a fresh core::Project per file rebuilt its ShaderHolder, and the
# first image of each project compiled the three mesh-transform programs - 464 ms
# of a 465 ms 64x64 import, paid 19 times. The import count, the goldens and every
# field compared are unchanged.
ae_test_binary(display psd_parity FRAMEWORK QtTest psd_parity.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(psd_parity PRIVATE ..)
target_compile_definitions(psd_parity PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(psd_parity PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets Qt6::Test
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# Measured 6.47 s as a ctest entry on 2026-12-08 (14.2 s before the one-project reset above; 11.6 s
# of that was 19 imports, 8.5 s of which were the same three program builds). It is INSIDE the 10 s
# display budget now, so it carries the class TIMEOUT from ae_test_binary() and no budget exception:
# what is left is 19 real imports (2.2 s of them the 4 MB assets/sample.psd, 0.4-0.8 s each of the
# rest, no file decoded twice), the snapshot JSON and a 2.5 s QApplication + GL bootstrap. Bringing
# an import under 0.4 s is the importer's own work, not this harness's.

# MIPMAP POLICY RESEARCH HARNESS (tools/mip_compare): how far each alternative to the reach-back
# rule in gl::Texture::mipSourceLevel drifts from the exact area average of the premultiplied
# content. It is registered here for the same reason verify_mipmap is - a tool nothing compiles
# rots - but it is a TOOL, not a gate: it needs a sample image and an output directory, and it
# writes a PNG per level per policy, so it is declared `tool` and never registered with ctest.
# Run it by hand:
#   ./build/tests/Debug/mip_compare art.png /tmp/mip-out
# No GL context is needed (the reference is CPU arithmetic), so it runs headless as-is.
ae_test_binary(tool mip_compare
    ../tools/mip_compare/mip_compare.cpp
)
target_include_directories(mip_compare PRIVATE ..)
target_compile_definitions(mip_compare PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
)
# img (img::readPsd for the flattened PSD composite) is the only project library needed; it
# brings util, pugixml and the rest of its Qt interface along.
target_link_libraries(mip_compare PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    img util pugixml
)

# DEVELOPMENT RENDER HARNESS (tools/render_probe): renders selected frames of a real .anie
# offscreen through the viewport's own path (ctrl::Driver::renderGL plus the production
# ClippingFrame/FilterFrame/DestinationTexturizer triple) and writes one PNG per frame. It exists
# because live playback and AE_FRAMEBUFFER_DUMP cannot give a deterministic frame on this project:
# a software-GL run drops animation frames, so motion artifacts vanish.
#
# It is registered here for the same reason verify_mipmap and mip_compare are - a tool nothing
# compiles rots - but it is a TOOL, not a gate: it needs a caller-supplied project and an output
# directory, and with no arguments it only prints usage and exits 2, so it is declared `tool` and
# never registered with ctest. Run it by hand:
#   QT_QPA_PLATFORM=offscreen ./build/tests/Debug/render_probe \
#       --project /tmp/ae-mid.anie --out /tmp/render-probe --size 603x679 --frames 0..0 --metrics
# assets.qrc is embedded because core::LayerNode compiles its shaders from :/shaders.
ae_test_binary(tool render_probe
    ../tools/render_probe/render_probe.cpp
    ../src/gui/theme/TimeLine.cpp   # ctrl's renderer links against theme::TimeLine
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(render_probe PRIVATE ..)
target_compile_definitions(render_probe PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(render_probe PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# THE QML DOCK'S MODEL: the split/group tree, tabs, sashes, slot toggles, drop
# targets and the persisted form. Widget-free and window-free: the scene and the
# native host tests both trust the rectangles this one computes. See dock_layout.cpp.
ae_test_binary(unit dock_layout FRAMEWORK Catch2
    dock_layout.cpp
    ../src/gui/DockLayout.cpp ../src/gui/DockLayout.h
    ../src/gui/DockArea.h
    ../src/gui/DockMetrics.h
)
target_include_directories(dock_layout PRIVATE .. ../src)
target_compile_definitions(dock_layout PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    AE_GUI_SRC_DIR="${CMAKE_SOURCE_DIR}/src/gui"
)
target_link_libraries(dock_layout PRIVATE Qt6::Core Qt6::Gui Catch2::Catch2)

# THE QML DOCK'S SCENE, offscreen: the real DockHost.qml over the real model. It
# asserts every tab is an accessible page tab by name, a closed panel's tab
# leaves the scene, the drag preview/ghost appear at the model's rectangle and
# clear on cancel, and it writes the before/after screenshots the design note
# names (build/shots/dock-*.png). See dock_host_scene.cpp.
ae_test_binary(headless dock_host_scene FRAMEWORK QtTest
    dock_host_scene.cpp
    ../src/gui/DockLayout.cpp ../src/gui/DockLayout.h
    ../src/gui/DockArea.h
    ../src/gui/DockMetrics.h
    ../src/gui/qml/QmlTheme.cpp ../src/gui/qml/QmlTheme.h
    ../src/gui/qml/QmlFormAccessibility.cpp ../src/gui/qml/QmlFormAccessibility.h
    ../src/gui/theme/Icons.cpp ../src/gui/theme/Icons.h
)
target_include_directories(dock_host_scene PRIVATE .. ../src ../src/gui)
target_compile_definitions(dock_host_scene PRIVATE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_DOCK_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(dock_host_scene PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
    Qt6::Widgets Qt6::Test
)

# THE QML DOCK'S NATIVE HOST: real panel surfaces seated in the model's
# rectangles, no QDockWidget, the chrome mask letting content input through, the
# float/dock reparenting and a save/restore round trip. See dock_host_widget.cpp.
ae_test_binary(headless dock_host_widget FRAMEWORK QtTest
    dock_host_widget.cpp
    ../src/gui/DockHost.cpp ../src/gui/DockHost.h
    ../src/gui/DockLayout.cpp ../src/gui/DockLayout.h
    ../src/gui/DockFloatWindow.cpp ../src/gui/DockFloatWindow.h
    ../src/gui/DockArea.h
    ../src/gui/DockMetrics.h
    ../src/gui/QmlHost.h
    ../src/gui/LocaleFonts.cpp ../src/gui/LocaleFonts.h
    ../src/gui/qml/QmlTheme.cpp ../src/gui/qml/QmlTheme.h
    ../src/gui/qml/QmlFormAccessibility.cpp ../src/gui/qml/QmlFormAccessibility.h
    ../src/gui/theme/Icons.cpp ../src/gui/theme/Icons.h
)
target_include_directories(dock_host_widget PRIVATE .. ../src ../src/gui)
target_compile_definitions(dock_host_widget PRIVATE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_DOCK_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(dock_host_widget PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
    Qt6::Widgets Qt6::QuickWidgets Qt6::Test
)

# THE COPY CONTRACT (notes.md item 11): the rule Mica and Sunder follow, for
# AnimeEffects. No hover text that restates its label, no "Click to"/"This is ..."/
# "(default ...)" in copy, and no explainer PARAGRAPH in a dock panel - a sentence
# belongs in hover help and in the control's accessible description. A source scan
# reads every QML call site and the compiled widget tooltips; a live scene proves the
# shared rows really publish their tip to the accessibility tree (a screen reader
# cannot hover). See tooltip_copy.cpp.
ae_test_binary(headless tooltip_copy FRAMEWORK QtTest
    tooltip_copy.cpp
    ../src/gui/qml/QmlTheme.cpp
    ../src/gui/theme/Icons.cpp)
target_include_directories(tooltip_copy PRIVATE .. ../src ../src/gui)
target_compile_definitions(tooltip_copy PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
    AE_SRC_ROOT="${CMAKE_SOURCE_DIR}"
    AE_ICON_SRC="${CMAKE_SOURCE_DIR}/assets/icons"
)
target_link_libraries(tooltip_copy PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml
    Qt6::Qml Qt6::Quick Qt6::QuickControls2
)

# THE KEY PATH'S GATE (command-core migration, step A2): KeyCommandMap's table ->
# gui::CommandCatalogue's registry -> commandcore::Dispatcher -> the listener the
# invoker used to run. It asks what a user would notice: every shipped key still runs
# its command, Shift's symbol folds onto its key, a held key repeats only where the
# command allows it and only after the user's keyDelay, a text field and a dialog keep
# their keys (Qt's focus walk, not an invented heuristic), and the stored two-key form
# still fires. Widgets are needed for a QLineEdit, a QDialog and the stand-in window, so
# it runs offscreen with no display. See command_dispatch.cpp.
ae_test_binary(headless command_dispatch FRAMEWORK QtTest command_dispatch.cpp
    ../src/gui/CommandCatalogue.cpp
    ../src/gui/KeyCommandDelivery.cpp
    ../src/gui/KeyCommandMap.cpp
    ../src/gui/MenuCommandTable.cpp
    ../src/ctrl/KeyBinding.cpp)
target_include_directories(command_dispatch PRIVATE .. ../src ../src/gui)
target_compile_definitions(command_dispatch PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(command_dispatch PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    command-core::command-core
)

# THE MENU'S ID SPACE (command-core migration, step A3): every QML commandId literal
# names a catalogue command, every menu row's shortcut text is the dispatcher's
# EFFECTIVE chord (a two-key binding prints in the key table and has no chord - the
# control that tells the two sources apart), each row's catalogue category is the menu
# it sits in, the three commands a key and a menu row share are declared once, and a
# row runs its command exactly once through the registry. It reads HeaderBar.qml from
# the source tree, which is why it needs AE_QML_DIR. Widgets are needed only for
# KeyCommandMap's QWidget parent, so it runs offscreen. See command_menu_ids.cpp.
ae_test_binary(headless command_menu_ids FRAMEWORK QtTest command_menu_ids.cpp
    ../src/gui/CommandCatalogue.cpp
    ../src/gui/KeyCommandMap.cpp
    ../src/gui/MenuCommandTable.cpp
    ../src/gui/qml/MenuCommand.cpp
    ../src/ctrl/KeyBinding.cpp)
target_include_directories(command_menu_ids PRIVATE .. ../src ../src/gui)
target_compile_definitions(command_menu_ids PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
    AE_QML_DIR="${CMAKE_SOURCE_DIR}/src/gui/qml"
)
target_link_libraries(command_menu_ids PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    command-core::command-core
)

# THE COMMAND CATALOGUE'S COMPLETENESS GATE (command-core migration, step A1): the
# library's catalogue and gui::KeyCommandMap's table name the same commands, walked in
# both directions; every default chord is one commandcore::Chord::fromString parses
# and prints back; and a synthetic OLD [keybindings] INI travels through the store's
# LegacyImport and IdMigration with every entry applied under its new id or reported
# with the id it belonged to and the reason. Widgets are needed only for
# KeyCommandMap's QWidget parent, so it runs offscreen with no display. See
# command_catalogue.cpp.
ae_test_binary(headless command_catalogue FRAMEWORK QtTest command_catalogue.cpp
    ../src/gui/CommandCatalogue.cpp
    ../src/gui/KeyCommandMap.cpp
    ../src/gui/MenuCommandTable.cpp
    ../src/ctrl/KeyBinding.cpp)
target_include_directories(command_catalogue PRIVATE .. ../src ../src/gui)
target_compile_definitions(command_catalogue PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(command_catalogue PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    command-core::command-core
)

# A DRAW NEVER SAMPLES TEXTURE 0. A sampler naming a texture object that does not exist is an
# incomplete sampler in a core profile, and a driver resolving it through its own blit or upload
# path can fault on the null descriptor - measured 2026-12-07: `ffd_selection` took the amdgpu
# driver down (VM fault near page zero, `ring comp_1.2.1 timeout`) with no compute shader of ours
# in the stream. This gate pins the four answers: a refused upload keeps no GL name, the one layer
# sample decision refuses an absent chain and an empty page stack, the layer's own draw is SKIPPED
# (the frame is the bare backdrop, where the old path drew against an incomplete sampler), and
# gl::audit names the null once and is wired into the production passes. Headless: it makes its
# own offscreen core-profile context. See gl_sampler_audit.cpp.
ae_test_binary(headless gl_sampler_audit FRAMEWORK QtTest gl_sampler_audit.cpp
    ../src/gui/theme/Graph.cpp
    ../src/gui/theme/TimeLine.cpp
    ${CMAKE_SOURCE_DIR}/assets/assets.qrc
)
target_include_directories(gl_sampler_audit PRIVATE ..)
target_compile_definitions(gl_sampler_audit PRIVATE
    AE_MAJOR_VERSION=1
    AE_MINOR_VERSION=7
    AE_MICRO_VERSION=1
    USE_GL_CORE_PROFILE
)
target_link_libraries(gl_sampler_audit PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Widgets
    Qt6::Gui Qt6::OpenGL Qt6::OpenGLWidgets
    Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::Multimedia
    cmnd core ctrl gl img thr util pugixml
)

# ---------------------------------------------------------------------------
# THE SHARED UI KIT (`Anie.UI`, see the top-level CMakeLists) in the QML test
# binaries. Every target below loads this application's QML from AE_QML_DIR,
# and that QML imports `Anie.UI` for its numeric fields and text roles; the kit
# registers itself when its module library is loaded, so linking it is what makes
# the import resolve in a test process (there is no import path to point at, and
# a prebuilt qmltestrunner is not used here).
#
# The kit is a REQUIRED dependency (the top-level configure fails without it), so
# there is no "disabled entries" branch: a build that cannot run these gates does
# not exist. That branch is exactly the defect Mica measured on 2026-12-08 - a
# suite that reported success while a quarter of the UI's gates were switched
# off.
set(AE_ANIE_UI_QML_TESTS
    picker_keyboard inspector_mask_card new_project_form project_setting_form
    binding_editor general_setting_form scrub_escape hover_parity tooltip_contract
    filter_card_geometry form_layout persist_state header_scene combo_geometry
    tools_panel inspector_scrub_preview inspector_multi_edit_panel object_tree_panel exports_panel
    dock_host_scene dock_host_widget tooltip_copy command_menu_ids)
foreach(_ae_t IN LISTS AE_ANIE_UI_QML_TESTS)
    target_link_libraries(${_ae_t} PRIVATE anie-ui::qml)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_link_options(${_ae_t} PRIVATE "LINKER:--no-as-needed")
    endif()
endforeach()

# ---------------------------------------------------------------------------
# The non-binary source checks the suite has always gated. They cost about a
# second and answer a question no test binary can: is every catalog context one
# that code somewhere can ASK for? A class that calls tr() without Q_OBJECT looks
# perfectly translated in the .ts files and ships English in all six languages,
# with nothing failing anywhere - that is how the whole export dialog and the
# destination picker were unreachable once. Registered from here so they cannot
# fall out of the suite that names them.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME i18n_tr_contexts
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_SOURCE_DIR}/scripts/i18n/check_tr_contexts.py)
set_tests_properties(i18n_tr_contexts PROPERTIES
    LABELS unit
    TIMEOUT 20
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_test(NAME i18n_export_targets
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_SOURCE_DIR}/scripts/i18n/gen_export_targets_i18n.py --check)
set_tests_properties(i18n_export_targets PROPERTIES
    LABELS unit
    TIMEOUT 20
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")


# The recent-project list (util::recent::record / without): newest first,
# duplicates collapsed, capped at eight, and an unavailable path removed.
ae_test_binary(unit recent_files FRAMEWORK QtTest recent_files.cpp)
target_include_directories(recent_files PRIVATE .. ../src)
target_compile_definitions(recent_files PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1)
target_link_libraries(recent_files PRIVATE Qt6::Core util)

# The UI scale's clamp and QT_SCALE_FACTOR string.
ae_test_binary(unit ui_scale FRAMEWORK QtTest ui_scale.cpp ../src/gui/UiScale.cpp)
target_include_directories(ui_scale PRIVATE .. ../src)
target_compile_definitions(ui_scale PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1)
target_link_libraries(ui_scale PRIVATE Qt6::Core)

# The clipboard form of a custom easing: four finite fields, x in [0,1], y free.
ae_test_binary(unit bezier_text FRAMEWORK QtTest bezier_text.cpp ../src/util/BezierText.cpp)
target_include_directories(bezier_text PRIVATE .. ../src)
target_compile_definitions(bezier_text PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1)
target_link_libraries(bezier_text PRIVATE Qt6::Core)

# The shipped Noto Sans CJK collection, its glyph coverage, and the locale policy.
ae_test_binary(headless cjk_fonts FRAMEWORK QtTest cjk_fonts.cpp ../src/gui/LocaleFonts.cpp)
target_include_directories(cjk_fonts PRIVATE .. ../src)
target_compile_definitions(cjk_fonts PRIVATE
    AE_MAJOR_VERSION=1 AE_MINOR_VERSION=7 AE_MICRO_VERSION=1)
target_link_libraries(cjk_fonts PRIVATE Qt6::Gui)

# Completeness: EVERY TARGET ABOVE must have come through ae_test_binary, which is
# why this block is the LAST one in the file. A target that skipped the macro is a
# binary that builds and that no runner ever executes; a plain add_executable()
# would slip past silently - exactly the rot this file exists to end - so it fails
# the configure here, by name.
get_property(_ae_declared DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
get_property(_ae_classified GLOBAL PROPERTY AE_TEST_BINARIES)
set(_ae_registered "")
foreach(_ae_pair IN LISTS _ae_classified)
    # "<name>:<class>", and a target name cannot contain ':' itself
    string(FIND "${_ae_pair}" ":" _ae_colon)
    string(SUBSTRING "${_ae_pair}" 0 ${_ae_colon} _ae_name)
    list(APPEND _ae_registered ${_ae_name})
endforeach()
set(_ae_unregistered "")
foreach(_ae_t IN LISTS _ae_declared)
    get_target_property(_ae_type ${_ae_t} TYPE)
    if(NOT _ae_type STREQUAL "EXECUTABLE")
        continue()   # a resource/library target is not a test binary
    endif()
    if(NOT _ae_t IN_LIST _ae_registered)
        list(APPEND _ae_unregistered ${_ae_t})
    endif()
endforeach()
if(_ae_unregistered)
    message(FATAL_ERROR
        "test target(s) not declared with ae_test_binary(): ${_ae_unregistered}\n"
        "Use ae_test_binary(<unit|headless|display|e2e|gpu|tool> <name> <sources...> "
        "[ARGS <test arguments>...]): the class is how the binary is registered with "
        "ctest, and a target that is not registered never runs.")
endif()

# The registration, counted, so the numbers are visible at configure time and in
# a build log rather than only from `ctest -N`.
get_directory_property(_ae_tests TESTS)
list(LENGTH _ae_tests _ae_entries)
set(_ae_summary "")
foreach(_ae_class unit headless display e2e gpu tool)
    set(_ae_n 0)
    foreach(_ae_t IN LISTS _ae_classified)
        if(_ae_t MATCHES ":${_ae_class}$")
            math(EXPR _ae_n "${_ae_n} + 1")
        endif()
    endforeach()
    string(APPEND _ae_summary "${_ae_class}=${_ae_n} ")
endforeach()
message(STATUS "AnimeEffects tests: ${_ae_entries} ctest entries; binaries by class: ${_ae_summary}"
               "(tools are built, never registered)")
