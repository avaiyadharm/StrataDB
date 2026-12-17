find_package(GTest QUIET)
if(NOT GTest_FOUND AND STRATADB_FETCH_GTEST)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        TIMEOUT 30
        INACTIVITY_TIMEOUT 15
    )
    FetchContent_MakeAvailable(googletest)
endif()

add_executable(stratadb_storage_tests storage_tests.cpp)
target_link_libraries(stratadb_storage_tests PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_storage_tests)

if(TARGET GTest::gtest_main)
    target_link_libraries(stratadb_storage_tests PRIVATE GTest::gtest_main)
    target_compile_definitions(stratadb_storage_tests PRIVATE STRATADB_USE_GTEST)
    include(GoogleTest)
    gtest_discover_tests(stratadb_storage_tests DISCOVERY_MODE PRE_TEST)
elseif(STRATADB_FETCH_GTEST)
    message(FATAL_ERROR "GoogleTest was requested but GTest::gtest_main is unavailable")
else()
    message(STATUS "GoogleTest unavailable, using the dependency-free CTest runner")
    foreach(test codec pages disk reliability buffers decoder_properties index_model index_persistence index_corruption corruption relocation model)
        add_test(NAME storage.${test} COMMAND stratadb_storage_tests ${test})
    endforeach()
endif()

add_executable(stratadb_relational_tests relational_tests.cpp)
target_link_libraries(stratadb_relational_tests PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_relational_tests)
foreach(test persistence page_reuse constraints sql compatibility corruption)
    add_test(NAME relational.${test} COMMAND stratadb_relational_tests ${test})
endforeach()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    message(STATUS "StrataDB test Python: ${Python3_EXECUTABLE} (${Python3_VERSION})")
    add_test(NAME relational.sql_differential
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/sql_differential.py" $<TARGET_FILE:stratadb_sql>)
endif()

add_executable(stratadb_transaction_tests transaction_tests.cpp)
target_link_libraries(stratadb_transaction_tests PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_transaction_tests)
foreach(test sql recovery structural failures compatibility)
    add_test(NAME transactions.${test} COMMAND stratadb_transaction_tests ${test})
endforeach()

add_executable(stratadb_session_query_tests session_query_tests.cpp)
target_link_libraries(stratadb_session_query_tests PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_session_query_tests)
foreach(test ownership admission expressions operators streaming)
    add_test(NAME sessions.${test} COMMAND stratadb_session_query_tests ${test})
    set_tests_properties(sessions.${test} PROPERTIES TIMEOUT 30)
endforeach()

add_executable(stratadb_optimizer_tests optimizer_tests.cpp)
target_link_libraries(stratadb_optimizer_tests PRIVATE stratadb_storage)
stratadb_compiler_options(stratadb_optimizer_tests)
add_test(NAME query.optimizer COMMAND stratadb_optimizer_tests optimizer)
add_test(NAME query.multiway COMMAND stratadb_optimizer_tests relational)

if(Python3_Interpreter_FOUND)
    add_test(NAME network.integration
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/network_integration.py"
            $<TARGET_FILE:stratadb_server> $<TARGET_FILE:stratadb_remote>)
    set_tests_properties(network.integration PROPERTIES TIMEOUT 45)
endif()

add_executable(stratadb_raft_tests raft_tests.cpp)
target_link_libraries(stratadb_raft_tests PRIVATE stratadb_raft)
stratadb_compiler_options(stratadb_raft_tests)
foreach(test election partition schedules persistence rpc compaction)
    add_test(NAME raft.${test} COMMAND stratadb_raft_tests ${test})
    set_tests_properties(raft.${test} PROPERTIES TIMEOUT 45)
endforeach()

add_executable(stratadb_replication_tests replication_tests.cpp)
target_link_libraries(stratadb_replication_tests PRIVATE stratadb_replication)
stratadb_compiler_options(stratadb_replication_tests)
foreach(test convergence recovery batch_recovery snapshot)
    add_test(NAME replication.${test} COMMAND stratadb_replication_tests ${test})
    set_tests_properties(replication.${test} PROPERTIES TIMEOUT 45)
endforeach()

if(Python3_Interpreter_FOUND)
    add_test(NAME replication.cancel
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/snapshot_install.py"
            $<TARGET_FILE:stratadb_replica> cancel)
    set_tests_properties(replication.cancel PROPERTIES TIMEOUT 45)
    add_test(NAME replication.install
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/snapshot_install.py"
            $<TARGET_FILE:stratadb_replica>)
    set_tests_properties(replication.install PROPERTIES TIMEOUT 60)
    add_test(NAME replication.processes
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replica_processes.py"
            $<TARGET_FILE:stratadb_replica>)
    set_tests_properties(replication.processes PROPERTIES TIMEOUT 45)
endif()

if(Python3_Interpreter_FOUND)
    add_test(NAME replication.client
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replica_client.py"
            $<TARGET_FILE:stratadb_replica>)
    set_tests_properties(replication.client PROPERTIES TIMEOUT 45)
    add_test(NAME replication.sql
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replica_sql.py"
            $<TARGET_FILE:stratadb_replica>)
    set_tests_properties(replication.sql PROPERTIES TIMEOUT 45)
    add_test(NAME studio.integration
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/studio_integration.py"
            $<TARGET_FILE:stratadb_server>)
    set_tests_properties(studio.integration PROPERTIES TIMEOUT 30)
    add_test(NAME studio.startup
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/studio_startup.py")
    set_tests_properties(studio.startup PROPERTIES TIMEOUT 30)
endif()

if(Python3_Interpreter_FOUND)
    foreach(view scheduler tree replay)
        add_test(NAME inspection.${view}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/runtime_inspection.py"
                $<TARGET_FILE:stratadb_server> ${view})
        set_tests_properties(inspection.${view} PROPERTIES TIMEOUT 120)
    endforeach()
endif()

if(Python3_Interpreter_FOUND)
    add_test(NAME studio.warehouse COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../studio/demo.py" --check --server $<TARGET_FILE:stratadb_server>)
    set_tests_properties(studio.warehouse PROPERTIES TIMEOUT 120)
endif()
