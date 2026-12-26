cmake_minimum_required(VERSION 3.24)
# The only place with the version number. Resources, manifests and code read it from the
# generated version.h and the generated manifests below.
project(ghub-lite VERSION 1.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(BUILD_SHARED_LIBS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if(NOT WIN32)
    message(FATAL_ERROR "ghub-lite is pure Win32 (HID++ through the Windows HID stack).")
endif()

if(MSVC)
    # Static CRT: the exe should run without the VC++ redistributable installed. As a side
    # effect this saves two loaded DLLs and thus working set.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8 /MP)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

    # /GR-  no RTTI -- the project uses neither dynamic_cast nor typeid.
    # /Gy   every function in a COMDAT of its own; only then can the linker below remove
    #       unused ones (/OPT:REF) and fold identical ones (/OPT:ICF).
    # /Zc:threadSafeInit-  saves the locks around function-local statics; we have none.
    add_compile_options(/GR- /Gy /Zc:threadSafeInit-)
    add_link_options($<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
                     $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>)

    # Deliberately NOT set:
    #   /GS-     saves a few KB, but we evaluate bytes that come from the device.
    #   /EHs-c-  the STL throws (bad_alloc, std::thread) -- even without a throw of our own.
    #   /Os      would be worth measuring, but is no default without a reason to measure.
endif()

# Whole-program optimisation (/GL + /LTCG) only in release: it costs build time and gains
# nothing during development.
include(CheckIPOSupported)
check_ipo_supported(RESULT gl_ipo_ok OUTPUT gl_ipo_reason)
if(gl_ipo_ok)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
else()
    message(STATUS "ghub-lite: without LTCG -- ${gl_ipo_reason}")
endif()

# Version number in code, VERSIONINFO and manifest. The resource compiler also searches the
# include paths for files -- that is how the .rc files find the generated version.h and
# manifest. Windows expects four components in VERSIONINFO and the manifest.
set(GL_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(GL_VERSION_FULL ${PROJECT_VERSION}.0)
configure_file(res/version.h.in      ${GL_GEN_DIR}/version.h      @ONLY)
configure_file(res/app.manifest.in   ${GL_GEN_DIR}/app.manifest   @ONLY)
configure_file(res/setup.manifest.in ${GL_GEN_DIR}/setup.manifest @ONLY)

function(gl_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# ghub_i18n: texts in several languages. Source language is English, every other language is
# one lang_*.cpp -- see src/i18n/i18n.h.
# ---------------------------------------------------------------------------
add_library(ghub_i18n STATIC
    src/i18n/i18n.cpp
    src/i18n/lang_de.cpp
)
target_include_directories(ghub_i18n PUBLIC src)
gl_set_warnings(ghub_i18n)

# ---------------------------------------------------------------------------
# ghub_hidpp: HID enumeration + HID++ 2.0 transport + features.
# No UI dependency, so that the console probe uses the same code base.
# ---------------------------------------------------------------------------
add_library(ghub_hidpp STATIC
    src/hidpp/hid_enum.cpp
    src/hidpp/hidpp_device.cpp
    src/hidpp/hidpp_root.cpp
    src/hidpp/feat_info.cpp
    src/hidpp/feat_dpi.cpp
    src/hidpp/feat_rate.cpp
    src/hidpp/feat_gkeys.cpp
    src/hidpp/feat_buttons.cpp
    src/hidpp/device_manager.cpp
)
target_include_directories(ghub_hidpp PUBLIC src)
target_link_libraries(ghub_hidpp PUBLIC ghub_i18n setupapi hid cfgmgr32)
gl_set_warnings(ghub_hidpp)

# ---------------------------------------------------------------------------
# hidpp_dump: console probe. Produces the reference data in docs/devlog/.
# ---------------------------------------------------------------------------
add_executable(hidpp_dump tools/hidpp_dump.cpp)
target_link_libraries(hidpp_dump PRIVATE ghub_hidpp)
target_include_directories(hidpp_dump PRIVATE ${GL_GEN_DIR})
gl_set_warnings(hidpp_dump)



# ---------------------------------------------------------------------------
# ghub-lite: the GUI. Single binary -- static CRT, no external dependencies.
# ---------------------------------------------------------------------------
add_executable(ghub-lite WIN32
    src/app/main.cpp
    src/app/settings.cpp
    src/app/keystroke.cpp
    src/ui/theme.cpp
    src/ui/main_window.cpp
    src/ui/dpi_panel.cpp
    src/ui/rate_panel.cpp
    src/ui/gkey_panel.cpp
    src/ui/tray.cpp
    res/app.rc
)
target_link_libraries(ghub-lite PRIVATE
    ghub_hidpp comctl32 dwmapi uxtheme shell32 advapi32 gdi32 user32)
target_include_directories(ghub-lite PRIVATE ${GL_GEN_DIR})
gl_set_warnings(ghub-lite)

# The manifest comes in through res/app.rc; suppress the one generated by the linker,
# otherwise there are two RT_MANIFEST resources and the build fails.
if(MSVC)
    set_target_properties(ghub-lite PROPERTIES LINK_FLAGS "/MANIFEST:NO")
endif()

# ---------------------------------------------------------------------------
# ghub-lite-setup: per-user installer. Carries ghub-lite.exe inside as a resource and so
# remains a single binary to pass on.
# ---------------------------------------------------------------------------
# Copy the exe to a fixed place first: the path has to be known at configure time because it
# is written into the generated .rc, and $<TARGET_FILE> depends on the configuration. A debug
# build therefore overwrites the payload with the debug exe.
set(GL_PAYLOAD ${CMAKE_BINARY_DIR}/payload/ghub-lite.exe)
add_custom_command(
    OUTPUT ${GL_PAYLOAD}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/payload
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ghub-lite> ${GL_PAYLOAD}
    DEPENDS ghub-lite
    COMMENT "Payload for the setup: ghub-lite.exe"
    VERBATIM)
configure_file(res/setup_payload.rc.in ${CMAKE_BINARY_DIR}/setup_payload.rc @ONLY)
set_source_files_properties(${GL_PAYLOAD} PROPERTIES HEADER_FILE_ONLY TRUE)

add_executable(ghub-lite-setup WIN32
    src/setup/setup.cpp
    src/setup/engine.cpp
    src/setup/wizard.cpp
    src/app/settings.cpp
    src/ui/theme.cpp
    res/setup.rc
    ${CMAKE_BINARY_DIR}/setup_payload.rc
    ${GL_PAYLOAD}
)
target_include_directories(ghub-lite-setup PRIVATE src ${GL_GEN_DIR})
# New exe -> recompile the .rc. Without this the generator considers the resource up to date
# because the .rc itself has not changed.
set_source_files_properties(${CMAKE_BINARY_DIR}/setup_payload.rc PROPERTIES
    OBJECT_DEPENDS ${GL_PAYLOAD})
target_link_libraries(ghub-lite-setup PRIVATE
    ghub_i18n comctl32 dwmapi uxtheme ole32 uuid shell32 advapi32 gdi32 user32)
gl_set_warnings(ghub-lite-setup)
if(MSVC)
    # /DEPENDENTLOADFLAG:0x800 = LOAD_LIBRARY_SEARCH_SYSTEM32: the setup runs from the download
    # folder, and dwmapi/uxtheme would be looked up there first.
    set_target_properties(ghub-lite-setup PROPERTIES
        LINK_FLAGS "/MANIFEST:NO /DEPENDENTLOADFLAG:0x800")
endif()
