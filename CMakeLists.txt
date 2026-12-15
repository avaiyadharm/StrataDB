cmake_minimum_required(VERSION 3.24)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Generate a compilation database for C++ tooling")
project(StrataDB VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(STRATADB_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(STRATADB_FETCH_GTEST "Fetch pinned GoogleTest if unavailable locally" OFF)

function(stratadb_compiler_options target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    if(STRATADB_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
endfunction()

add_subdirectory(engine)
include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

add_executable(storage_demo examples/storage_demo.cpp)
target_link_libraries(storage_demo PRIVATE stratadb_storage)
stratadb_compiler_options(storage_demo)

option(STRATADB_BUILD_BENCHMARKS "Build storage benchmarks" OFF)
if(STRATADB_BUILD_BENCHMARKS)
    add_executable(storage_bench benchmarks/storage_bench.cpp)
    target_link_libraries(storage_bench PRIVATE stratadb_storage)
    stratadb_compiler_options(storage_bench)
endif()

add_executable(stratadb_sql examples/sql_shell.cpp)
target_link_libraries(stratadb_sql PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_sql)
