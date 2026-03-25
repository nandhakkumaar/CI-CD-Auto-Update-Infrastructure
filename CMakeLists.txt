cmake_minimum_required(VERSION 3.16)
project(cicd-updater VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Threads REQUIRED)

# ── Common library (shared between agent and server) ──────────────────────────
add_library(updater-common STATIC
    common/src/Manifest.cpp
)
target_include_directories(updater-common PUBLIC common/include)

# ── Update Agent ──────────────────────────────────────────────────────────────
add_executable(updater-agent
    agent/src/main.cpp
    agent/src/UpdateAgent.cpp
)
target_include_directories(updater-agent PRIVATE agent/include)
target_link_libraries(updater-agent PRIVATE updater-common Threads::Threads)

if(WIN32)
    target_link_libraries(updater-agent PRIVATE ws2_32)
endif()

# ── Update Server ─────────────────────────────────────────────────────────────
add_executable(updater-server
    server/src/main.cpp
    server/src/UpdateServer.cpp
)
target_include_directories(updater-server PRIVATE server/include)
target_link_libraries(updater-server PRIVATE updater-common Threads::Threads)

if(WIN32)
    target_link_libraries(updater-server PRIVATE ws2_32)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
option(BUILD_TESTS "Build unit tests" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ── Install ───────────────────────────────────────────────────────────────────
install(TARGETS updater-agent updater-server DESTINATION bin)
