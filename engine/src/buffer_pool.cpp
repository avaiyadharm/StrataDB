#include "stratadb/buffer/buffer_pool.hpp"

#include <algorithm>
#include <list>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace stratadb::buffer {
using namespace storage;

namespace detail {
struct Frame {
    std::optional<Page> page;
    PageType type = PageType::free;
    std::shared_mutex latch;
    std::size_t pins = 0;
    bool dirty = false;
    bool referenced = false;
};

struct BufferState {
    BufferState(const std::filesystem::path& path, std::size_t capacity,
                ReplacementPolicy replacement, std::shared_ptr<DiskIo> io, FileFormat format)
        : disk(path, std::move(io), format), frames(capacity), positions(capacity), policy(replacement) {
        free_frames.reserve(capacity);
        for (std::size_t i = 0; i < capacity; ++i) {
            positions[i] = order.insert(order.end(), i);
            free_frames.push_back(capacity - 1 - i);
        }
    }

    void touch(std::size_t frame) {
        frames[frame].referenced = true;
        order.splice(order.begin(), order, positions[frame]);
    }

    void flush(Frame& frame) {
        if (frame.dirty) {
            disk.write(*frame.page);
            frame.dirty = false;
            ++stats.dirty_flushes;
            ++stats.disk_writes;
        }
    }

    void flush_all() {
        if (std::ranges::any_of(frames, [](const auto& frame) { return frame.pins != 0; })) {
            throw std::logic_error("Cannot flush the buffer pool with active guards");
        }
        for (auto& frame : frames) flush(frame);
    }

    std::size_t victim() {
        if (!free_frames.empty()) return free_frames.back();
        if (policy == ReplacementPolicy::lru) {
            for (auto i = order.rbegin(); i != order.rend(); ++i) {
                if (frames[*i].pins == 0) return *i;
            }
        } else {
            for (int pass = 0; pass < 2; ++pass) {
                for (std::size_t i = 0; i < frames.size(); ++i) {
                    const auto current = hand;
                    hand = (hand + 1) % frames.size();
                    auto& frame = frames[current];
                    if (frame.pins == 0 && !std::exchange(frame.referenced, false)) return current;
                }
            }
        }
        throw std::runtime_error("Buffer pool exhausted by pinned pages");
    }

    void install(std::size_t index, Page page) {
        auto& frame = frames[index];
        if (frame.page) {
            resident.erase(frame.page->id());
            ++stats.evictions;
        } else {
            free_frames.pop_back();
        }
        frame.type = page.type();
        frame.page = std::move(page);
        frame.pins = 1;
        touch(index);
    }

    DiskManager disk;
    std::vector<Frame> frames;
    std::vector<std::size_t> free_frames;
    std::map<PageId, std::size_t> resident;
    std::list<std::size_t> order;
    std::vector<std::list<std::size_t>::iterator> positions;
    ReplacementPolicy policy;
    std::size_t hand = 0;
    BufferStats stats;
    std::map<HeapOwner, std::weak_ptr<const void>> heap_owners;
    std::map<PageId, std::weak_ptr<const void>> index_owners;
    std::mutex mutex;
};
}  // namespace detail

BasicPageGuard::BasicPageGuard(std::shared_ptr<detail::BufferState> state, std::size_t frame)
    : state_(std::move(state)), frame_(frame) {}

BasicPageGuard::~BasicPageGuard() { release(); }
BasicPageGuard::BasicPageGuard(BasicPageGuard&& other) noexcept = default;
BasicPageGuard& BasicPageGuard::operator=(BasicPageGuard&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        frame_ = other.frame_;
    }
    return *this;
}

void BasicPageGuard::release() noexcept {
    if (state_) {
        auto owner = std::move(state_);
        std::lock_guard lock(owner->mutex);
        --owner->frames[frame_].pins;
    }
}

ReadPageGuard::ReadPageGuard(BasicPageGuard pin)
    : pin_(std::move(pin)), latch_(pin_.state_->frames[pin_.frame_].latch) {}

ReadPageGuard& ReadPageGuard::operator=(ReadPageGuard&& other) noexcept {
    if (this != &other) {
        latch_ = {};
        pin_ = std::move(other.pin_);
        latch_ = std::move(other.latch_);
    }
    return *this;
}

const Page& ReadPageGuard::page() const {
    if (!pin_) throw std::logic_error("Read page guard is empty");
    return *pin_.state_->frames[pin_.frame_].page;
}

WritePageGuard::WritePageGuard(BasicPageGuard pin)
    : pin_(std::move(pin)), latch_(pin_.state_->frames[pin_.frame_].latch) {}

WritePageGuard& WritePageGuard::operator=(WritePageGuard&& other) noexcept {
    if (this != &other) {
        latch_ = {};
        pin_ = std::move(other.pin_);
        latch_ = std::move(other.latch_);
    }
    return *this;
}

