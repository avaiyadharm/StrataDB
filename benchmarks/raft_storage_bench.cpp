#include "stratadb/raft/file_storage.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <ratio>
#include <stdexcept>
#include <string>
#include <system_error>

#include <unistd.h>

namespace {
using namespace stratadb::raft;
using Clock = std::chrono::steady_clock;
constexpr std::size_t repeats = 15;
using Samples = std::array<double, repeats>;

struct Directory {
    std::string path = (std::filesystem::temp_directory_path() / "stratadb-raft-scale-XXXXXX").string();
    Directory() { if (!::mkdtemp(path.data())) throw std::runtime_error("mkdtemp failed"); }
    ~Directory() { std::error_code error; std::filesystem::remove_all(path, error); }
};

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

void measure(const std::filesystem::path& path, std::size_t initial_count) {
    const Membership membership{1, {1, 2, 3}};
    FileStorage store(path);
    PersistentState state{1, 1, {}};
    const Entry item{1, EntryKind::command, std::string(64, 'x')};
    state.log.assign(initial_count, item);
    state.log.reserve(initial_count + repeats);
    store.save(membership, state);
    Samples save{}, load{};
    for (std::size_t i = 0; i < repeats; ++i) {
        state.log.push_back(item);
        auto at = Clock::now();
        store.save(membership, state);
        save[i] = elapsed(at);
        at = Clock::now();
        const auto checked = store.load(membership);
        load[i] = elapsed(at);
        if (checked != state) throw std::runtime_error("Raft state did not round-trip");
    }
    std::ranges::sort(save);
    std::ranges::sort(load);
    std::cout << initial_count << ',' << repeats << ',' << std::filesystem::file_size(path)
              << ',' << save[repeats / 2] << ',' << load[repeats / 2] << '\n';
}
}  // namespace

int main() {
    try {
        const Directory root;
        std::cout << "initial_entries,repetitions,final_image_bytes,save_p50_us,reload_p50_us\n";
        for (const std::size_t count : {100u, 1000u, 5000u}) {
            measure(std::filesystem::path(root.path) / std::to_string(count), count);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
