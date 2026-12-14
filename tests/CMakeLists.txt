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
