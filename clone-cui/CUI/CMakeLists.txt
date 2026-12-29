cmake_minimum_required(VERSION 3.14)

project(cui
    VERSION 1.6.0
    DESCRIPTION "Modern native UI components for C"
    LANGUAGES C)

set(CUI_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "CUI root")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CUI_IS_TOP_LEVEL ON)
else()
    set(CUI_IS_TOP_LEVEL OFF)
endif()

option(CUI_BUILD_EXAMPLES "Build the examples" ${CUI_IS_TOP_LEVEL})
option(CUI_BUILD_TESTS "Build the tests" ${CUI_IS_TOP_LEVEL})
option(CUI_TEXT_SHAPING "Shape static Arabic text with OpenType" OFF)
option(CUI_BUILD_SHARED "Build a shared library" OFF)
option(CUI_WITH_APP "Include the app layer (windows, events)" ON)
option(CUI_DEFAULT_FONTS "Embed Inter, Geist and Lucide" ON)
option(CUI_STB_IMAGE "Image loading with stb_image" ON)
option(CUI_IMAGE_ALL_FORMATS "Also decode BMP, GIF and TGA (PNG and JPEG are always on)" OFF)
option(CUI_D3D12 "Windows: add the Direct3D 12 renderer (cui_gpu_*)" OFF)
option(CUI_VULKAN "Linux: add the Vulkan renderer (cui_gpu_*)" OFF)
option(CUI_METAL "macOS: add the Metal renderer (cui_gpu_*)" OFF)
set(CUI_PLATFORM "auto" CACHE STRING "Window backend: auto, win32, cocoa, x11, wayland, sdl2, sdl3, glfw, android, ios")
set_property(CACHE CUI_PLATFORM PROPERTY STRINGS auto win32 cocoa x11 wayland sdl2 sdl3 glfw android ios)

if(NOT CMAKE_C_STANDARD)
    set(CMAKE_C_STANDARD 99)
    set(CMAKE_C_STANDARD_REQUIRED ON)
endif()

set(CUI_CORE_SOURCES
    src/cui_core.c
    src/cui_theme.c
    src/cui_draw.c
    src/cui_text.c
    src/cui_layout.c
    src/cui_widgets.c
    src/cui_controls.c
    src/cui_textedit.c
    src/cui_overlay.c
    src/cui_data.c
    src/cui_charts.c
    src/cui_extras.c
    src/cui_actions.c
    src/cui_pickers.c
    src/cui_disclosure.c
    src/cui_loading.c
    src/cui_grid.c
    src/cui_treetable.c
    src/cui_code.c
    src/cui_markdown.c
    src/cui_editor.c
    src/cui_diff.c
    src/cui_tools.c
    src/cui_hex.c
    src/cui_social.c
    src/cui_media.c
    src/cui_planning.c
    src/cui_chrome.c
    src/cui_dock.c
    src/cui_viz.c
    src/cui_motion.c
    src/cui_ai.c
    src/cui_voice.c
    src/cui_image.c
    src/cui_nodes.c
    src/cui_flame.c
    src/cui_curves.c
    src/cui_timeline.c
    src/cui_dials.c
    src/cui_month.c
    src/cui_strings.c
    src/cui_devtools.c
    src/cui_graph.c
    src/cui_devpanels.c
    src/cui_regex.c
    src/cui_devviews.c
    src/cui_instrument.c
    src/cui_canvas.c
    src/cui_tour.c
    src/cui_photo.c
    src/cui_creative.c
    src/cui_files.c
    src/cui_terminal.c
    src/cui_emoji.c
    src/render/cui_render_sw.c
    src/render/cui_render_gl.c)

if(CUI_DEFAULT_FONTS)
    list(APPEND CUI_CORE_SOURCES src/cui_font_data.c src/cui_inflate.c)
endif()

