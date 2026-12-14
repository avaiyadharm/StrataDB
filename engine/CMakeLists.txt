add_library(stratadb_storage STATIC
    src/disk_manager.cpp
    src/heap_file.cpp
    src/page.cpp
    src/record.cpp
)
target_include_directories(stratadb_storage PUBLIC include)
target_compile_features(stratadb_storage PUBLIC cxx_std_20)
stratadb_compiler_options(stratadb_storage)
