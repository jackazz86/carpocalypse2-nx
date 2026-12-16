add_library(c2_platform STATIC
    platform.h
    carpocalypse2_logging.c
)

add_library(c2_platform_brender STATIC
    platform.h
)

if(CARPOCALYPSE2_PLATFORM_WIN32)
    target_sources(c2_platform_brender PRIVATE
        win32/win32_br_platform.c
    )
    target_sources(c2_platform PRIVATE
        win32/win32_ssdx.c
        win32/win32_ssdx.h
        win32/win32_sound.c
        win32/win32_sound.h
        win32/win32_dinput.c
        win32/win32_dinput.h
        win32/win32_pdinput.c
        win32/win32_windows.c
        win32/win32_windows.h
        win32/win32.c
        win32/win32.h
        win32/win32net.c
        win32/win32net.h
        win32/winmain.c
    )
    target_compile_definitions(c2_platform
        PUBLIC
            DIRECTINPUT_VERSION=0x0500
            DIRECTSOUND_VERSION=0x0500
    )
    find_library(DSOUND_LIBRARY NAMES dsound)
    find_library(WINMM_LIBRARY NAMES winmm)
    find_library(WS2_32_LIBRARY NAMES wsock32)
    option(SOUND_ENABLED "Enable sound with DirectSound" ON)
    target_link_libraries(c2_platform
        PRIVATE
            DirectX::dinput
            DirectX::dxguid
            winmm
            wsock32
            IForce2::IForce2
    )
    if(SOUND_ENABLED)
        target_link_libraries(c2_platform PRIVATE dsound)
        target_compile_definitions(c2_platform PRIVATE DSOUND_ENABLED)
    endif()
elseif(CARPOCALYPSE2_PLATFORM_SDL3)
    target_sources(c2_platform_brender PRIVATE
        sdl3/sdl3_br_platform.c
        sdl3/sdl3_br_platform.h
    )
    target_link_libraries(c2_platform_brender PRIVATE SDL3::SDL3)
    target_sources(c2_platform PRIVATE
        sdl3/main.c
        sdl3/sdl3.c
        sdl3/sdl3.h
        sdl3/sdl3_hwrend.c
        sdl3/sdl3_hwrend.h
        sdl3/sdl3_input.c
        sdl3/sdl3_input.h
        sdl3/sdl3_audio.c
        sdl3/sdl3_net.c
        sdl3/sdl3_net.h
        sdl3/sdl3_plib.c
        sdl3/sdl3_rend.c
        sdl3/sdl3_ssdx.c
        sdl3/sdl3_ssdx.h
    )
    target_link_libraries(c2_platform PRIVATE SDL3::SDL3)
    if(NOT CARPOCALYPSE2_MATCHING)
        # BRender hardware drivers for the retail 3dfx path. sdl3gpurend is the
        # default; glrend is opt-in with C2_RENDERER=gl. Both share
        # drivers/commonrend.
        target_link_libraries(c2_platform PRIVATE
            BRender::Drivers::SDL3GPUREND
            BRender::Drivers::GLRend
        )
    endif()
    if(WIN32)
        target_link_libraries(c2_platform PRIVATE ws2_32)
    endif()
    # sdl3_rend.c uses BRender DDI internals (core headers)
    target_link_libraries(c2_platform PRIVATE BRender::ddi)
    if(UNIX)
        # Case-insensitive file name resolution (see sdl3/sdl3_casefix.c).
        # macOS gets the resolver too: its case-sensitive volumes need it even
        # though Apple's linker cannot interpose fopen()/open().
        target_sources(c2_platform PRIVATE sdl3/sdl3_casefix.c)
    endif()
elseif(CARPOCALYPSE2_PLATFORM_NX)
    # Nintendo Switch (devkitPro): SDL2 + libnx instead of SDL3
    target_sources(c2_platform_brender PRIVATE
        nx/nx_br_platform.c
        nx/nx_br_platform.h
    )
    target_sources(c2_platform PRIVATE
        nx/main.c
        nx/nx.c
        nx/nx.h
        nx/nx_input.c
        nx/nx_input.h
        nx/nx_audio.c
        nx/nx_hwrend.c
        nx/nx_hwrend.h
        nx/nx_net.c
        nx/nx_net.h
        nx/nx_plib.c
        nx/nx_rend.c
        nx/nx_ssdx.c
        nx/nx_ssdx.h
    )
    find_package(SDL2 REQUIRED CONFIG)
    target_link_libraries(c2_platform_brender PRIVATE SDL2::SDL2)
    target_link_libraries(c2_platform PRIVATE SDL2::SDL2 BRender::ddi)
    target_compile_definitions(c2_platform PRIVATE CARPOCALYPSE2_PLATFORM_NX)
    target_include_directories(c2_platform PRIVATE "$ENV{DEVKITPRO}/portlibs/switch/include")
    # BRender's OpenGL ES driver: the GPU renders the 3D scene (the CPU rasterizer is only a fallback)
    target_link_libraries(c2_platform PRIVATE BRender::Drivers::GLRend)
    set(CARPOCALYPSE2_NX_GL_LIBS "-Wl,--start-group" SDL2 EGL GLESv2 glapi drm_nouveau stdc++ "-Wl,--end-group")
else()
    message(FATAL_ERROR "Unsupported platform")
endif()

if(CARPOCALYPSE2_PLATFORM_SDL3)
    find_package(SDL3 REQUIRED CONFIG)
endif()

