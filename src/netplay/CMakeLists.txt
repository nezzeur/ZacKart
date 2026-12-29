# Module réseau. Se compile et se teste seul, sans le jeu ni la ROM :
#   cmake -S src/netplay -B build/netplay && cmake --build build/netplay
#   ctest --test-dir build/netplay --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(netplay C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_library(netplay STATIC netplay.c netplay_protocol.c netplay_replay.c netplay_session.c netplay_socket.c)
target_include_directories(netplay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_link_libraries(netplay PUBLIC ws2_32)
endif()
if(MSVC)
    target_compile_options(netplay PRIVATE /W4)
else()
    target_compile_options(netplay PRIVATE -Wall -Wextra)
endif()

# Les tests ne sont compilés que si le module est construit seul, jamais avec le jeu.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_executable(netplay_test tests/netplay_test.c)
    target_link_libraries(netplay_test netplay)
    add_executable(netplay_peer tests/netplay_peer.c)
    target_link_libraries(netplay_peer netplay)

    foreach(name protocol replay refusal session network sockets)
        add_test(NAME ${name} COMMAND netplay_test ${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 60)
    endforeach()
    add_test(NAME forbidden_math COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/../..
             -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_math.cmake)
endif()
