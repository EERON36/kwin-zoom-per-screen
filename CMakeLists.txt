# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.22)
project(kwin-zoom-per-screen VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 6.6 REQUIRED COMPONENTS Core Gui Quick)
find_package(KF6 6.0 REQUIRED COMPONENTS Config CoreAddons GlobalAccel)
find_package(KWin REQUIRED)

# KDECompilerSettings turns these off; KWin's headers rely on them.
remove_definitions(-DQT_NO_CAST_FROM_ASCII -DQT_NO_CAST_TO_ASCII -DQT_NO_KEYWORDS -DQT_NO_FOREACH)

kcoreaddons_add_plugin(zoomperscreen INSTALL_NAMESPACE "kwin/effects/plugins")

target_sources(zoomperscreen PRIVATE
    src/main.cpp
    src/zoom.cpp
    src/zoomperscreen.qrc
)

kconfig_add_kcfg_files(zoomperscreen src/zoomperscreenconfig.kcfgc)

target_link_libraries(zoomperscreen PRIVATE
    KWin::kwin
    KF6::ConfigGui
    KF6::GlobalAccel
)

# The edge-push arithmetic, tested without KWin.
include(CTest)
if(BUILD_TESTING)
    add_executable(viewmath_test tests/viewmath_test.cpp)
    target_include_directories(viewmath_test PRIVATE src)
    add_test(NAME viewmath COMMAND viewmath_test)
endif()
