#include "stratadb/storage/heap_file.hpp"
#include "stratadb/storage/record.hpp"

#include <array>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

int main(int argc, char* argv[]) {
    using namespace stratadb::storage;

    const std::string_view command = argc > 1 ? argv[1] : "";
    if ((command != "append" || argc != 4) && (command != "list" || argc != 3)) {
        std::cerr << "Usage: storage_demo append DATABASE NAME | storage_demo list DATABASE\n";
        return EXIT_FAILURE;
    }

    try {
        const std::filesystem::path path(argv[2]);
        if (command == "list" && !std::filesystem::is_regular_file(path)) {
            throw std::invalid_argument("Provide the path to an existing database file");
        }
        HeapFile heap(path);
        if (command == "append") {
            const std::array<Field, 1> record{std::string(argv[3])};
            const auto id = heap.insert(encode_record(record));
            heap.sync();
            std::cout << id.page << '/' << id.slot << '\n';
        } else {
            for (const auto& row : heap.scan()) {
                const auto fields = decode_record(row.payload);
                if (fields.size() != 1 || !std::holds_alternative<std::string>(fields.front())) {
                    throw std::runtime_error("Expected a single VARCHAR per demo record");
                }
                std::cout << row.id.page << '/' << row.id.slot << '\t'
                          << std::get<std::string>(fields.front()) << '\n';
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
