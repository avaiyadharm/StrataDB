#include "stratadb/buffer/buffer_pool.hpp"
#include "stratadb/index/b_plus_tree.hpp"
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
#include <memory>
#include <random>
#include <set>
#include <source_location>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <thread>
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

class FaultIo : public DiskIo {
public:
    ssize_t read(int fd, std::span<std::byte> bytes, off_t offset) override {
        if (interrupt_read) {
            interrupt_read = false;
            errno = EINTR;
            return -1;
        }
        return DiskIo::read(fd, bytes.first(std::min(bytes.size(), chunk)), offset);
    }

    ssize_t write(int fd, std::span<const std::byte> bytes, off_t offset) override {
        if (interrupt_write) {
            interrupt_write = false;
            errno = EINTR;
            return -1;
        }
        if (writes_before_error == 0) {
            errno = ENOSPC;
            return -1;
        }
        if (no_write_progress) return 0;
        if (writes_before_error > 0) --writes_before_error;
        return DiskIo::write(fd, bytes.first(std::min(bytes.size(), chunk)), offset);
    }

    int sync(int fd) override {
        if (fail_sync) {
            errno = EIO;
            return -1;
        }
        return DiskIo::sync(fd);
    }

    std::size_t chunk = page_size;
    int writes_before_error = -1;
    bool interrupt_read = false;
    bool interrupt_write = false;
    bool fail_sync = false;
    bool no_write_progress = false;
};

void reliability() {
    TempDatabase fixture;
    auto io = std::make_shared<FaultIo>();
    {
        DiskManager disk(fixture.path(), io);
        io->chunk = 37;
        io->interrupt_write = true;
        auto stale = disk.allocate();
        stale.insert(Bytes(20, std::byte{3}));
        disk.write(stale);
        io->interrupt_read = true;
        require(disk.read(stale.id()).record(0).size() == 20);
        disk.deallocate(stale.id());
        auto reused = disk.allocate();
        require(reused.id() == stale.id());
        require_error<std::invalid_argument>([&] { disk.write(stale); });
        const auto detached = Page::decode(reused.encode(), reused.id());
        require_error<std::invalid_argument>([&] { disk.write(detached); });
        io->fail_sync = true;
        require_error<std::system_error>([&] { disk.sync(); });
        io->fail_sync = false;
        require_error<std::logic_error>([&] { disk.write(reused); });
    }
    {
        DiskManager disk(fixture.path(), io);
        auto page = disk.read(1);
        page.insert(Bytes(400, std::byte{4}));
        io->writes_before_error = 1;
        require_error<std::system_error>([&] { disk.write(page); });
        require_error<std::logic_error>([&] { disk.allocate(); });
    }
    require_error<CorruptionError>([&] { DiskManager disk(fixture.path()); });

    TempDatabase interrupted_append;
    auto append_io = std::make_shared<FaultIo>();
    {
        DiskManager disk(interrupted_append.path(), append_io);
        append_io->chunk = 37;
        append_io->writes_before_error = 1;
        require_error<std::system_error>([&] { disk.allocate(); });
        require(disk.page_count() == 1);
    }
    require_error<CorruptionError>([&] { DiskManager disk(interrupted_append.path()); });

    TempDatabase zero_write;
    auto zero_io = std::make_shared<FaultIo>();
    {
        DiskManager disk(zero_write.path(), zero_io);
        zero_io->no_write_progress = true;
        require_error<std::runtime_error>([&] { disk.allocate(); });
        require_error<std::logic_error>([&] { disk.sync(); });
    }
    require(DiskManager(zero_write.path()).page_count() == 1);

    TempDatabase relocating;
    RecordId home{};
    {
        HeapFile heap(relocating.path());
        home = heap.insert(Bytes(100, std::byte{1}));
        heap.insert(Bytes(3600, std::byte{2}));
        std::size_t seen = 0;
        heap.for_each([&](const HeapRecord& record) {
            require(record.id == home);
            ++seen;
            return false;
        });
        require(seen == 1);
    }
    { DiskManager disk(relocating.path()); disk.allocate(); }
    auto relocation_io = std::make_shared<FaultIo>();
    {
        HeapFile heap(relocating.path(), relocation_io);
        relocation_io->writes_before_error = 1;
        require_error<std::system_error>([&] { heap.update(home, Bytes(1200, std::byte{3})); });
        require_error<std::logic_error>([&] { heap.erase(home); });
    }
    require_error<CorruptionError>([&] { HeapFile heap(relocating.path()); });
}

