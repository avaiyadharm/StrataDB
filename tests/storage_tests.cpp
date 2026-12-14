#include "stratadb/storage/heap_file.hpp"
#include "stratadb/storage/record.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <source_location>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <variant>
#include <vector>

#ifdef STRATADB_USE_GTEST
#include <gtest/gtest.h>
#else
#include <string_view>
#endif

namespace {

using namespace stratadb::storage;

void require(bool condition,
             const std::source_location location = std::source_location::current()) {
    if (!condition) {
        throw std::runtime_error(std::string(location.file_name()) + ":" +
                                 std::to_string(location.line()) + ": failed check");
    }
}

template <typename Error, typename Operation>
void require_error(Operation operation,
                   const std::source_location location = std::source_location::current()) {
    try {
        operation();
    } catch (const Error&) {
        return;
    }
    require(false, location);
}

class TempDatabase {
public:
    TempDatabase() {
        const auto pattern = (std::filesystem::temp_directory_path() / "stratadb.XXXXXX").string();
        std::string storage = pattern;
        const char* directory = ::mkdtemp(storage.data());
        if (directory == nullptr) {
            throw std::system_error(errno, std::generic_category(), "create test directory");
        }
        path_ = std::filesystem::path(directory) / "fixture.sdb";
    }

    ~TempDatabase() {
        std::error_code error;
        std::filesystem::remove(path_, error);
        std::filesystem::remove(path_.parent_path(), error);
    }

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

void codec() {
    const std::vector<Field> fields{std::monostate{}, true, false, std::int32_t{-12},
                                    std::numeric_limits<std::int64_t>::min(), -2.5,
                                    std::string{}, std::string("a\0b", 3)};
    auto encoded = encode_record(fields);
    require(decode_record(encoded) == fields);
    const std::vector<Field> single{std::int32_t{0x1020304}};
    require(encode_record(single) == Bytes({std::byte{1}, std::byte{0}, std::byte{2},
                                           std::byte{4}, std::byte{3}, std::byte{2}, std::byte{1}}));
    require(decode_record(encode_record({})).empty());
    auto truncated = encoded;
    truncated.pop_back();
    require_error<CorruptionError>([&] { decode_record(truncated); });
    encoded.push_back(std::byte{0});
    require_error<CorruptionError>([&] { decode_record(encoded); });
    const Bytes invalid_bool{std::byte{1}, std::byte{0}, std::byte{1}, std::byte{2}};
    require_error<CorruptionError>([&] { decode_record(invalid_bool); });
    const Bytes invalid_tag{std::byte{1}, std::byte{0}, std::byte{255}};
    require_error<CorruptionError>([&] { decode_record(invalid_tag); });
    const std::vector<Field> oversized{std::string(max_record_size, 'x')};
    require_error<std::length_error>([&] { encode_record(oversized); });
}

void pages() {
    auto page = Page::create(7, PageType::heap);
    const auto first = page.insert(Bytes(120, std::byte{1}));
    const auto middle = page.insert(Bytes(250, std::byte{2}));
    const auto last = page.insert(Bytes(150, std::byte{3}));
    const auto before = page.free_space();
    page.erase(middle);
    require(page.free_space() == before + 250);
    page.replace(first, Bytes(300, std::byte{4}));
    const auto clone = page.insert(page.record(last));
    require(clone > last);
    auto reopened = Page::decode(page.encode(), 7);
    require(reopened.state(middle) == SlotState::deleted);
    require(reopened.record(first).size() == 300);
    require(reopened.record(last).front() == std::byte{3});
    require(std::ranges::equal(reopened.record(last), reopened.record(clone)));
    require_error<std::out_of_range>([&] { reopened.state(1000); });
    require_error<CorruptionError>([&] { Page::decode(page.encode(), 8); });

    auto full = Page::create(8, PageType::heap);
    require(full.insert(Bytes(max_record_size, std::byte{5})) == 0);
    require(full.free_space() == 0);
    require_error<std::length_error>([&] { full.insert({}); });
    full.erase(0);
    require(full.insert({}) == 1);
    require(Page::decode(full.encode(), 8).record(1).empty());
}

void disk() {
    TempDatabase fixture;
    {
        DiskManager manager(fixture.path());
        require_error<std::system_error>([&] { DiskManager another(fixture.path()); });
        require(manager.page_count() == 1);
        require(manager.read(0).type() == PageType::metadata);
        require_error<std::out_of_range>([&] { manager.read(1); });
        require_error<std::invalid_argument>([&] { manager.deallocate(0); });
        auto first = manager.allocate();
        auto second = manager.allocate();
        require(first.id() == 1 && second.id() == 2);
        second.insert(Bytes(32, std::byte{42}));
        manager.write(second);
        manager.deallocate(first.id());
        require_error<std::invalid_argument>([&] { manager.write(first); });
        require_error<std::invalid_argument>([&] { manager.deallocate(first.id()); });
        manager.sync();
    }
    {
        DiskManager manager(fixture.path());
        require(manager.read(1).type() == PageType::free);
        require(manager.read(2).record(0).front() == std::byte{42});
        require(manager.allocate().id() == 1);
        require(manager.page_count() == 3);
    }
    require(std::filesystem::file_size(fixture.path()) == page_size * 3);
}

void corruption() {
    TempDatabase truncated;
    { std::ofstream empty(truncated.path()); }
    require_error<CorruptionError>([&] { DiskManager manager(truncated.path()); });

    TempDatabase damaged;
    {
        HeapFile heap(damaged.path());
        heap.insert(Bytes(50, std::byte{2}));
        heap.sync();
    }
    {
        std::fstream file(damaged.path(), std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(static_cast<std::streamoff>(2 * page_size - 1));
        file.put('\x00');
        require(file.good());
    }
    require_error<CorruptionError>([&] { HeapFile heap(damaged.path()); });

    TempDatabase orphaned;
    {
        DiskManager manager(orphaned.path());
        auto page = manager.allocate();
        page.insert({}, SlotState::internal);
        manager.write(page);
        manager.sync();
    }
    require_error<CorruptionError>([&] { HeapFile heap(orphaned.path()); });

    TempDatabase dangling;
    {
        DiskManager manager(dangling.path());
        auto page = manager.allocate();
        const auto slot = page.insert({});
        page.redirect(slot, {123, 0});
        manager.write(page);
        manager.sync();
    }
    require_error<CorruptionError>([&] { HeapFile heap(dangling.path()); });
}

void relocation() {
    TempDatabase fixture;
    const Bytes small(100, std::byte{3});
    const Bytes filler(3600, std::byte{4});
    const Bytes medium(600, std::byte{5});
    const Bytes large(3500, std::byte{6});
    const Bytes maximum(max_record_size, std::byte{7});
    RecordId home{};
    RecordId neighbor{};
    RecordId target_neighbor{};
    {
        HeapFile heap(fixture.path());
        home = heap.insert(small);
        neighbor = heap.insert(filler);
        require(home.page == neighbor.page);
        require(heap.update(home, medium));
        target_neighbor = heap.insert(Bytes(3100, std::byte{8}));
        require(target_neighbor.page != home.page);
        require(heap.update(home, large));
        require(heap.get(home) == large);
        require(heap.update(home, maximum));
        require(heap.scan().size() == 3);
        require(heap.get(home) == maximum);
        require(heap.get(neighbor) == filler);
        require(!heap.get({target_neighbor.page, 0}).has_value());
        require_error<std::length_error>(
            [&] { heap.update(home, Bytes(max_record_size + 1, std::byte{0})); });
        heap.sync();
    }
    const auto child = ::fork();
    if (child < 0) {
        throw std::system_error(errno, std::generic_category(), "fork persistence test");
    }
    if (child == 0) {
        try {
            HeapFile heap(fixture.path());
            require(heap.get(home) == maximum);
            require(heap.erase(home));
            require(!heap.erase(home));
            require(!heap.update(home, small));
            require(heap.scan().size() == 2);
            heap.sync();
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            ::_exit(EXIT_FAILURE);
        }
        ::_exit(EXIT_SUCCESS);
    }
    int status = 0;
    pid_t finished;
    do {
        finished = ::waitpid(child, &status, 0);
    } while (finished == -1 && errno == EINTR);
    require(finished == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS);
    HeapFile heap(fixture.path());
    require(!heap.get(home));
    require(heap.get(neighbor) == filler);
    require(heap.get(target_neighbor) == Bytes(3100, std::byte{8}));
    const auto reused = heap.insert(small);
    require(reused.page == home.page && reused.slot != home.slot);
}

void model() {
    TempDatabase fixture;
    std::map<RecordId, Bytes> expected;
    std::mt19937 random(1256);
    for (int round = 0; round < 4; ++round) {
        HeapFile heap(fixture.path());
        for (int operation = 0; operation < 100; ++operation) {
            const auto choice = random() % 5;
            const Bytes bytes(random() % 1024, static_cast<std::byte>(random() % 256));
            if (expected.empty() || choice < 3) {
                const auto id = heap.insert(bytes);
                require(expected.emplace(id, bytes).second);
            } else {
                auto entry = expected.begin();
                std::advance(entry, static_cast<std::ptrdiff_t>(random() % expected.size()));
                if (choice == 3) {
                    require(heap.update(entry->first, bytes));
                    entry->second = bytes;
                } else {
                    const auto id = entry->first;
                    require(heap.erase(id));
                    expected.erase(entry);
                    require(!heap.get(id));
                }
            }
        }
        const auto scanned = heap.scan();
        require(scanned.size() == expected.size());
        auto entry = expected.begin();
        for (const auto& row : scanned) {
            require(row.id == entry->first && row.payload == entry->second);
            require(heap.get(row.id) == row.payload);
            ++entry;
        }
        heap.sync();
    }
    HeapFile reopened(fixture.path());
    require(reopened.scan().size() == expected.size());
    require(std::filesystem::file_size(fixture.path()) > 10 * page_size);
}

}  // namespace

#ifdef STRATADB_USE_GTEST
TEST(Storage, Codec) { codec(); }
TEST(Storage, Pages) { pages(); }
TEST(Storage, Disk) { disk(); }
TEST(Storage, Corruption) { corruption(); }
TEST(Storage, Relocation) { relocation(); }
TEST(Storage, Model) { model(); }
#else
int main(int argc, char* argv[]) {
    const std::map<std::string_view, void (*)()> cases{
        {"codec", codec}, {"pages", pages}, {"disk", disk}, {"corruption", corruption},
        {"relocation", relocation}, {"model", model},
    };
    if (argc != 2 || !cases.contains(argv[1])) {
        std::cerr << "Expected a storage test case name\n";
        return EXIT_FAILURE;
    }
    try {
        cases.at(argv[1])();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
#endif
