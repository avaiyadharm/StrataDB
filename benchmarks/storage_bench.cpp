#include "stratadb/buffer/buffer_pool.hpp"
#include "stratadb/index/b_plus_tree.hpp"
#include "stratadb/storage/heap_file.hpp"
#include "stratadb/storage/record.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <sys/resource.h>
#include <unistd.h>

namespace {
using namespace stratadb::storage;
using namespace stratadb::buffer;
using namespace stratadb::index;
using Clock = std::chrono::steady_clock;

template<class Operation>
void measure(std::string_view name, std::size_t count, Operation operation) {
    std::vector<double> nanoseconds;
    nanoseconds.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto start = Clock::now();
        operation(i);
        nanoseconds.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count());
    }
    std::ranges::sort(nanoseconds);
    const auto at = [&](std::size_t pct) { return nanoseconds[(count - 1) * pct / 100]; };
    const auto seconds = std::accumulate(nanoseconds.begin(), nanoseconds.end(), 0.0) / 1e9;
    std::cout << name << ',' << count << ',' << static_cast<double>(count) / seconds
              << ',' << at(50) << ',' << at(95) << ',' << at(99) << '\n';
}

struct Directory {
    Directory() {
        auto pattern = (std::filesystem::temp_directory_path() / "stratadb-bench.XXXXXX").string();
        if (!::mkdtemp(pattern.data())) {
            throw std::runtime_error("Cannot create benchmark directory");
        }
        path = pattern;
    }
    ~Directory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    std::filesystem::path path;
};

void heap_workload(const std::filesystem::path& file, std::size_t count) {
    const Bytes initial(96, std::byte{17});
    const Bytes replacement(96, std::byte{23});
    const Bytes large(4000, std::byte{31});
    std::vector<RecordId> ids(count);
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 random(1729);
    std::shuffle(order.begin(), order.end(), random);
    {
        HeapFile heap(file);
        measure("heap_insert", count, [&](auto i) { ids[i] = heap.insert(initial); });
        measure("heap_lookup", count, [&](auto i) {
            if (heap.get(ids[order[i]]) != initial) throw std::runtime_error("Lookup mismatch");
        });
        measure("heap_update", count, [&](auto i) {
            if (!heap.update(ids[order[i]], replacement)) throw std::runtime_error("Update failed");
        });
        measure("heap_grow", std::min(count / 10, std::size_t{250}), [&](auto i) {
            if (!heap.update(ids[order[i]], large)) throw std::runtime_error("Growth failed");
        });
        measure("heap_scan", 5, [&](auto) {
            if (heap.scan().size() != count) throw std::runtime_error("Scan mismatch");
        });
        measure("heap_stream", 5, [&](auto) {
            std::size_t seen = 0;
            heap.for_each([&](const HeapRecord&) { ++seen; return true; });
            if (seen != count) throw std::runtime_error("Streaming scan mismatch");
        });
        measure("heap_sync", 1, [&](auto) { heap.sync(); });
    }
    measure("heap_reopen", 5, [&](auto) { HeapFile heap(file); });
    std::cerr << "heap_file_bytes=" << std::filesystem::file_size(file) << '\n';
}
void cache_workload(const std::filesystem::path& file, std::size_t operations, ReplacementPolicy policy) {
    const std::string label = policy == ReplacementPolicy::lru ? "lru" : "clock";
    constexpr PageId dataset = 256;
    constexpr std::size_t frames = 32;
    const Bytes payload(96, std::byte{21});
    {
        DiskManager disk(file);
        for (PageId i = 1; i <= dataset; ++i) {
            auto page = disk.allocate();
            page.insert(payload);
            disk.write(page);
        }
        disk.sync();
    }
    BufferPool pool(file, frames, policy);
    std::mt19937 random(1729);
    std::vector<PageId> trace(operations);
    for (std::size_t i = 0; i < trace.size(); ++i) {
        trace[i] = i % 5 == 0 ? static_cast<PageId>(i / 5 % dataset + 1)
                              : static_cast<PageId>(1 + random() % 24);
    }
    measure("cache_" + label, operations, [&](std::size_t i) {
        if (i % 10 == 0) {
            pool.write(trace[i]).replace(0, payload);
        } else if (pool.read(trace[i]).page().record(0).size() != payload.size()) {
            throw std::runtime_error("Cache read mismatch");
        }
    });
    pool.sync();
    const auto stats = pool.stats();
    std::cerr << "cache=" << label << ",hits=" << stats.hits << ",misses=" << stats.misses
              << ",evictions=" << stats.evictions << ",dirty_flushes=" << stats.dirty_flushes
              << ",reads=" << stats.disk_reads << ",writes=" << stats.disk_writes << '\n';
}

void index_workload(const std::filesystem::path& file, std::size_t count) {
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 random(1729);
    std::shuffle(order.begin(), order.end(), random);

    auto pages = std::make_shared<BufferPool>(file, 64);
    HeapFile heap(pages);
    std::vector<RecordId> ids;
    ids.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        ids.push_back(heap.insert(encode_record(std::array<Field, 1>{static_cast<std::int64_t>(i)})));
    }
    auto tree = BPlusTree::create(pages);
    measure("index_insert", count, [&](std::size_t i) {
        const auto key = order[i];
        if (!tree->insert(static_cast<std::int64_t>(key), ids[key])) {
            throw std::runtime_error("Index insert failed");
        }
    });
    tree->sync();
    const auto queries = std::min(count, std::size_t{128});
    measure("indexed_lookup", queries, [&](std::size_t i) {
        const auto key = order[i];
        const auto result = tree->find(static_cast<std::int64_t>(key));
        if (result.size() != 1 || result.front() != ids[key] || !heap.get(result.front())) {
            throw std::runtime_error("Index lookup mismatch");
        }
    });
    measure("sequential_lookup", queries, [&](std::size_t i) {
        const auto key = order[i];
        std::optional<RecordId> result;
        heap.for_each([&](const HeapRecord& record) {
            if (std::get<std::int64_t>(decode_record(record.payload).front()) !=
                static_cast<std::int64_t>(key)) return true;
            result = record.id;
            return false;
        });
        if (result != ids[key]) throw std::runtime_error("Heap lookup mismatch");
    });
    tree->validate();
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const auto count = argc > 1 ? std::stoull(argv[1]) : 5000;
        if (count < 10 || count > 1000000) throw std::invalid_argument("Record count must be 10–1000000");
        const std::string_view mode = argc > 2 ? argv[2] : "all";
        if (mode != "all" && mode != "heap" && mode != "cache" && mode != "index") {
            throw std::invalid_argument("Workload must be all, heap, cache, or index");
        }
        const auto size = static_cast<std::size_t>(count);
        const Directory directory;
        std::cout << "workload,operations,ops_per_second,p50_ns,p95_ns,p99_ns\n";
        if (mode == "all" || mode == "heap") heap_workload(directory.path / "heap.sdb", size);
        if (mode == "all" || mode == "cache") {
            cache_workload(directory.path / "lru.sdb", size, ReplacementPolicy::lru);
            cache_workload(directory.path / "clock.sdb", size, ReplacementPolicy::clock);
        }
        if (mode == "all" || mode == "index") index_workload(directory.path / "index.sdb", size);
        rusage usage{};
        if (::getrusage(RUSAGE_SELF, &usage) == 0) {
#ifdef __APPLE__
            std::cerr << "peak_rss_bytes=" << usage.ru_maxrss << '\n';
#else
            std::cerr << "peak_rss_bytes=" << usage.ru_maxrss * 1024L << '\n';
#endif
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