void decoder_properties() {
    std::mt19937 random(811);
    for (int attempt = 0; attempt < 250; ++attempt) {
        const auto length = static_cast<std::size_t>(random() % 96);
        Bytes arbitrary(length);
        for (auto& byte : arbitrary) byte = static_cast<std::byte>(random() % 256);
        try {
            const auto decoded = decode_record(arbitrary);
            require(encode_record(decoded) == arbitrary);
        } catch (const CorruptionError&) {
        }

        auto page = Page::create(7, PageType::heap);
        page.insert(arbitrary);
        auto image = page.encode();
        const auto offset = static_cast<std::size_t>(random() % image.size());
        image[offset] ^= static_cast<std::byte>(1u << (random() % 8));
        require_error<CorruptionError>([&] { Page::decode(image, 7); });
    }
}

void buffers() {
    using namespace stratadb::buffer;
    for (const auto policy : {ReplacementPolicy::lru, ReplacementPolicy::clock}) {
        TempDatabase fixture;
        PageId first{};
        {
            BufferPool pool(fixture.path(), 2, policy);
            auto writer = pool.allocate();
            first = writer.page().id();
            writer.insert(Bytes(10, std::byte{4}));
            auto second = pool.allocate();
            const auto second_id = second.page().id();
            const auto frames = pool.inspect_frames();
            require(frames.size() == 2 && frames[0].page == first && frames[0].dirty);
            require(frames[0].pins == 1 && frames[1].pins == 1 && frames[1].page == second_id);
            require_error<std::runtime_error>([&] { pool.allocate(); });
            require_error<std::logic_error>([&] { pool.deallocate(first); });
            require_error<std::logic_error>([&] { pool.sync(); });
            second = std::move(writer);
            require_error<std::logic_error>([&] { writer.page(); });
            { auto third = pool.allocate(); require(third.page().id() != first); }
            require(pool.stats().evictions == 1 && pool.stats().dirty_flushes == 0);
            second = {};
            auto reader = pool.read(first);
            auto moved = std::move(reader);
            require(moved.page().record(0).front() == std::byte{4});
            require_error<std::logic_error>([&] { reader.page(); });
            moved = {};
            const auto page = pool.inspect_page(first);
            require(page.type == PageType::heap && page.slots == std::vector<SlotState>{SlotState::live});
            pool.deallocate(second_id);
            require_error<std::out_of_range>([&] { pool.pin(second_id); });
            require(!pool.read_if_allocated(second_id));
            { auto reused = pool.allocate(); require(reused.page().id() == second_id); }
            pool.sync();
            require(pool.stats().dirty_flushes == 1);
        }
        BufferPool reopened(fixture.path(), 2, policy);
        require(reopened.read(first).page().record(0).size() == 10);
        std::vector<std::jthread> workers;
        for (int worker = 0; worker < 4; ++worker) {
            workers.emplace_back([&] {
                for (int i = 0; i < 30; ++i) {
                    auto guard = reopened.write(first);
                    const auto value = std::to_integer<unsigned>(guard.page().record(0)[0]);
                    guard.replace(0, Bytes(10, static_cast<std::byte>(value + 1)));
                }
            });
        }
        workers.clear();
        require(reopened.read(first).page().record(0)[0] == std::byte{124});
        reopened.sync();
    }

    for (const auto policy : {ReplacementPolicy::lru, ReplacementPolicy::clock}) {
        TempDatabase fixture;
        BufferPool pool(fixture.path(), 3, policy);
        PageId first{};
        {
            auto page = pool.allocate();
            first = page.page().id();
            page.insert(Bytes(10, std::byte{9}));
        }
        { auto page = pool.allocate(); }
        { auto page = pool.allocate(); }
        require(pool.read(first).page().record(0).size() == 10);
        { auto page = pool.allocate(); }
        const auto before = pool.stats();
        require(pool.read(first).page().record(0).front() == std::byte{9});
        const auto after = pool.stats();
        require((after.hits != before.hits) == (policy == ReplacementPolicy::lru));
        if (policy == ReplacementPolicy::clock) require(before.dirty_flushes == 1);
        pool.sync();
    }

    TempDatabase fixture;
    auto io = std::make_shared<FaultIo>();
    BufferPool pool(fixture.path(), 1, ReplacementPolicy::clock, io);
    PageId id{};
    {
        auto page = pool.allocate();
        id = page.page().id();
        page.insert(Bytes(10, std::byte{8}));
    }
    io->writes_before_error = 0;
    require_error<std::system_error>([&] { pool.allocate(); });
    require(pool.stats().dirty_flushes == 0 && pool.stats().evictions == 0);
    require(pool.read(id).page().record(0).front() == std::byte{8});
    io->writes_before_error = -1;
    require_error<std::logic_error>([&] { pool.sync(); });
}

