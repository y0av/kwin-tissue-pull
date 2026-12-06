cmake_minimum_required(VERSION 3.20)
project(kwin-effect-tissuepull VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(FeatureSummary)
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 6.6 CONFIG REQUIRED COMPONENTS Core DBus Gui Widgets)
find_package(KF6 6.0.0 REQUIRED COMPONENTS Config CoreAddons KCMUtils)
find_package(KWin REQUIRED COMPONENTS kwin)
find_package(Threads REQUIRED)

list(APPEND CMAKE_AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED)

kcoreaddons_add_plugin(tissuepull INSTALL_NAMESPACE "kwin/effects/plugins")
target_sources(tissuepull PRIVATE
    src/main.cpp
    src/tissuepull.cpp
    src/clothsim.cpp
)
target_link_libraries(tissuepull PRIVATE
    KWin::kwin
    KF6::ConfigCore
    KF6::ConfigGui
    Threads::Threads
)
if (TARGET epoxy::epoxy)
    target_link_libraries(tissuepull PRIVATE epoxy::epoxy)
endif()

kcoreaddons_add_plugin(kwin_tissuepull_config INSTALL_NAMESPACE "kwin/effects/configs")
target_sources(kwin_tissuepull_config PRIVATE src/tissuepull_config.cpp)
target_link_libraries(kwin_tissuepull_config PRIVATE
    KF6::ConfigCore
    KF6::KCMUtils
    Qt6::DBus
    Qt6::Widgets
)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
