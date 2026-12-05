cmake_minimum_required(VERSION 3.10)

project(sysbar-indicator
        VERSION 1.0.0
        DESCRIPTION "Always-on network/RAM/GPU/power/disk monitor for the GNOME top bar"
        LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)

# --- GTK3 -------------------------------------------------------------------
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0)

# --- Ayatana AppIndicator3 (fallback: classic libappindicator3) -------------
pkg_check_modules(APPINDICATOR IMPORTED_TARGET ayatana-appindicator3-0.1)
if(NOT APPINDICATOR_FOUND)
    message(STATUS "ayatana-appindicator3-0.1 not found, trying appindicator3-0.1")
    pkg_check_modules(APPINDICATOR REQUIRED IMPORTED_TARGET appindicator3-0.1)
endif()

# --- Optional: NVIDIA NVML (avoids spawning nvidia-smi every second) --------
pkg_check_modules(NVML IMPORTED_TARGET nvidia-ml)

add_executable(sysbar-indicator
    src/main.c
    src/stats.c
)

target_include_directories(sysbar-indicator PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(sysbar-indicator PRIVATE PkgConfig::GTK PkgConfig::APPINDICATOR)
target_compile_definitions(sysbar-indicator PRIVATE SYSBAR_VERSION="${PROJECT_VERSION}")

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sysbar-indicator PRIVATE -Wall -Wextra -Werror)
endif()

if(NVML_FOUND)
    message(STATUS "NVML found: building with direct NVML GPU/power support")
    target_compile_definitions(sysbar-indicator PRIVATE HAVE_NVML=1)
    target_link_libraries(sysbar-indicator PRIVATE PkgConfig::NVML)
else()
    message(STATUS "NVML not found: nvidia-smi / sysfs fallbacks will be used at runtime")
endif()

# --- Optional compile-time defaults (-DSYSBAR_NET_IFACE=wlp8s0 ...) ---------
set(SYSBAR_NET_IFACE "" CACHE STRING
    "Network interface baked into the binary (empty = auto-detect)")
if(NOT SYSBAR_NET_IFACE STREQUAL "")
    target_compile_definitions(sysbar-indicator PRIVATE NET_IFACE="${SYSBAR_NET_IFACE}")
endif()

set(SYSBAR_STORAGE_MOUNTS "/" CACHE STRING
    "Comma separated mount list baked into the binary")
if(NOT SYSBAR_STORAGE_MOUNTS STREQUAL "")
    target_compile_definitions(sysbar-indicator PRIVATE STORAGE_MOUNTS="${SYSBAR_STORAGE_MOUNTS}")
endif()

set(SYSBAR_TICK_SECONDS "" CACHE STRING
    "Refresh interval in seconds (empty = the 1 s default)")
if(NOT SYSBAR_TICK_SECONDS STREQUAL "")
    target_compile_definitions(sysbar-indicator PRIVATE TICK_SECONDS=${SYSBAR_TICK_SECONDS})
endif()

install(TARGETS sysbar-indicator RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# --- Application identity (desktop entry, icon, AppStream metadata) ---------
set(SYSBAR_APP_ID "io.github.devm75.SysbarIndicator")

install(FILES data/${SYSBAR_APP_ID}.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/${SYSBAR_APP_ID}.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES data/${SYSBAR_APP_ID}.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

# --- Autostart entry ("always there" at login) ------------------------------
# Users can also copy it to ~/.config/autostart/ (see README section 4).
install(FILES sysbar-indicator.desktop
        DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/xdg/autostart)

