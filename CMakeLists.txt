# SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>
# SPDX-License-Identifier: BSD-2-Clause

set(PROJECT_VERSION "6.8.3")

cmake_minimum_required(VERSION 3.16)

set(QT_MIN_VERSION "6.11.0")
set(KF6_MIN_VERSION "6.30.0")
set(KDE_COMPILERSETTINGS_LEVEL "5.85")

project(KRdp VERSION "${PROJECT_VERSION}")

include(FeatureSummary)
find_package(ECM ${KF6_MIN_VERSION} NO_MODULE)
set_package_properties(ECM PROPERTIES TYPE REQUIRED DESCRIPTION "Extra CMake Modules." URL "https://commits.kde.org/extra-cmake-modules")
feature_summary(WHAT REQUIRED_PACKAGES_NOT_FOUND FATAL_ON_MISSING_REQUIRED_PACKAGES)

set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH} ${CMAKE_CURRENT_SOURCE_DIR}/cmake )

include(KDEInstallDirs)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(KDECMakeSettings)
include(KDEGitCommitHooks)

include(KDEClangFormat)
include(ECMGenerateExportHeader)
include(ECMAddTests)
include(ECMSetupVersion)
include(ECMQtDeclareLoggingCategory)
include(ECMEnableSanitizers)
include(ECMDeprecationSettings)
include(ECMQmlModule)
include(ECMFindQmlModule)

option(BUILD_EXAMPLES "Build example applications" ON)
option(BUILD_PLASMA_SESSION "Build support for Plasma Screencasting extensions" ON)

find_package(PkgConfig REQUIRED)

find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED Core Concurrent Quick Gui Network DBus WaylandClient Qml)

find_package(Qt6GuiPrivate ${QT_MIN_VERSION} REQUIRED NO_MODULE)

find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS Config DBusAddons KCMUtils I18n CoreAddons StatusNotifierItem Crash GuiAddons IdleTime)
# Custom modes, used to resize virtual monitors, need libkscreen 6.6
find_package(KF6Screen 6.6 REQUIRED)
set_package_properties(KF6Screen PROPERTIES DESCRIPTION "Output management" PURPOSE "Resizing virtual monitors and turning physical monitors off during remote sessions")

find_package(FreeRDP 3.1 REQUIRED)
find_package(WinPR 3.1 REQUIRED)
find_package(FreeRDP-Server 3.1 REQUIRED)
# KRdp-M is built against FreeRDP-M (https://github.com/maceeek/freerdp-m) with
# WITH_GFX_AV1, for AV1 encoding on the GPU.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_INCLUDES ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR})
set(CMAKE_REQUIRED_LIBRARIES freerdp winpr)
# Checked again on every run, the FreeRDP found may have changed.
unset(FREERDP_M_FOUND)
unset(FREERDP_M_FOUND CACHE)
check_cxx_source_compiles("
#include <freerdp/codec/av1.h>
#if !defined(FREERDP_AV1_HARDWARE_SUPPORT)
#error FreeRDP without AV1 encoding on the GPU
#endif
int main() { freerdp_av1_context_free(freerdp_av1_context_new(TRUE)); return 0; }
" FREERDP_M_FOUND)
unset(CMAKE_REQUIRED_INCLUDES)
unset(CMAKE_REQUIRED_LIBRARIES)
if (NOT FREERDP_M_FOUND)
    message(FATAL_ERROR "KRdp-M needs FreeRDP-M built with -DWITH_GFX_AV1=ON, see https://github.com/maceeek/freerdp-m")
endif()
# Drive redirection needs the server drive API with 64 bit offsets, file
# information and volume information, which FreeRDP has since 3.33.
set(CMAKE_REQUIRED_INCLUDES ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR} ${FreeRDP_Server_INCLUDE_DIR})
unset(FREERDP_RDPDR_DRIVE_API_FOUND)
unset(FREERDP_RDPDR_DRIVE_API_FOUND CACHE)
check_cxx_source_compiles("
#include <freerdp/server/rdpdr.h>
int main() {
    RdpdrServerContext context = {};
    return context.DriveReadFileEx || context.DriveWriteFileEx || context.DriveRenameFileEx || context.DriveSetFileSize
        || context.DriveSetFileTimes || context.DriveQueryVolumeInformation;
}
" FREERDP_RDPDR_DRIVE_API_FOUND)
unset(CMAKE_REQUIRED_INCLUDES)
if (NOT FREERDP_RDPDR_DRIVE_API_FOUND)
    message(FATAL_ERROR "KRdp-M needs a FreeRDP-M with the server drive API of FreeRDP 3.33 for drive redirection, update freerdp-m-git")
endif()
# Object serials of PipeWire nodes and pausing the encoder need KPipeWire 6.8
find_package(KPipeWire 6.7.90 REQUIRED)
pkg_check_modules(Libxcvt REQUIRED IMPORTED_TARGET libxcvt)
pkg_check_modules(FFmpeg REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)
add_feature_info(FFmpeg FFmpeg_FOUND "Hardware H.264 encoding with NVENC on NVIDIA GPUs")
pkg_check_modules(Fuse3 REQUIRED IMPORTED_TARGET fuse3>=3.12)
add_feature_info(Fuse3 Fuse3_FOUND "Folders shared by the client (drive redirection)")
find_package(XKB REQUIRED)

find_package(Qt6Keychain CONFIG)
set_package_properties(Qt6Keychain PROPERTIES
                                   DESCRIPTION "Provides support for secure credentials storage"
                                   URL "https://github.com/frankosterfeld/qtkeychain"
				   TYPE REQUIRED)

if(BUILD_PLASMA_SESSION)
    find_package(PlasmaWaylandProtocols REQUIRED)
endif()

find_package(Systemd 254 QUIET)
set_package_properties(Systemd PROPERTIES TYPE OPTIONAL PURPOSE "If available, used by KCM to integrate with systemd to enable/disable the service and show logs")

find_package(PAM REQUIRED)
set_package_properties(PAM PROPERTIES DESCRIPTION "PAM Libraries"
                       URL "https://www.kernel.org/pub/linux/libs/pam/"
                       TYPE REQUIRED
                       PURPOSE "Required for authentication"
                      )

pkg_check_modules(Libei REQUIRED IMPORTED_TARGET libei-1.0>=1.6)

ecm_find_qmlmodule(org.kde.kirigamiaddons.formcard REQUIRED)

set(EXCLUDE_DEPRECATED_BEFORE_AND_AT 0 CACHE STRING "Control the range of deprecated API excluded from the build [default=0].")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)


ecm_set_disabled_deprecation_versions(QT 6.11.0
    KF 6.23.0
)

add_subdirectory(src)
add_subdirectory(server)

if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(BUILD_TESTING)
    add_subdirectory(autotests)
endif()

ecm_setup_version(
    PROJECT
    VARIABLE_PREFIX KRdp
    VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/krdp_version.h"
    PACKAGE_VERSION_FILE "${CMAKE_CURRENT_BINARY_DIR}/KRdpConfigVersion.cmake"
    SOVERSION 1
)

configure_package_config_file(
    "KRdpConfig.cmake.in"
    "KRdpConfig.cmake"
    INSTALL_DESTINATION ${KDE_INSTALL_CMAKEPACKAGEDIR}/KRdp
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/KRdpConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/KRdpConfigVersion.cmake"
    DESTINATION ${KDE_INSTALL_CMAKEPACKAGEDIR}/KRdp
    COMPONENT Devel
)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)

file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES *.cpp *.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})

kde_configure_git_pre_commit_hook(CHECKS CLANG_FORMAT)

ki18n_install(po)
