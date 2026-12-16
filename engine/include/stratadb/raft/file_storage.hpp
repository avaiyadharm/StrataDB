#pragma once

#include "stratadb/raft/node.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace stratadb::raft {

inline constexpr std::size_t cluster_uuid_size = 36;
void validate_cluster_uuid(std::string_view uuid);

class FileStorage final : public Storage {
public:
    explicit FileStorage(std::filesystem::path file, std::string cluster_uuid = {});
    ~FileStorage() override;
    FileStorage(const FileStorage&) = delete;
    FileStorage& operator=(const FileStorage&) = delete;

    PersistentState load(const Membership& membership) override;
    void save(const Membership& membership, const PersistentState& state) override;

private:
    std::filesystem::path file_;
    std::string cluster_uuid_;
    int lock_ = -1;
};

}  // namespace stratadb::raft
