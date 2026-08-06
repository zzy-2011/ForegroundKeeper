cmake_minimum_required(VERSION 3.15)
project(ForegroundKeeper C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# MSVC 和 GCC 兼容
if(MSVC)
    add_compile_options(/W4 /wd4996 /EHsc)
    add_definitions(-D_CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra -O2)
endif()

# ===========================================================================
# 1. Hook DLL
# ===========================================================================
add_library(ForegroundKeeperHook SHARED src/hook.c)
target_link_libraries(ForegroundKeeperHook PRIVATE psapi)

if(WIN32)
    set_target_properties(ForegroundKeeperHook PROPERTIES
        OUTPUT_NAME "ForegroundKeeperHook"
        PREFIX ""          # Windows DLL 不需要 lib 前缀
    )
    # 去除 .dll 后缀（CMake 默认会加）
    set_target_properties(ForegroundKeeperHook PROPERTIES SUFFIX "")
endif()

# ===========================================================================
# 2. Injector EXE
# ===========================================================================
add_executable(ForegroundKeeper src/injector.c)
target_link_libraries(ForegroundKeeper PRIVATE psapi)

if(WIN32)
    set_target_properties(ForegroundKeeper PROPERTIES
        OUTPUT_NAME "ForegroundKeeper"
        SUFFIX ".exe"
    )
endif()

# ===========================================================================
# 安装
# ===========================================================================
install(TARGETS ForegroundKeeper ForegroundKeeperHook
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)

# 输出目录: build/bin
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
