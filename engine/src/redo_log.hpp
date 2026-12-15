#pragma once

#include "stratadb/storage/disk_manager.hpp"

namespace stratadb::storage {

inline constexpr std::size_t max_transaction_pages = 16384;
using PageOverlay = std::map<PageId, PageImage>;

void recover_redo(const std::filesystem::path& path, int database, DiskIo& io, const DatabaseIdentity& identity);
void commit_redo(const std::filesystem::path& path, int database, DiskIo& io,
                 const DatabaseIdentity& identity, std::uint64_t previous_pages, std::uint64_t pages, const PageOverlay& overlay);

}  // namespace stratadb::storage
