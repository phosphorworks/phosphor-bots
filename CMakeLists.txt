# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# phosphor-bots: the bots and services of phosphor-works. common/ is the
# library they share (HTTP, Discord's REST API and gateway, GitHub's API);
# each bot is a folder of its own.

cmake_minimum_required(VERSION 3.25)
project(phosphor-bots VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
include(GNUInstallDirs)
include(cmake/BotsDependencies.cmake)
include(cmake/BotsVersion.cmake)

find_package(CURL 7.86 REQUIRED)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
# The shared task list of nocti.
find_package(SQLite3 3.24 REQUIRED)
if(BUILD_TESTING)
    find_package(GTest REQUIRED)
    include(GoogleTest)

    # Every test binary runs in the sandbox of common/tests/TestSandbox.cpp, so that no test reaches a
    # program, a bot, an account or a file of the user.
    function(bots_test_sandbox target)
        target_sources(${target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests/TestSandbox.cpp)
        target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/common/tests)
        target_compile_definitions(${target} PRIVATE
            BOTS_SANDBOX_SCRIPT="${PROJECT_SOURCE_DIR}/common/tests/sandbox.sh"
            BOTS_TEST_BINARY="$<TARGET_FILE:${target}>")
    endfunction()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

add_subdirectory(common)
add_subdirectory(wisp)
add_subdirectory(glim)
add_subdirectory(nocti)
