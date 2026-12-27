# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later

bots_version_header(Nocti)

add_library(nocti_core STATIC
    src/AskRules.cpp
    src/Away.cpp
    src/Bridge.cpp
    src/Card.cpp
    src/Cli.cpp
    src/Config.cpp
    src/DirCheck.cpp
    src/Direct.cpp
    src/Fleet.cpp
    src/Mailbox.cpp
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
    src/Verifier.cpp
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
        tests/BridgeTest.cpp
        tests/CardTest.cpp
        tests/CliTest.cpp
        tests/ConfigTest.cpp
        tests/DirCheckTest.cpp
        tests/DirectTest.cpp
        tests/FleetConfigTest.cpp
        tests/FleetTest.cpp
        tests/MailboxTest.cpp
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
        tests/VerifierTest.cpp
    )
    target_link_libraries(nocti_tests PRIVATE nocti_core GTest::gtest_main)
    # The example persona of dist/ is checked as the bot reads it.
    # The sample of the Afterglow configuration and the manifest of the `bots` package are checked too.
    target_compile_definitions(nocti_tests PRIVATE NOCTI_DIST_DIR="${PROJECT_SOURCE_DIR}/dist"
                                                   NOCTI_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests"
                                                   NOCTI_PACKAGE_DIR="${PROJECT_SOURCE_DIR}/afterglow/bots")
    bots_test_sandbox(nocti_tests)
    gtest_discover_tests(nocti_tests)

    # The built program with --help, -h and wrong command lines: each one ends at once and starts no server.
    add_test(NAME NoctiCommandLine
             COMMAND sh ${PROJECT_SOURCE_DIR}/common/tests/sandbox.sh
                     sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/command_line.sh $<TARGET_FILE:nocti>)
    set_tests_properties(NoctiCommandLine PROPERTIES TIMEOUT 120)

    # The task list of the test of the `bots` package, made through Tasks.cpp.
    add_executable(nocti_package_fixture tests/PackageFixture.cpp)
    target_link_libraries(nocti_package_fixture PRIVATE nocti_core)

    # The `bots` package in an Afterglow of its own, in a nested desktop. The test skips unless the
    # environment names the Afterglow to test with (see the script).
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME BotsPackage
                 COMMAND Python3::Interpreter -I ${PROJECT_SOURCE_DIR}/afterglow/tests/package_test.py
                         --nocti $<TARGET_FILE:nocti> --fixture $<TARGET_FILE:nocti_package_fixture>)
        # Alone: it starts a compositor and waits for a window, and a loaded machine slows both.
        set_tests_properties(BotsPackage PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE)
    endif()
endif()
