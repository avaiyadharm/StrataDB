find_package(Threads REQUIRED)

add_library(stratadb_storage STATIC
    src/b_plus_tree.cpp
    src/buffer_pool.cpp
    src/database.cpp
    src/disk_manager.cpp
    src/heap_file.cpp
    src/page.cpp
    src/plan.cpp
    src/record.cpp
    src/redo_log.cpp
    src/sql.cpp
    src/sql_expression.cpp
    src/sql_group.cpp
    src/session.cpp
)
target_include_directories(stratadb_storage PUBLIC include)
target_link_libraries(stratadb_storage PUBLIC Threads::Threads)
target_compile_features(stratadb_storage PUBLIC cxx_std_20)
stratadb_compiler_options(stratadb_storage)