# Pick the window backend
set(CUI_BACKEND "")
if(CUI_WITH_APP)
    if(CUI_PLATFORM STREQUAL "auto")
        if(WIN32)
            set(CUI_BACKEND win32)
        elseif(APPLE)
            set(CUI_BACKEND cocoa)
        else()
            set(CUI_BACKEND x11)
        endif()
    else()
        set(CUI_BACKEND ${CUI_PLATFORM})
    endif()
    if(CUI_BACKEND STREQUAL "cocoa" OR CUI_BACKEND STREQUAL "ios")
        enable_language(OBJC)
    endif()
    # Wayland: the client libraries, xkbcommon, and wayland-scanner for the protocol code
    set(CUI_HAVE_WAYLAND OFF)
    if(CUI_BACKEND STREQUAL "wayland")
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(CUI_WL wayland-client wayland-egl wayland-cursor xkbcommon)
            pkg_check_modules(CUI_WL_PROTOCOLS wayland-protocols>=1.31)   # (fractional-scale-v1)
            pkg_get_variable(CUI_WL_PROTOCOLS_DIR wayland-protocols pkgdatadir)
        endif()
        find_program(CUI_WAYLAND_SCANNER wayland-scanner)
        if(CUI_WL_FOUND AND CUI_WL_PROTOCOLS_FOUND AND CUI_WL_PROTOCOLS_DIR AND CUI_WAYLAND_SCANNER)
            set(CUI_HAVE_WAYLAND ON)
        else()
            message(FATAL_ERROR "Wayland windows need wayland-client, wayland-egl, wayland-cursor, xkbcommon, wayland-protocols 1.31 or newer and wayland-scanner")
        endif()
    endif()
    list(APPEND CUI_CORE_SOURCES src/platform/cui_app.c src/platform/cui_dialogs.c)
    if(CUI_BACKEND STREQUAL "win32")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_win32.c src/platform/cui_win32_composition.c)
    elseif(CUI_BACKEND STREQUAL "cocoa")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_cocoa.m)
    elseif(CUI_BACKEND STREQUAL "x11")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_x11.c)
    elseif(CUI_BACKEND STREQUAL "wayland")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_wayland.c)
    elseif(CUI_BACKEND STREQUAL "sdl2")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_sdl2.c)
    elseif(CUI_BACKEND STREQUAL "sdl3")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_sdl3.c)
    elseif(CUI_BACKEND STREQUAL "glfw")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_glfw.c)
    elseif(CUI_BACKEND STREQUAL "android")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_android.c)
    elseif(CUI_BACKEND STREQUAL "ios")
        list(APPEND CUI_CORE_SOURCES src/platform/cui_app_ios.m)
    else()
        message(FATAL_ERROR "Unknown CUI_PLATFORM '${CUI_BACKEND}'")
    endif()
endif()

if(CUI_BUILD_SHARED)
    add_library(cui SHARED ${CUI_CORE_SOURCES})
    target_compile_definitions(cui PUBLIC CUI_SHARED PRIVATE CUI_BUILDING)
    set_target_properties(cui PROPERTIES C_VISIBILITY_PRESET hidden)
else()
    add_library(cui STATIC ${CUI_CORE_SOURCES})
endif()
add_library(cui::cui ALIAS cui)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/CuiApp.cmake)   # cui_app_target(), for apps that link CUI

# The install layout is decided before the target is defined: the export
# records the include directory, and a hardcoded "include" points at the
# wrong place when the consumer installs the headers somewhere else
# (-DCMAKE_INSTALL_INCLUDEDIR=headers).
include(GNUInstallDirs)
target_include_directories(cui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

if(CUI_TEXT_SHAPING)
    target_sources(cui PRIVATE src/cui_bidi.c src/cui_shape.c)
    target_compile_definitions(cui PRIVATE CUI_TEXT_SHAPING)
endif()

if(NOT CUI_DEFAULT_FONTS)
    target_compile_definitions(cui PRIVATE CUI_NO_DEFAULT_FONTS)
endif()
if(NOT CUI_STB_IMAGE)
    target_compile_definitions(cui PRIVATE CUI_NO_STB_IMAGE)
elseif(CUI_IMAGE_ALL_FORMATS)
    target_compile_definitions(cui PRIVATE CUI_IMAGE_ALL_FORMATS)
endif()

# One section per function and object, so linkers can drop the parts an app
# never calls (-Wl,--gc-sections, -dead_strip, /OPT:REF).
if(MSVC)
    target_compile_options(cui PRIVATE /Gy /Gw)
else()
    target_compile_options(cui PRIVATE -ffunction-sections -fdata-sections)
endif()

# No unwind tables in release builds on ELF systems: CUI is C and throws nothing, and they
# were 6 to 7% of an app. Debug builds keep them, and Windows and macOS need theirs. Keep
# them for backtraces from release builds, or C++ exceptions thrown through CUI callbacks.
option(CUI_KEEP_UNWIND_TABLES "Keep unwind tables in release builds on Linux and BSD" OFF)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32 AND NOT APPLE AND NOT EMSCRIPTEN AND NOT CUI_KEEP_UNWIND_TABLES)
    target_compile_options(cui PRIVATE $<$<CONFIG:Release,MinSizeRel>:-fno-asynchronous-unwind-tables -fno-unwind-tables>)
