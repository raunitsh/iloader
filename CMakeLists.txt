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
# Local patches to the submodule (applied once; reapplying is detected and skipped):
#   mbedtls-empty-issuer: accept certificates with an empty issuer Name, as libimobiledevice
#   writes into lockdown pair records (mbedTLS already accepts an empty subject).
foreach(patch mbedtls-empty-issuer)
    set(patch_file ${PROJECT_SOURCE_DIR}/third_party/patches/${patch}.patch)
    execute_process(
        COMMAND git apply --reverse --check ${patch_file}
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/third_party/mbedtls
        RESULT_VARIABLE already_applied OUTPUT_QUIET ERROR_QUIET)
    if(NOT already_applied EQUAL 0)
        execute_process(
            COMMAND git apply ${patch_file}
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/third_party/mbedtls
            RESULT_VARIABLE apply_result)
        if(NOT apply_result EQUAL 0)
            message(FATAL_ERROR "failed to apply ${patch_file}")
        endif()
    endif()
endforeach()
set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)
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
    src/rt/encoding.cpp
    src/rt/file.cpp
    src/rt/log.cpp
    src/rt/loop.cpp
    src/rt/mem.cpp
    src/rt/panic.cpp
    src/rt/result.cpp
    src/rt/str.cpp
    src/rt/time.cpp)
iloader_apply_rules(rt)

# Everything except the front ends: formats, networking, device protocols, Apple services, signing.
add_library(core STATIC
    src/apple/anisette.cpp
    src/apple/certs.cpp
    src/apple/devportal.cpp
    src/apple/gsa.cpp
    src/apple/srp.cpp
    src/core/autorefresh.cpp
    src/core/sideload.cpp
    src/core/store.cpp
    src/crypto/digest.cpp
    src/device/afc.cpp
    src/device/installer.cpp
    src/device/lockdown.cpp
    src/device/usbmux.cpp
    src/fmt/inflate.cpp
    src/fmt/json.cpp
    src/fmt/plist.cpp
    src/fmt/png.cpp
    src/fmt/plist_binary.cpp
    src/fmt/plist_xml.cpp
    src/fmt/zip.cpp
    src/net/http.cpp
    src/net/socket.cpp
    src/net/tls.cpp
    src/sign/bundle.cpp
    src/sign/cms.cpp
    src/sign/der.cpp
    src/sign/identity.cpp
    src/sign/macho.cpp)
iloader_apply_rules(core)
target_link_libraries(core PUBLIC rt mbedtls mbedx509 mbedcrypto)

# Hand-written Wayland client, software renderer, TrueType rasterizer and widgets.
add_library(ui STATIC
    src/ui/canvas.cpp
    src/ui/font.cpp
    src/ui/keymap.cpp
    src/ui/wayland.cpp
    src/ui/widgets.cpp
    src/ui/window.cpp)
iloader_apply_rules(ui)
target_link_libraries(ui PUBLIC rt)

add_executable(iloader
    src/main.cpp
    src/gui/app.cpp
    src/gui/worker.cpp)
iloader_apply_rules(iloader)
target_compile_definitions(iloader PRIVATE ILOADER_VERSION="${PROJECT_VERSION}")
target_link_libraries(iloader PRIVATE core ui)

add_executable(iloader-cli src/cli/main.cpp)
iloader_apply_rules(iloader-cli)
target_compile_definitions(iloader-cli PRIVATE ILOADER_VERSION="${PROJECT_VERSION}")
target_link_libraries(iloader-cli PRIVATE core)

add_executable(iloader-tests
    tests/test_main.cpp
    tests/fmt_plist_test.cpp
    tests/rt_encoding_test.cpp
    tests/rt_file_test.cpp
    tests/rt_loop_test.cpp
    tests/rt_result_test.cpp
    tests/rt_sort_test.cpp
    tests/rt_str_test.cpp
    tests/rt_vec_test.cpp
    tests/sign_test.cpp
    tests/apple_test.cpp
    tests/ui_test.cpp)
iloader_apply_rules(iloader-tests)
target_compile_definitions(iloader-tests PRIVATE ILOADER_TEST_DATA="${PROJECT_SOURCE_DIR}/tests/data")
target_link_libraries(iloader-tests PRIVATE core ui)

if(ILOADER_LINT)
    add_subdirectory(tools/lint)
    set(ILOADER_CHECK_DEPENDS iloader iloader-cli iloader-tests iloader-tidy)
else()
    set(ILOADER_CHECK_DEPENDS iloader iloader-cli iloader-tests)
endif()

add_custom_target(check
    COMMAND ${PROJECT_SOURCE_DIR}/tools/check.sh ${PROJECT_BINARY_DIR}
    DEPENDS ${ILOADER_CHECK_DEPENDS}
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    USES_TERMINAL)

include(GNUInstallDirs)
install(TARGETS iloader iloader-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/dev.iloader.iLoader.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/dev.iloader.iLoader.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
