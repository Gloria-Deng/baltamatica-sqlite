# CMakeLists.txt —— 与 build/build.sh 等价的工程文件入口。
#
# 两个入口产出的必须是同一种东西：同一组宏、同一档告警旗标、同一份导出收口
# （build/exports.map，unix 分支）、同一个产物名 main.dll / main.so（宿主加载器决定名字，
# 叫 libsqlite.so 时宿主会拒绝加载）。
# build.sh 仍是构建的权威入口；
# 本文件面向习惯「cmake -B build && cmake --build build」的下游作者。
#
# 用法（Windows，需在 BALTAM_ROOT 指向安装根，含 include/bex 与 lib/libbex.lib）：
#   cmake -B build-cmake -DBALTAM_ROOT=E:/baltamatica
#   cmake --build build-cmake
# 用法（Linux）：
#   cmake -B build-cmake -DBALTAM_ROOT=/opt/Baltamatica
#   cmake --build build-cmake
cmake_minimum_required(VERSION 3.16)
project(b1_sqlite_plugin C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT BALTAM_ROOT)
    message(FATAL_ERROR "缺少 BALTAM_ROOT（北太天元安装根，需含 include/bex 与 lib）："
            "cmake -B build-cmake -DBALTAM_ROOT=<安装根>")
endif()

set(SQLITE_DEFS
    SQLITE_THREADSAFE=1
    SQLITE_ENABLE_FTS5
    SQLITE_ENABLE_JSON1
    SQLITE_OMIT_LOAD_EXTENSION)

# ---- 插件动态库：main.dll（Windows）/ main.so（Linux） ----------------------
add_library(main SHARED
    third_party/sqlite/sqlite3.c
    src/db_core.c
    src/sqlite_plugin.c)
# 产物名由宿主加载器决定，不许 CMake 的 lib 前缀掺和（libmain.so 宿主拒绝加载，
# 宿主拒绝加载）。Windows 上 CMake 本就不加前缀，这条只对 unix 生效。
set_target_properties(main PROPERTIES PREFIX "")
target_include_directories(main PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite
    ${BALTAM_ROOT}/include)
target_compile_definitions(main PRIVATE ${SQLITE_DEFS})

if(MSVC)
    target_compile_options(main PRIVATE /W4)
    target_link_directories(main PRIVATE ${BALTAM_ROOT}/lib)
    target_link_libraries(main PRIVATE libbex winmm uuid)
else()
    target_compile_options(main PRIVATE -Wall -Wextra -Wno-unused-parameter
                                -Wno-unused-but-set-variable)
    if(UNIX AND NOT APPLE)
        # 与 build/build.sh unix 分支同一份导出收口：只放行 3 个宿主入口（K5）。
        target_link_options(main PRIVATE
            "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/build/exports.map")
        target_link_libraries(main PRIVATE bex pthread dl m)
        target_link_directories(main PRIVATE ${BALTAM_ROOT}/lib)
    endif()
endif()

# ---- 引擎层测试：不开主程序即可编译运行（core_test / core_test.exe） ----------
add_executable(core_test
    tests/core_test.c
    src/db_core.c
    third_party/sqlite/sqlite3.c)
target_include_directories(core_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite)
target_compile_definitions(core_test PRIVATE ${SQLITE_DEFS})
if(NOT MSVC)
    target_compile_options(core_test PRIVATE -Wall -Wextra -Wno-unused-parameter
                            -Wno-unused-but-set-variable)
    target_link_libraries(core_test PRIVATE m)
endif()

# 插件本体编译需要 bex.h；引擎层测试不需要——但 add_library 的 target 在配置期
# 不查头文件，真正的验证是构建本身：configure 通过而 build 失败时，先检查 BALTAM_ROOT。
