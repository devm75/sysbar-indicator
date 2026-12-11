cmake_minimum_required(VERSION 3.10)

project(sysbar-indicator
        VERSION 1.1.0
        DESCRIPTION "Always-on network/RAM/CPU/GPU/power/disk monitor for the GNOME top bar"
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

set(SYSBAR_STORAGE_MOUNTS "auto" CACHE STRING
    "Storage mounts baked into the binary (\"auto\" = detect all block devices)")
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

# --- Autostart entry --------------------------------------------------------
# Installed as a *template* (not active) so no package silently enables
# autostart. Enable it per user (README section 4) or system-wide:
#   sudo cp /usr/share/sysbar-indicator/sysbar-indicator.desktop /etc/xdg/autostart/
install(FILES sysbar-indicator.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/sysbar-indicator)

# --- GitHub release artefacts: .tar.gz and .deb -----------------------------
# "cmake --build build --target package" produces both in build/.
set(CPACK_PACKAGE_NAME "sysbar-indicator")
set(CPACK_PACKAGE_VENDOR "devm75")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Network, RAM, CPU, GPU, power and disk metrics in the GNOME top bar")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/devm75/sysbar-indicator")
set(CPACK_PACKAGE_CONTACT "devm75 <bhardwaj1206409@gmail.com>")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_FILE_NAME
    "sysbar-indicator-${PROJECT_VERSION}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "TGZ;DEB")

set(CPACK_DEBIAN_PACKAGE_NAME "sysbar-indicator")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "devm75 <bhardwaj1206409@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libgtk-3-0t64 | libgtk-3-0, libayatana-appindicator3-1, libglib2.0-0t64 | libglib2.0-0")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gnome-shell-extension-appindicator")

include(CPack)