endif()

# MinGW's linker cannot drop unused functions (each has an unwind record it keeps), so a
# whole file came along for any function used. Release builds also carry link-time
# optimization data ("fat" objects: apps that do not use LTO link as before), and an app
# linked with -flto keeps only what it calls: assistant.exe 740 KB to 417 KB.
if(MINGW AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(cui PRIVATE $<$<CONFIG:Release,MinSizeRel>:-flto -ffat-lto-objects>)
endif()

if(MSVC)
    target_compile_options(cui PRIVATE /W4 /wd4100 /wd4201 /wd4204 /wd4221 /wd4244 /wd4267 /wd4305 /wd4996 /utf-8)
    target_compile_definitions(cui PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(cui PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# System libraries
find_package(Threads)
if(Threads_FOUND)
    target_link_libraries(cui PRIVATE Threads::Threads)
endif()
if(NOT WIN32 AND NOT MSVC)
    target_link_libraries(cui PUBLIC m)
endif()

if(CUI_BACKEND STREQUAL "win32")
    target_link_libraries(cui PUBLIC user32 gdi32 opengl32 shell32 imm32 dwmapi comdlg32 ole32)
elseif(CUI_BACKEND STREQUAL "cocoa")
    target_link_libraries(cui PUBLIC "-framework Cocoa" "-framework QuartzCore" "-framework OpenGL")
    target_compile_definitions(cui PRIVATE GL_SILENCE_DEPRECATION)
    set_source_files_properties(src/platform/cui_app_cocoa.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(CUI_BACKEND STREQUAL "x11")
    find_package(X11 REQUIRED)
    target_include_directories(cui PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(cui PUBLIC ${X11_LIBRARIES} ${CMAKE_DL_LIBS})
elseif(CUI_BACKEND STREQUAL "wayland")
    target_link_libraries(cui PUBLIC ${CMAKE_DL_LIBS})
elseif(CUI_BACKEND STREQUAL "sdl2")
    find_package(SDL2 REQUIRED)
    target_link_libraries(cui PUBLIC SDL2::SDL2)
elseif(CUI_BACKEND STREQUAL "sdl3")
    find_package(SDL3 REQUIRED CONFIG)
    target_link_libraries(cui PUBLIC SDL3::SDL3)
elseif(CUI_BACKEND STREQUAL "glfw")
    find_package(glfw3 REQUIRED)
    target_link_libraries(cui PUBLIC glfw)
elseif(CUI_BACKEND STREQUAL "android")
    target_link_libraries(cui PUBLIC android EGL log)
    # cui_app_android.c includes android_native_app_glue.h; find it in the NDK
    # so a root-project build compiles (the wrapper under platform/android
    # adds the same directory and owns the glue packaging)
    set(CUI_ANDROID_GLUE "" CACHE PATH "directory with android_native_app_glue.c")
    if(NOT CUI_ANDROID_GLUE)
        if(ANDROID_NDK)
            set(CUI_ANDROID_GLUE ${ANDROID_NDK}/sources/android/native_app_glue)
        elseif(DEFINED ENV{ANDROID_NDK_HOME})
            set(CUI_ANDROID_GLUE $ENV{ANDROID_NDK_HOME}/sources/android/native_app_glue)
        endif()
    endif()
    if(CUI_ANDROID_GLUE AND EXISTS ${CUI_ANDROID_GLUE}/android_native_app_glue.h)
        target_include_directories(cui PRIVATE ${CUI_ANDROID_GLUE})
    else()
        message(FATAL_ERROR "android_native_app_glue not found; set CUI_ANDROID_GLUE to the NDK's sources/android/native_app_glue")
    endif()
elseif(CUI_BACKEND STREQUAL "ios")
    target_link_libraries(cui PUBLIC "-framework UIKit" "-framework QuartzCore" "-framework OpenGLES" "-framework Foundation" "-framework CoreGraphics" "-framework CoreText")
    set_source_files_properties(src/platform/cui_app_ios.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()

if(CUI_HAVE_WAYLAND)
    # protocol code from the XML that wayland-protocols installs
    set(CUI_WL_GEN ${CMAKE_CURRENT_BINARY_DIR}/wayland)
    file(MAKE_DIRECTORY ${CUI_WL_GEN})
    foreach(protocol stable/xdg-shell/xdg-shell stable/viewporter/viewporter
                     staging/fractional-scale/fractional-scale-v1 unstable/xdg-decoration/xdg-decoration-unstable-v1)
        get_filename_component(name ${protocol} NAME)
        set(xml ${CUI_WL_PROTOCOLS_DIR}/${protocol}.xml)
        add_custom_command(OUTPUT ${CUI_WL_GEN}/${name}-client-protocol.h
            COMMAND ${CUI_WAYLAND_SCANNER} client-header ${xml} ${CUI_WL_GEN}/${name}-client-protocol.h DEPENDS ${xml} VERBATIM)
        add_custom_command(OUTPUT ${CUI_WL_GEN}/${name}-protocol.c
            COMMAND ${CUI_WAYLAND_SCANNER} private-code ${xml} ${CUI_WL_GEN}/${name}-protocol.c DEPENDS ${xml} VERBATIM)
        target_sources(cui PRIVATE ${CUI_WL_GEN}/${name}-client-protocol.h ${CUI_WL_GEN}/${name}-protocol.c)
    endforeach()
    target_include_directories(cui PRIVATE ${CUI_WL_GEN} ${CUI_WL_INCLUDE_DIRS})
    target_compile_definitions(cui PRIVATE CUI_WAYLAND)
    target_link_libraries(cui PUBLIC ${CUI_WL_LINK_LIBRARIES})
endif()

# One GPU renderer per platform (cui_gpu_*): Direct3D 12 on Windows, Vulkan on Linux (X11 or Wayland), Metal on macOS
if(CUI_D3D12 AND NOT WIN32)
    message(FATAL_ERROR "CUI_D3D12 is for Windows")
endif()
if(CUI_D3D12)
    target_sources(cui PRIVATE src/render/cui_render_d3d12.c)
    target_compile_definitions(cui PUBLIC CUI_D3D12)
    target_link_libraries(cui PUBLIC d3d12 dxgi d3dcompiler dxguid)
endif()
if(CUI_VULKAN AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "CUI_VULKAN is for Linux")
endif()
if(CUI_VULKAN)
    # headers and the loader: the system's, or the Vulkan SDK (VULKAN_SDK)
    find_package(Vulkan REQUIRED)
    target_sources(cui PRIVATE src/render/cui_render_vulkan.c)
    target_compile_definitions(cui PUBLIC CUI_VULKAN)
    target_link_libraries(cui PUBLIC Vulkan::Vulkan)
    if(CUI_PLATFORM STREQUAL "wayland")   # a Wayland surface, also without the window layer: no X11
        target_compile_definitions(cui PRIVATE CUI_WAYLAND)
    else()
        find_package(X11 REQUIRED)
        target_include_directories(cui PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(cui PUBLIC ${X11_LIBRARIES})
    endif()
endif()

if(CUI_METAL AND NOT APPLE)
    message(FATAL_ERROR "CUI_METAL is for macOS")
endif()
if(CUI_METAL)
    enable_language(OBJC)
    target_sources(cui PRIVATE src/render/cui_render_metal.m)
    set_source_files_properties(src/render/cui_render_metal.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_compile_definitions(cui PUBLIC CUI_METAL)
    target_link_libraries(cui PUBLIC "-framework Cocoa" "-framework Metal" "-framework QuartzCore")
endif()

# A minor release adds fields to option and description structs, which changes their size, so a
# shared library is only compatible within one minor version: libcui.so.1.3, libcui.so.1.4...
set_target_properties(cui PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})

if(CUI_BUILD_EXAMPLES AND CUI_WITH_APP)
    add_subdirectory(examples)
endif()

if(CUI_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Install
install(TARGETS cui EXPORT cuiTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/cui DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT cuiTargets NAMESPACE cui:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cui)
include(CMakePackageConfigHelpers)
# the packages cui::cui's link line names, found again where the installed package is used
set(CUI_CONFIG_DEPS "")
if(Threads_FOUND)
    string(APPEND CUI_CONFIG_DEPS "find_dependency(Threads)\n")
endif()
if(CUI_BACKEND STREQUAL "sdl2")
    string(APPEND CUI_CONFIG_DEPS "find_dependency(SDL2)\n")
elseif(CUI_BACKEND STREQUAL "sdl3")
    string(APPEND CUI_CONFIG_DEPS "find_dependency(SDL3 CONFIG)\n")
elseif(CUI_BACKEND STREQUAL "glfw")
    string(APPEND CUI_CONFIG_DEPS "find_dependency(glfw3)\n")
endif()
if(CUI_VULKAN)   # (the installed target names Vulkan::Vulkan)
    string(APPEND CUI_CONFIG_DEPS "find_dependency(Vulkan)\n")
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cuiConfig.cmake
    "include(CMakeFindDependencyMacro)\n${CUI_CONFIG_DEPS}include(\"\${CMAKE_CURRENT_LIST_DIR}/cuiTargets.cmake\")\ninclude(\"\${CMAKE_CURRENT_LIST_DIR}/CuiApp.cmake\")\n")
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/cuiConfigVersion.cmake COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cuiConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/cuiConfigVersion.cmake cmake/CuiApp.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cui)

# pkg-config
set(CUI_PC_LIBS "-lcui")
if(CUI_BACKEND STREQUAL "x11")
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -lX11 -ldl -lpthread -lm")
elseif(CUI_BACKEND STREQUAL "wayland")
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -lwayland-client -lwayland-egl -lwayland-cursor -lxkbcommon -ldl -lpthread -lm")
elseif(CUI_BACKEND STREQUAL "cocoa")
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -framework Cocoa -framework QuartzCore -framework OpenGL")
elseif(CUI_BACKEND STREQUAL "win32")
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -luser32 -lgdi32 -lopengl32 -lshell32 -limm32 -ldwmapi -lcomdlg32 -lole32")
endif()
# the GPU renderer's libraries, for a static link
if(CUI_D3D12)
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -ld3d12 -ldxgi -ld3dcompiler -ldxguid")
endif()
if(CUI_VULKAN)
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -lvulkan")
    if(NOT CUI_BACKEND STREQUAL "x11" AND NOT CUI_PLATFORM STREQUAL "wayland")   # (the Wayland build links no X11)
        set(CUI_PC_LIBS "${CUI_PC_LIBS} -lX11")
    endif()
endif()
if(CUI_METAL)
    set(CUI_PC_LIBS "${CUI_PC_LIBS} -framework Metal")
    if(NOT CUI_BACKEND STREQUAL "cocoa")
        set(CUI_PC_LIBS "${CUI_PC_LIBS} -framework Cocoa -framework QuartzCore")
    endif()
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cui.pc
"prefix=\${pcfiledir}/../..
libdir=\${prefix}/${CMAKE_INSTALL_LIBDIR}
includedir=\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}

Name: cui
Description: ${PROJECT_DESCRIPTION}
Version: ${PROJECT_VERSION}
Cflags: -I\${includedir}
Libs: -L\${libdir} ${CUI_PC_LIBS}
")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cui.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
