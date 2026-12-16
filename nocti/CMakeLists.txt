# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

bots_version_header(Nocti)

add_library(nocti_core STATIC
    src/AskRules.cpp
    src/Away.cpp
    src/Card.cpp
    src/Cli.cpp
    src/Config.cpp
    src/DirCheck.cpp
    src/Direct.cpp
    src/Fleet.cpp
    src/Needs.cpp
    src/Nocti.cpp
    src/Outbound.cpp
    src/People.cpp
    src/Persona.cpp
    src/Preharness.cpp
    src/Route.cpp
    src/Rows.cpp
    src/Session.cpp
    src/SlotWatch.cpp
    src/Status.cpp
    src/TaskTools.cpp
    src/Tasks.cpp
    src/Tavi.cpp
    src/Usage.cpp
)
target_include_directories(nocti_core PUBLIC src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(nocti_core PUBLIC bots_common SQLite::SQLite3)

add_executable(nocti src/main.cpp)
target_link_libraries(nocti PRIVATE nocti_core)
install(TARGETS nocti RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
    add_executable(nocti_tests
        tests/AskRulesTest.cpp
        tests/AwayTest.cpp
        tests/CardTest.cpp
        tests/CliTest.cpp
        tests/ConfigTest.cpp
        tests/DirCheckTest.cpp
        tests/DirectTest.cpp
        tests/FleetTest.cpp
        tests/NeedsTest.cpp
        tests/NoctiTest.cpp
        tests/OutboundTest.cpp
        tests/PeopleTest.cpp
        tests/PersonaTest.cpp
        tests/PreharnessTest.cpp
        tests/RouteTest.cpp
        tests/RowsTest.cpp
        tests/SessionTest.cpp
        tests/SlotWatchTest.cpp
        tests/StatusTest.cpp
        tests/TaskToolsTest.cpp
        tests/TasksTest.cpp
        tests/TaviTest.cpp
        tests/UsageTest.cpp
    )
    target_link_libraries(nocti_tests PRIVATE nocti_core GTest::gtest_main)
    # The example persona of dist/ is checked as the bot reads it.
    target_compile_definitions(nocti_tests PRIVATE NOCTI_DIST_DIR="${PROJECT_SOURCE_DIR}/dist"
                                                   NOCTI_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
    bots_test_sandbox(nocti_tests)
    gtest_discover_tests(nocti_tests)
endif()
