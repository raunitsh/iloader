cmake_minimum_required(VERSION 3.28)
project(iloader VERSION 0.0.1 LANGUAGES C CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "iLoader builds with clang only. Configure with: cmake --preset dev")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ILOADER_LINT "Build the clang-tidy rule plugin (tools/lint)" ON)

# --- mbedTLS (vendored, static, treated as a system library so its headers don't trip our warnings)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(GEN_FILES OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/mbedtls EXCLUDE_FROM_ALL SYSTEM)

# --- Project rules applied to every target we ship (Tier A: no C++ runtime, libc only)
function(iloader_apply_rules target)
    target_compile_options(${target} PRIVATE
        -fno-exceptions
        -fno-rtti
        -fno-threadsafe-statics
        -Wall -Wextra -Wshadow -Wconversion
        -Wglobal-constructors -Wexit-time-destructors
        -Wimplicit-fallthrough
        -Werror)
    target_link_options(${target} PRIVATE -nostdlib++ -static-libgcc)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
endfunction()

add_library(rt STATIC
    src/rt/abi.cpp
    src/rt/log.cpp
    src/rt/loop.cpp
    src/rt/mem.cpp
    src/rt/panic.cpp
    src/rt/result.cpp
    src/rt/str.cpp)
iloader_apply_rules(rt)

add_executable(iloader src/main.cpp)
iloader_apply_rules(iloader)
target_compile_definitions(iloader PRIVATE ILOADER_VERSION="${PROJECT_VERSION}")
target_link_libraries(iloader PRIVATE rt mbedcrypto)

add_executable(iloader-tests
    tests/test_main.cpp
    tests/rt_loop_test.cpp
    tests/rt_result_test.cpp
    tests/rt_sort_test.cpp
    tests/rt_str_test.cpp
    tests/rt_vec_test.cpp)
iloader_apply_rules(iloader-tests)
target_link_libraries(iloader-tests PRIVATE rt)

if(ILOADER_LINT)
    add_subdirectory(tools/lint)
    set(ILOADER_CHECK_DEPENDS iloader iloader-tests iloader-tidy)
else()
    set(ILOADER_CHECK_DEPENDS iloader iloader-tests)
endif()

add_custom_target(check
    COMMAND ${PROJECT_SOURCE_DIR}/tools/check.sh ${PROJECT_BINARY_DIR}
    DEPENDS ${ILOADER_CHECK_DEPENDS}
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    USES_TERMINAL)