void index_model() {
    using namespace stratadb::buffer;
    using namespace stratadb::index;
    for (const unsigned seed : {19u, 71u, 1729u}) {
        TempDatabase fixture;
        PageId anchor{};
        std::set<IndexEntry> expected;
        std::mt19937 random(seed);
        const auto policy = seed == 71 ? ReplacementPolicy::clock : ReplacementPolicy::lru;
        for (int round = 0; round < 3; ++round) {
            auto pool = std::make_shared<BufferPool>(fixture.path(), seed == 19 ? 2 : 8, policy);
            auto tree = round == 0 ? BPlusTree::create(pool, seed == 19 ? 3 : 7)
                                   : std::make_unique<BPlusTree>(pool, anchor);
            anchor = tree->anchor();
            for (unsigned op = 0; op < 150; ++op) {
                const auto key = static_cast<std::int64_t>(random() % 9) - 4;
                const RecordId record{static_cast<PageId>(1 + random() % 28), 0};
                const IndexEntry entry{key, record};
                if (random() % 5 < 3) {
                    require(tree->insert(key, record) == expected.insert(entry).second);
                } else {
                    require(tree->erase(key, record) == (expected.erase(entry) != 0));
                }
                if (op % 30 == 0) {
                    const auto first = expected.lower_bound({key, {}});
                    const auto last = expected.lower_bound({key + 1, {}});
                    std::vector<RecordId> matches;
                    for (auto i = first; i != last; ++i) matches.push_back(i->record);
                    require(tree->find(key) == matches);
                    require(tree->lower_bound(key) == (first == expected.end()
                                                          ? std::nullopt : std::optional{*first}));
                    require(tree->upper_bound(key) == (last == expected.end()
                                                          ? std::nullopt : std::optional{*last}));
                    require(tree->range(-2, 3) == std::vector<IndexEntry>(
                        expected.lower_bound({-2, {}}), expected.lower_bound({3, {}})));
                    tree->validate();
                }
            }
            const auto all = tree->range(-5, 5);
            require(std::ranges::equal(all, expected));
            if (round == 2) {
                for (const auto entry : all) require(tree->erase(entry.key, entry.record));
                expected.clear();
                tree->validate();
                require(tree->range(-5, 5).empty());
            }
            tree->sync();
        }
        auto pool = std::make_shared<BufferPool>(fixture.path(), 1, policy);
        BPlusTree reopened(pool, anchor);
        require(reopened.range(-5, 5).empty());
        require(reopened.insert(0, {1, 0}));
        reopened.sync();
    }
}