const Page& WritePageGuard::page() const {
    if (!pin_) throw std::logic_error("Write page guard is empty");
    return *pin_.state_->frames[pin_.frame_].page;
}

Page& WritePageGuard::dirty_page() {
    if (!pin_) throw std::logic_error("Write page guard is empty");
    std::lock_guard lock(pin_.state_->mutex);
    pin_.state_->disk.require_page_edit();
    auto& frame = pin_.state_->frames[pin_.frame_];
    frame.dirty = true;
    return *frame.page;
}

SlotId WritePageGuard::insert(std::span<const std::byte> payload) {
    return dirty_page().insert(payload);
}

void WritePageGuard::replace(SlotId slot, std::span<const std::byte> payload) {
    dirty_page().replace(slot, payload);
}

void WritePageGuard::erase(SlotId slot) { dirty_page().erase(slot); }

void WritePageGuard::redirect(SlotId slot, RecordId target) { dirty_page().redirect(slot, target); }

void WritePageGuard::set_index_payload(std::span<const std::byte> payload) {
    dirty_page().set_index_payload(payload);
}

void WritePageGuard::overwrite(const Page& replacement) {
    const auto& current = page();
    std::lock_guard lock(pin_.state_->mutex);
    pin_.state_->disk.require_page_edit();
    if (replacement.id() != current.id() || replacement.type() != current.type() ||
        !pin_.state_->disk.owns(replacement)) {
        throw std::invalid_argument("Cannot overwrite a frame with a foreign or stale page");
    }
    auto& frame = pin_.state_->frames[pin_.frame_];
    frame.page = replacement;
    frame.dirty = true;
}

BufferPool::BufferPool(const std::filesystem::path& path, std::size_t capacity,
                       ReplacementPolicy policy, std::shared_ptr<DiskIo> io, FileFormat format) {
    if (capacity == 0) throw std::invalid_argument("Buffer capacity must be positive");
    state_ = std::make_shared<detail::BufferState>(path, capacity, policy, std::move(io), format);
}

BasicPageGuard BufferPool::pin_if_allocated(PageId id) {
    auto& state = *state_;
    std::lock_guard lock(state.mutex);
    if (const auto found = state.resident.find(id); found != state.resident.end()) {
        ++state.stats.hits;
        ++state.frames[found->second].pins;
        state.touch(found->second);
        return {state_, found->second};
    }
    ++state.stats.misses;
    const auto frame = state.victim();
    auto page = state.disk.read(id);
    ++state.stats.disk_reads;
    if (page.type() == PageType::free) return {};
    state.flush(state.frames[frame]);
    state.resident.emplace(id, frame);
    state.install(frame, std::move(page));
    return {state_, frame};
}

BasicPageGuard BufferPool::pin(PageId id) {
    auto guard = pin_if_allocated(id);
    if (!guard) throw std::out_of_range("Cannot pin a free page");
    return guard;
}

ReadPageGuard BufferPool::read(PageId id) { return ReadPageGuard(pin(id)); }

std::optional<ReadPageGuard> BufferPool::read_if_allocated(PageId id) {
    auto guard = pin_if_allocated(id);
    if (!guard) return std::nullopt;
    return ReadPageGuard(std::move(guard));
}
WritePageGuard BufferPool::write(PageId id) { return WritePageGuard(pin(id)); }

WritePageGuard BufferPool::allocate(PageType type, HeapOwner owner) {
    auto& state = *state_;
    BasicPageGuard pin;
    {
        std::lock_guard lock(state.mutex);
        const auto frame = state.victim();
        state.flush(state.frames[frame]);
        // Preallocate the directory node before modifying the file.
        std::map<PageId, std::size_t> entry{{0, frame}};
        auto node = entry.extract(entry.begin());
        auto page = state.disk.allocate(type, owner);
        ++state.stats.disk_writes;
        node.key() = page.id();
        state.resident.insert(std::move(node));
        state.install(frame, std::move(page));
        pin = {state_, frame};
    }
    return WritePageGuard(std::move(pin));
}

void BufferPool::deallocate(PageId id) {
    auto& state = *state_;
    std::lock_guard lock(state.mutex);
    const auto found = state.resident.find(id);
    if (found != state.resident.end() && state.frames[found->second].pins != 0) {
        throw std::logic_error("Cannot deallocate a pinned page");
    }
    state.disk.deallocate(id);
    ++state.stats.disk_writes;
    if (found != state.resident.end()) {
        auto& frame = state.frames[found->second];
        frame.page.reset();
        frame.dirty = false;
        state.free_frames.push_back(found->second);
        state.resident.erase(found);
    }
}

