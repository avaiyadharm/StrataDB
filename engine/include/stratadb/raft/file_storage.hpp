#pragma once

#include "stratadb/raft/node.hpp"

#include <filesystem>

namespace stratadb::raft {

class FileStorage final : public Storage {
public:
    explicit FileStorage(std::filesystem::path file);
    ~FileStorage() override;
    FileStorage(const FileStorage&) = delete;
    FileStorage& operator=(const FileStorage&) = delete;

    PersistentState load(const Membership& membership) override;
    void save(const Membership& membership, const PersistentState& state) override;

private:
    std::filesystem::path file_;
    int lock_ = -1;
};

}  // namespace stratadb::raft