void index_persistence() {
    using namespace stratadb::buffer;
    using namespace stratadb::index;
    TempDatabase fixture;
    PageId anchor{};
    PageId other_anchor{};
    std::vector<RecordId> records;
    {
        auto pool = std::make_shared<BufferPool>(fixture.path(), 8);
        HeapFile heap(pool);
        require_error<std::logic_error>([&] { HeapFile duplicate(pool); });
        auto tree = BPlusTree::create(pool, 4);
        auto other = BPlusTree::create(pool, 3);
        anchor = tree->anchor();
        other_anchor = other->anchor();
        require_error<std::logic_error>([&] { BPlusTree duplicate(pool, anchor); });
        for (int i = 35; i >= 0; --i) {
            const auto id = heap.insert(Bytes(220, static_cast<std::byte>(i)));
            records.push_back(id);
            require(tree->insert(i - 20, id));
            require(other->insert(0, id));
        }
        require(tree->insert(std::numeric_limits<std::int64_t>::min(), records.front()));
        require(tree->insert(std::numeric_limits<std::int64_t>::max(), records.back()));
        require(!tree->upper_bound(std::numeric_limits<std::int64_t>::max()));
        require(tree->lower_bound(std::numeric_limits<std::int64_t>::min())->record == records.front());
        require(tree->lower_bound(std::numeric_limits<std::int64_t>::max())->record == records.back());
        require(tree->insert(100, {10000, 0}));
        const auto exists = [&](RecordId id) { return heap.get(id).has_value(); };
        require_error<CorruptionError>([&] { tree->validate(exists); });
        require(tree->erase(100, {10000, 0}));
        tree->validate(exists);
        other->validate(exists);
        const auto nodes = tree->topology();
        require(!nodes.front().leaf && nodes.front().children.front() == nodes.at(1).id);
        std::size_t entries = 0;
        PageId sibling = 0;
        for (const auto& node : nodes) {
            if (!node.leaf) continue;
            if (entries) require(sibling == node.id);
            entries += node.keys.size();
            sibling = node.next;
        }
        require(entries == 38 && sibling == 0 && tree->topology(1).size() == 1);
        heap.sync();
    }
    const auto child = ::fork();
    if (child < 0) throw std::system_error(errno, std::generic_category(), "fork index test");
    if (child == 0) {
        try {
            auto pool = std::make_shared<BufferPool>(fixture.path(), 3, ReplacementPolicy::clock);
            HeapFile heap(pool);
            BPlusTree tree(pool, anchor);
            BPlusTree other(pool, other_anchor);
            require(std::ranges::is_sorted(other.find(0)));
            require(other.find(0).size() == records.size());
            require(heap.scan().size() == records.size());
            require(tree.erase(15, records.front()));
            require(tree.insert(-100, records.front()));
            tree.sync();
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
    auto pool = std::make_shared<BufferPool>(fixture.path(), 4);
    HeapFile heap(pool);
    BPlusTree tree(pool, anchor);
    require(tree.find(15).empty());
    require(tree.find(-100) == std::vector{records.front()});
    tree.validate([&](RecordId id) { return heap.get(id).has_value(); });
}

void index_corruption() {
    using namespace stratadb::buffer;
    using namespace stratadb::index;
    TempDatabase fixture;
    PageId anchor{};
    {
        auto pool = std::make_shared<BufferPool>(fixture.path(), 1);
        auto tree = BPlusTree::create(pool, 3);
        anchor = tree->anchor();
        for (PageId page = 1; page < 15; ++page) require(tree->insert(page, {page, 0}));
        tree->sync();
        Bytes leaf;
        for (PageId page = 1; page < pool->page_count(); ++page) {
            if (pool->page_type(page) == PageType::index_leaf) {
                const auto original = pool->read(page);
                const auto bytes = original.page().index_payload();
                leaf.assign(bytes.begin(), bytes.end());
                break;
            }
        }
        require(!leaf.empty());
        pool->allocate(PageType::index_leaf).set_index_payload(leaf);
        pool->sync();
        require_error<CorruptionError>([&] { tree->validate(); });
    }
    auto pool = std::make_shared<BufferPool>(fixture.path(), 2);
    require_error<CorruptionError>([&] { BPlusTree corrupted(pool, anchor); });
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
TEST(Storage, Reliability) { reliability(); }
TEST(Storage, DecoderProperties) { decoder_properties(); }
TEST(Storage, Buffers) { buffers(); }
TEST(Storage, IndexModel) { index_model(); }
TEST(Storage, IndexPersistence) { index_persistence(); }
TEST(Storage, IndexCorruption) { index_corruption(); }
TEST(Storage, Corruption) { corruption(); }
TEST(Storage, Relocation) { relocation(); }
TEST(Storage, Model) { model(); }
#else
int main(int argc, char* argv[]) {
    const std::map<std::string_view, void (*)()> cases{
        {"codec", codec}, {"pages", pages}, {"disk", disk}, {"reliability", reliability}, {"buffers", buffers}, {"decoder_properties", decoder_properties},
        {"index_model", index_model}, {"index_persistence", index_persistence},
        {"index_corruption", index_corruption}, {"corruption", corruption},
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