target_include_directories(c2_platform
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
)
target_link_libraries(c2_platform
    PUBLIC
        BRender::Headers
        c2_common
        c2_hooks
)
target_include_directories(c2_platform_brender
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
)
target_link_libraries(c2_platform_brender
    PUBLIC
        BRender::Headers
        c2_hooks
)

if(ANDROID)
    # Android has no exec() entry point for this binary: an activity is
    # launched from Java by SDL's SDLActivity, which dlopens a shared library
    # and calls the SDL_main that SDL_main.h exports here. An executable would
    # not link (no main) and could not be loaded even if it did, so the game
    # is the library in this configuration.
    #
    # scripts/packaging/bundle-android.sh renames the result to libmain.so --
    # SDLActivity.getLibraries() loads {"SDL3", "main"} -- and assembles the
    # APK from packaging/android/AndroidManifest.xml plus SDL's Java sources.
    # The output directory matches where CMAKE_RUNTIME_OUTPUT_DIRECTORY puts
    # the executables (the build root), so the bundler finds
    # build/libcarpocalypse2.so without searching the tree for it.
    add_library(carpocalypse2 SHARED
        $<TARGET_OBJECTS:c2_common>
        $<TARGET_OBJECTS:c2_platform>
    )
    set_target_properties(carpocalypse2 PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
    )
else()
    add_executable(carpocalypse2 WIN32
        $<TARGET_OBJECTS:c2_common>
        $<TARGET_OBJECTS:c2_platform>
    )
endif()
target_link_libraries(carpocalypse2 PRIVATE
    BRender::BRender
    c2_common
    c2_platform
)
if(MSVC)
    target_link_options(carpocalypse2 PRIVATE "-MAP:$<TARGET_FILE_DIR:carpocalypse2>/$<TARGET_FILE_BASE_NAME:carpocalypse2>.map")
endif()
if(CARPOCALYPSE2_PLATFORM_SDL3 AND UNIX AND NOT APPLE)
    # Interpose fopen() with a case-insensitive resolver; the game requests its
    # data files in Windows-style casing (see sdl3/sdl3_casefix.c). That file
    # compiles its __wrap_* half only where CARPOCALYPSE2_CASEFIX_WRAP is set,
    # since Apple's linker has no --wrap (macOS gets the resolver only).
    target_compile_definitions(c2_platform PRIVATE CARPOCALYPSE2_CASEFIX_WRAP)
    target_link_options(carpocalypse2 PRIVATE "-Wl,--wrap=fopen")
    # The S3 sound layer opens data files with open()/open64() rather than
    # fopen(), so route those through the same case-insensitive resolver too.
    target_link_options(carpocalypse2 PRIVATE "-Wl,--wrap=open" "-Wl,--wrap=open64")
endif()
if(CARPOCALYPSE2_MATCHING)
    add_dependencies(carpocalypse2 brender_driver_d3d)

    set(CMAKE_C_FLAGS "/W3 /GX /DWIN32 /D_WINDOWS")
    set(CMAKE_C_FLAGS_DEBUG "/Gm /Od /D_DEBUG /MLd")
    set(CMAKE_C_FLAGS_RELEASE "/O0 /DNDEBUG /ML")
    set(CMAKE_C_FLAGS_RELWITHDEBINFO "/DNDEBUG /ML")
    set(CMAKE_C_FLAGS_MINSIZEREL "/DNDEBUG /ML")

    # No optimizations for win32/win32_sound.c
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/win32_dinput.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/win32_pdinput.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/win32_ssdx.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/win32.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/win32net.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/win32/winmain.c"
        APPEND PROPERTY COMPILE_OPTIONS "-O2;-Ob2")
endif()

if(CARPOCALYPSE2_PLATFORM_NX)
    # create the .nro (the game data lives in /switch/carpocalypse2 on the SD card)
    set(NACP_OUT "${PROJECT_BINARY_DIR}/carpocalypse2.nacp")
    if(NOT COMMAND nx_generate_nacp OR NOT COMMAND nx_create_nro)
        message(FATAL_ERROR "The Nintendo Switch NRO commands are not available. Use the devkitPro Switch toolchain.")
    endif()
    nx_generate_nacp(
        ${NACP_OUT}
        NAME "Carpocalypse 2"
        AUTHOR "Link4Electronics / Switch port"
        VERSION "0.60-nx1"
    )
    # No icon is shipped: the game's artwork is not ours to redistribute. Drop a 256x256 JPEG at
    # packaging/switch/icon_256.jpg to get one in the launcher, otherwise the libnx default is used.
    set(NX_ICON "${PROJECT_SOURCE_DIR}/packaging/switch/icon_256.jpg")
    if(EXISTS "${NX_ICON}")
        nx_create_nro(
            carpocalypse2
            OUTPUT "${PROJECT_BINARY_DIR}/carpocalypse2.nro"
            ICON "${NX_ICON}"
            NACP ${NACP_OUT}
        )
    else()
        nx_create_nro(
            carpocalypse2
            OUTPUT "${PROJECT_BINARY_DIR}/carpocalypse2.nro"
            NACP ${NACP_OUT}
        )
    endif()
endif()

if(CARPOCALYPSE2_PLATFORM_NX)
    # the OpenGL ES stack of switch-mesa (EGL/nouveau) has circular references between its archives
    target_link_libraries(carpocalypse2 PRIVATE ${CARPOCALYPSE2_NX_GL_LIBS})
endif()
