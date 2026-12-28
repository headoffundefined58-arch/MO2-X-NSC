cmake_minimum_required(VERSION 3.16)
project(nsc_mo2_plugin LANGUAGES CXX)

# MO2 2.5.2 自带的 Qt 是 6.7.1；uibase v2.5.2 头文件需要 C++20。
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/utf-8)

# Qt6 由 CI 通过 CMAKE_PREFIX_PATH 提供。插件既实现 MO2 接口（uibase 头会
# transitive 引入 Gui/Widgets），也在右侧「内容」页实例化 QWidget，故链接 Core/Gui/Widgets。
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# 极简 uibase：只编 versioninfo.cpp（自包含，仅依赖 QtCore，不碰 Boost/spdlog/widgets）。
# 以静态库形式链进插件，因此插件不需要 MO2 的 uibase.lib，也不会产生第二份 uibase.dll；
# 运行时直接复用 MO2 自带 uibase.dll 的纯虚接口（ABI 同版本，安全）。
add_library(nsc_versioninfo STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/uibase/src/versioninfo.cpp")
target_include_directories(nsc_versioninfo PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/uibase/src")
# _NODLL：让 versioninfo.h / dllimport.h 里的 QDLLEXPORT 变成空（普通符号），
# 这样 VersionInfo 及其实例化都在本静态库内，而非从 uibase.dll 导入。
target_compile_definitions(nsc_versioninfo PRIVATE _NODLL)
# versioninfo.cpp 用到 std::map 等，但 uibase 平时靠 pch.h 提供；这里强制包含一个小头文件。
target_compile_options(nsc_versioninfo PRIVATE
    "/FI\"${CMAKE_CURRENT_SOURCE_DIR}/nsc_stdinc.h\"")
target_link_libraries(nsc_versioninfo PUBLIC Qt6::Core)

# 我们的插件（MODULE = 无 main 的共享库，MO2 用 QPluginLoader 动态加载）。
add_library(nsc_plugin MODULE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_plugin.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_plugin.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_arc.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_arc.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_layout.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_layout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_prepare.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_prepare.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_payload.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_payload.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_meta.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_meta.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_cpk.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_cpk.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_roster.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_roster.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_conflict_delegate.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_conflict_delegate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_i18n.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_right_panel.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_right_panel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_resources.qrc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_vanilla.qrc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_icons.qrc")
target_include_directories(nsc_plugin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/uibase/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/uibase/src/game_features"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
# 同样定义 _NODLL，保证插件看到的 VersionInfo 符号与静态库一致（普通符号，非 dllimport）。
target_compile_definitions(nsc_plugin PRIVATE _NODLL)
# nsc_arc.cpp 用 7-Zip COM 接口（PROPVARIANT / SysFreeString），需要 ole32/oleaut32。
target_link_libraries(nsc_plugin PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets nsc_versioninfo
    ole32 oleaut32)
set_target_properties(nsc_plugin PROPERTIES
    PREFIX ""
    OUTPUT_NAME "nsc_plugin"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    AUTOMOC ON)

# nsc_plugin.json 只作为 Q_PLUGIN_METADATA(FILE ...) 的编译期输入，
# 元数据已内嵌进 DLL；不向构建目录/部署目录复制外部 json —— 插件只需 DLL。

# ---------------------------------------------------------------------------
# 离线 golden test：headless exe，只链接 nsc_cpk.cpp（生效序列化路径），
# 不加载 MO2 / 不启动游戏。CI 用它做「序列化修复」的生死闸门。
# ---------------------------------------------------------------------------
enable_testing()
add_executable(nsc_golden_test
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden_test.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_cpk.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/nsc_roster.cpp")
target_include_directories(nsc_golden_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(nsc_golden_test PRIVATE Qt6::Core)
if(WIN32)
    target_link_libraries(nsc_golden_test PRIVATE shell32)
endif()
set_target_properties(nsc_golden_test PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON)
add_test(NAME nsc_golden
         COMMAND nsc_golden_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
