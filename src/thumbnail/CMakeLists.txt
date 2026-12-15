if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.20)
    project(AnieThumbnail VERSION 1.0.0 LANGUAGES CXX)
    include(GNUInstallDirs)
    option(ANIE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
endif()

# These targets are plain C++ and deliberately do not link Qt: Explorer loads
# AnieThumbnail.dll in every process that asks for an .anie thumbnail.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /permissive- /EHsc)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    if(ANIE_WARNINGS_AS_ERRORS)
        add_compile_options(/WX)
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra)
    if(ANIE_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
endif()

add_library(anie_thumbnail_core STATIC
    anie_format.cpp
    anie_format.h
    anie_thumbnail.cpp
    anie_thumbnail.h
    anie_thumbnail_wic.cpp
    anie_thumbnail_wic.h
)
# The parent AnimeEffects project enables AUTOMOC/AUTOUIC/AUTORCC globally. These
# targets are plain C++ and must not acquire a Qt build dependency.
set_target_properties(anie_thumbnail_core PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_include_directories(anie_thumbnail_core PUBLIC .)
target_compile_features(anie_thumbnail_core PUBLIC cxx_std_17)
target_compile_definitions(anie_thumbnail_core PUBLIC
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)
target_link_libraries(anie_thumbnail_core PUBLIC windowscodecs ole32 uuid)

add_library(AnieThumbnail SHARED
    AnieThumbnailProvider.cpp
    AnieThumbnail.def
)
set_target_properties(AnieThumbnail PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(AnieThumbnail PRIVATE
    anie_thumbnail_core
    gdi32
    shell32
)
set_target_properties(AnieThumbnail PROPERTIES
    OUTPUT_NAME "AnieThumbnail"
    PREFIX ""
)
set_property(TARGET AnieThumbnail PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(anie_thumb_cli anie_thumb_cli.cpp)
set_target_properties(anie_thumb_cli PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(anie_thumb_cli PRIVATE anie_thumbnail_core)
if(MINGW)
    # Match the MSVC static CRT: the shell loads this DLL in every process, so
    # it must not depend on MinGW runtime DLLs being present.
    target_link_options(anie_thumbnail_core PRIVATE -static-libgcc -static-libstdc++)
    target_link_options(AnieThumbnail PRIVATE -static-libgcc -static-libstdc++)
    # wmain() is the CLI's entry point; MinGW's console startup needs -municode.
    target_link_options(anie_thumb_cli PRIVATE -municode -static-libgcc -static-libstdc++)
endif()
set_property(TARGET anie_thumb_cli PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

install(TARGETS AnieThumbnail
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
