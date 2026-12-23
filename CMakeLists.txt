cmake_minimum_required(VERSION 3.16)
project(orbnet C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin)
endif()

if(MSVC)
    add_compile_options(/W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX)
else()
    add_compile_options(-Wall -Wextra -O2)
endif()

if(MINGW)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

include_directories(
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/third_party/monocypher
    ${CMAKE_SOURCE_DIR}/third_party/cjson
    ${CMAKE_SOURCE_DIR}/third_party/wintun
)

set(ORBNET_CORE_SOURCES
    third_party/monocypher/monocypher.c
    third_party/monocypher/monocypher-ed25519.c
    third_party/cjson/cJSON.c
    src/ed25519.c
    src/noise.c
    src/state.c
    src/invite.c
    src/sync.c
    src/mqtt.c
    src/rdv.c
    src/acl.c
    src/direct.c
    src/relay.c
    src/tun_win.c
    src/gateway.c
    src/clash_conv.c
    src/clash.c
    src/ipc.c
    src/node.c
    src/selftest.c
)

if(ANDROID)
    list(REMOVE_ITEM ORBNET_CORE_SOURCES src/tun_win.c src/clash.c src/clash_conv.c src/ipc.c src/selftest.c)
    add_library(orbnet SHARED android/bridge.c ${ORBNET_CORE_SOURCES})
    target_include_directories(orbnet PRIVATE ${MESH_DIR})
    target_link_directories(orbnet PRIVATE ${MESH_DIR})
    target_link_libraries(orbnet PRIVATE mesh m log)
    target_compile_options(orbnet PRIVATE "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=./build")
    target_link_options(orbnet PRIVATE -Wl,-s -Wl,-z,max-page-size=16384 -Wl,--no-undefined)
    return()
endif()

set(ENTRY src/main.c)
if(UNIX)
    set(ENTRY macos/member.c)
    if(NOT APPLE)
        list(REMOVE_ITEM ORBNET_CORE_SOURCES src/clash.c src/clash_conv.c)
        list(REMOVE_ITEM ORBNET_CORE_SOURCES src/ipc.c)
    endif()
    if(APPLE)
        list(REMOVE_ITEM ORBNET_CORE_SOURCES src/tun_win.c)
        list(APPEND ORBNET_CORE_SOURCES macos/tun.c macos/web.c macos/clash_mac.c)
        link_libraries(curl "-framework SystemConfiguration" "-framework Security" "-framework CoreFoundation")
        include_directories(${CMAKE_SOURCE_DIR}/macos)
    endif()
    link_libraries(m)
endif()
add_executable(orbnetd
    ${ENTRY}
    ${ORBNET_CORE_SOURCES}
)

if(WIN32)
    target_sources(orbnetd PRIVATE src/windows-version.rc)
    target_link_libraries(orbnetd PRIVATE ws2_32 iphlpapi bcrypt advapi32 wininet winhttp)
    if(MSVC)
        target_link_options(orbnetd PRIVATE /STACK:8388608)
    elseif(MINGW)
        # Self-contained exe: no libgcc/libwinpthread DLL dependencies; 8 MB stack like MSVC build
        target_link_options(orbnetd PRIVATE -static -static-libgcc -Wl,--stack,8388608 -s)
    endif()
endif()

# Linux loopback test includes node.c and rdv.c to drive private event-loop state.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(TCP_TEST_SOURCES ${ORBNET_CORE_SOURCES})
    list(REMOVE_ITEM TCP_TEST_SOURCES src/node.c src/rdv.c)
    add_executable(multihop_test EXCLUDE_FROM_ALL tests/multihop.c ${TCP_TEST_SOURCES})
    target_compile_options(multihop_test PRIVATE -UNDEBUG)
    target_link_libraries(multihop_test PRIVATE pthread)
    set_target_properties(multihop_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_executable(tcp_nat_test EXCLUDE_FROM_ALL tests/tcp_nat.c ${TCP_TEST_SOURCES})
    target_compile_options(tcp_nat_test PRIVATE -UNDEBUG)
    target_link_libraries(tcp_nat_test PRIVATE pthread)
    set_target_properties(tcp_nat_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_executable(tcp_mqtt_test EXCLUDE_FROM_ALL tests/tcp_mqtt.c ${TCP_TEST_SOURCES})
    target_compile_options(tcp_mqtt_test PRIVATE -UNDEBUG)
    target_link_libraries(tcp_mqtt_test PRIVATE pthread)
    set_target_properties(tcp_mqtt_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_executable(tcp_auto_test EXCLUDE_FROM_ALL tests/tcp_auto.c ${TCP_TEST_SOURCES})
    target_compile_options(tcp_auto_test PRIVATE -UNDEBUG)
    target_link_libraries(tcp_auto_test PRIVATE pthread)
    set_target_properties(tcp_auto_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    add_executable(tcp_direct_test EXCLUDE_FROM_ALL tests/tcp_direct.c ${TCP_TEST_SOURCES})
    target_compile_options(tcp_direct_test PRIVATE -UNDEBUG)
    target_link_libraries(tcp_direct_test PRIVATE pthread)
    set_target_properties(tcp_direct_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()