void BufferPool::flush(PageId id) {
    auto& state = *state_;
    std::lock_guard lock(state.mutex);
    if (const auto found = state.resident.find(id); found != state.resident.end()) {
        auto& frame = state.frames[found->second];
        if (frame.pins != 0) throw std::logic_error("Cannot flush a pinned page");
        state.flush(frame);
    }
}

void BufferPool::flush_all() {
    std::lock_guard lock(state_->mutex);
    state_->flush_all();
}

void BufferPool::sync() {
    std::lock_guard lock(state_->mutex);
    state_->flush_all();
    state_->disk.sync();
}

std::vector<std::byte> BufferPool::committed_image(std::size_t byte_limit) const {
    std::lock_guard lock(state_->mutex);
    return state_->disk.committed_image(byte_limit);
}

void BufferPool::begin() {
    std::lock_guard lock(state_->mutex);
    state_->disk.begin();
}

void BufferPool::commit() {
    std::lock_guard lock(state_->mutex);
    state_->flush_all();
    state_->disk.commit();
}

void BufferPool::rollback() {
    auto& state = *state_;
    std::lock_guard lock(state.mutex);
    if (std::ranges::any_of(state.frames, [](const auto& frame) { return frame.pins != 0; })) {
        throw std::logic_error("Cannot roll back with active page guards");
    }
    state.disk.rollback();
    state.resident.clear();
    state.free_frames.clear();
    state.hand = 0;
    for (std::size_t i = 0; i < state.frames.size(); ++i) {
        auto& frame = state.frames[i];
        frame.page.reset();
        frame.dirty = false;
        frame.referenced = false;
        state.free_frames.push_back(state.frames.size() - i - 1);
    }
}

std::uint64_t BufferPool::page_count() const {
    std::lock_guard lock(state_->mutex);
    return state_->disk.page_count();
}

PageType BufferPool::page_type(PageId id) const {
    auto& state = *state_;
    std::lock_guard lock(state.mutex);
    if (const auto found = state.resident.find(id); found != state.resident.end()) {
        return state.frames[found->second].type;
    }
    const auto page = state.disk.read(id);
    ++state.stats.disk_reads;
    return page.type();
}

std::vector<PageId> BufferPool::heap_pages(HeapOwner owner) const {
    std::lock_guard lock(state_->mutex);
    return state_->disk.heap_pages(owner);
}

std::vector<HeapOwner> BufferPool::heap_owners() const {
    std::lock_guard lock(state_->mutex);
    return state_->disk.heap_owners();
}

FileFormat BufferPool::format() const noexcept { return state_->disk.format(); }

std::vector<FrameInfo> BufferPool::inspect_frames(std::size_t first, std::size_t limit) const {
    if (limit > 256) throw std::length_error("Frame inspection limit exceeded");
    std::lock_guard lock(state_->mutex);
    std::vector<FrameInfo> result;
    for (auto i = first; i < state_->frames.size() && result.size() < limit; ++i) {
        const auto& frame = state_->frames[i];
        result.push_back({i, {}, frame.page ? frame.type : PageType::free, frame.pins,
                          frame.dirty, frame.page && frame.referenced});
    }
    // Read the directory under its mutex without touching a writer's latched page.
    for (const auto& [page, frame] : state_->resident) {
        if (frame >= first && frame - first < result.size()) result[frame - first].page = page;
    }
    return result;
}

PageInfo BufferPool::inspect_page(PageId id) {
    const auto guard = read_if_allocated(id);
    if (!guard) return {id, PageType::free};
    const auto& page = guard->page();
    PageInfo result{id, page.type()};
    if (result.type == PageType::heap) {
        result.owner = page.heap_owner();
        result.free_bytes = page.free_space();
        for (SlotId slot = 0; slot < page.count(); ++slot) {
            const auto state = page.state(slot);
            result.slots.push_back(state);
            result.offsets.push_back(page.payload_offset(slot));
            result.lengths.push_back(state == SlotState::live || state == SlotState::internal ?
                                     page.record(slot).size() : 0);
        }
    }
    return result;
}

BufferStats BufferPool::stats() const {
    std::lock_guard lock(state_->mutex);
    return state_->stats;
}

namespace {
std::shared_ptr<const void> claim(std::weak_ptr<const void>& owner) {
    if (!owner.expired()) throw std::logic_error("Pages already have a logical owner");
    auto lease = std::make_shared<int>(0);
    owner = lease;
    return lease;
}
}  // namespace

std::shared_ptr<const void> BufferPool::claim_heap(HeapOwner owner) {
    std::lock_guard lock(state_->mutex);
    return claim(state_->heap_owners[owner]);
}

std::shared_ptr<const void> BufferPool::claim_index(PageId anchor) {
    std::lock_guard lock(state_->mutex);
    return claim(state_->index_owners[anchor]);
}

}  // namespace stratadb::buffer
