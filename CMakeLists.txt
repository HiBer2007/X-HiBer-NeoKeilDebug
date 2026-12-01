# Watch: <https://code.visualstudio.com/docs/editor/tasks>
# Keil-like debug panel (C++ GDB/MI backend + web UI + MCP)
cmake_minimum_required(VERSION 3.22)
project(neokeil_debug LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------- core library
add_library(neokeil_core STATIC
    src/core/mi.cpp
    src/core/process.cpp
    src/core/gdb.cpp
    src/core/session.cpp
    src/core/api.cpp
    src/core/mcp.cpp
    src/core/http_server.cpp
    src/core/dap.cpp
    src/core/elf.cpp
    src/core/stlink.cpp
    third_party/hidapi/hid.c
)
target_include_directories(neokeil_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hidapi
)

if(WIN32)
    target_link_libraries(neokeil_core PUBLIC ws2_32 hid setupapi)
endif()

# ------------------------------------------------------- embedded web assets
file(GLOB WEB_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/web/*)
set(ASSETS_CPP ${CMAKE_CURRENT_BINARY_DIR}/assets.cpp)
add_custom_command(
    OUTPUT ${ASSETS_CPP}
    COMMAND ${CMAKE_COMMAND}
            -DWEB_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/web
            -DOUT=${ASSETS_CPP}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_assets.cmake
    DEPENDS ${WEB_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_assets.cmake
    COMMENT "Embedding web assets"
)

# ------------------------------------------------------------------- executable
add_executable(neokeil-debug src/main.cpp ${ASSETS_CPP})
target_link_libraries(neokeil-debug PRIVATE neokeil_core)
if(MINGW OR MSVC)
    target_link_options(neokeil-debug PRIVATE "-Wl,-Map=${CMAKE_BINARY_DIR}/neokeil.map")
endif()

if(MINGW)
    target_link_options(neokeil-debug PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# --------------------------------------------------------------------- tests
option(NEOKEIL_BUILD_TESTS "Build unit tests" ON)
if(NEOKEIL_BUILD_TESTS)
    enable_testing()
    add_executable(test_json_mi tests/test_json_mi.cpp)
    target_link_libraries(test_json_mi PRIVATE neokeil_core)
    add_test(NAME json_mi COMMAND test_json_mi)

    find_program(GDB_EXECUTABLE gdb)
    if(GDB_EXECUTABLE)
        add_executable(fixture_target tests/fixture.c)
        target_compile_options(fixture_target PRIVATE $<$<C_COMPILER_ID:GNU,Clang>:-g>)
        add_executable(test_gdb_e2e tests/test_gdb_e2e.cpp)
        target_link_libraries(test_gdb_e2e PRIVATE neokeil_core)
        target_compile_definitions(test_gdb_e2e PRIVATE
            GDB_PATH="${GDB_EXECUTABLE}"
            FIXTURE_PATH="$<TARGET_FILE:fixture_target>")
        add_dependencies(test_gdb_e2e fixture_target)
        add_test(NAME gdb_e2e COMMAND test_gdb_e2e)

        add_executable(test_exec_run tests/test_exec_run.cpp)
        target_link_libraries(test_exec_run PRIVATE neokeil_core)
        target_compile_definitions(test_exec_run PRIVATE
            GDB_PATH="${GDB_EXECUTABLE}"
            FIXTURE_PATH="$<TARGET_FILE:fixture_target>")
        add_dependencies(test_exec_run fixture_target)
    endif()
endif()
