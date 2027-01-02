#include "slash/render/pso_cache.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace slash::render {
namespace {

constexpr std::array<char, 4> kMagic = {'S', 'L', 'P', 'C'};
constexpr std::uint32_t kFormatVersion = 1U;
constexpr std::size_t kDigestSize = 64U;
constexpr std::size_t kHeaderSize = 4U + 4U + kDigestSize + 8U + kDigestSize;
constexpr std::size_t kMaxSerializedKeyLength = 65536U;
constexpr std::uint32_t kMaxEntries = 1U << 20U;
constexpr std::size_t kMinKeyEntryBytes = (4U * 4U) + 4U;
constexpr std::size_t kMinBlobEntryBytes = 4U + 8U;

void append_u8(std::string& out, std::uint8_t value) {
    out.push_back(static_cast<char>(value));
}

void append_u32(std::string& out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32U; shift += 8U) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

void append_u64(std::string& out, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64U; shift += 8U) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

bool append_string(std::string& out, std::string_view text) {
    if (text.size() > kMaxSerializedKeyLength) {
        return false;
    }
    append_u32(out, static_cast<std::uint32_t>(text.size()));
    out.append(text.data(), text.size());
    return true;
}

bool read_u8(std::string_view bytes, std::size_t& cursor, std::uint8_t& out) {
    if (cursor >= bytes.size()) {
        return false;
    }
    out = static_cast<std::uint8_t>(bytes[cursor]);
    ++cursor;
    return true;
}

bool read_u32(std::string_view bytes, std::size_t& cursor, std::uint32_t& out) {
    if (bytes.size() - cursor < 4U) {
        return false;
    }
    out = 0;
    for (unsigned i = 0; i < 4U; ++i) {
        out |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[cursor + i])) << (i * 8U);
    }
    cursor += 4U;
    return true;
}

bool read_u64(std::string_view bytes, std::size_t& cursor, std::uint64_t& out) {
    if (bytes.size() - cursor < 8U) {
        return false;
    }
    out = 0;
    for (unsigned i = 0; i < 8U; ++i) {
        out |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(bytes[cursor + i])) << (i * 8U);
    }
    cursor += 8U;
    return true;
}

bool read_string(std::string_view bytes, std::size_t& cursor, std::string& out,
                 std::size_t max_len = kMaxSerializedKeyLength) {
    std::uint32_t len = 0;
    if (!read_u32(bytes, cursor, len) || len > max_len || bytes.size() - cursor < len) {
        return false;
    }
    out.assign(bytes.data() + cursor, len);
    cursor += len;
    return true;
}

std::string fingerprint_digest(const PsoCacheFingerprint& fp) {
    std::string buf;
    append_u8(buf, static_cast<std::uint8_t>(fp.backend));
    append_u32(buf, fp.engine_version);
    append_u32(buf, static_cast<std::uint32_t>(fp.driver.size()));
    buf.append(fp.driver);
    append_u32(buf, static_cast<std::uint32_t>(fp.device_name.size()));
    buf.append(fp.device_name);
    return sha256_hex(buf);
}

std::uint64_t current_pid() {
#ifdef _WIN32
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

}

PsoCache::PsoCache(PsoCacheFingerprint fingerprint, std::size_t max_bytes)
    : fingerprint_(std::move(fingerprint)), max_bytes_(max_bytes) {}

std::size_t PsoCache::max_bytes() const {
    const std::scoped_lock lock(mutex_);
    return max_bytes_;
}

void PsoCache::set_max_bytes(std::size_t max_bytes) {
    const std::scoped_lock lock(mutex_);
    max_bytes_ = max_bytes;
    evict_locked();
}

void PsoCache::record_key(const PipelineKey& key) {
    const std::scoped_lock lock(mutex_);
    if (std::ranges::find(keys_, key) == keys_.end()) {
        keys_.push_back(key);
    }
}

std::vector<PipelineKey> PsoCache::keys() const {
    const std::scoped_lock lock(mutex_);
    return keys_;
}

void PsoCache::evict_locked() {
    if (max_bytes_ == 0U) {
        return;
    }
    while (bytes_used_ > max_bytes_ && !lru_.empty()) {
        const std::string victim = lru_.back();
        lru_.pop_back();
        if (const auto it = blobs_.find(victim); it != blobs_.end()) {
            const std::uint64_t sz = it->second.data.size();
            bytes_used_ = bytes_used_ >= sz ? bytes_used_ - sz : 0U;
            blobs_.erase(it);
            ++evictions_;
        }
    }
}

void PsoCache::put_blob(std::string_view key, std::span<const std::uint8_t> data) {
    if (key.empty() || key.size() > kMaxSerializedKeyLength) {
        return;
    }
    const std::scoped_lock lock(mutex_);
    if (max_bytes_ > 0U && data.size() > max_bytes_) {
        if (const auto it = blobs_.find(key); it != blobs_.end()) {
            const std::uint64_t old_sz = it->second.data.size();
            bytes_used_ = bytes_used_ >= old_sz ? bytes_used_ - old_sz : 0U;
            lru_.erase(it->second.lru_it);
            blobs_.erase(it);
        }
        return;
    }
    if (const auto it = blobs_.find(key); it != blobs_.end()) {
        const std::uint64_t old_sz = it->second.data.size();
        bytes_used_ = bytes_used_ >= old_sz ? bytes_used_ - old_sz : 0U;
        it->second.data.assign(data.begin(), data.end());
        bytes_used_ += it->second.data.size();
        lru_.splice(lru_.begin(), lru_, it->second.lru_it);
    } else {
        std::string key_str(key);
        lru_.push_front(key_str);
        BlobEntry entry{
            .data = std::vector<std::uint8_t>(data.begin(), data.end()),
            .lru_it = lru_.begin(),
        };
        bytes_used_ += entry.data.size();
        blobs_.emplace(std::move(key_str), std::move(entry));
    }
    evict_locked();
}

std::optional<std::vector<std::uint8_t>> PsoCache::get_blob(std::string_view key) {
    const std::scoped_lock lock(mutex_);
    const auto it = blobs_.find(key);
    if (it == blobs_.end()) {
        ++misses_;
        return std::nullopt;
    }
    ++hits_;
    lru_.splice(lru_.begin(), lru_, it->second.lru_it);
    return it->second.data;
}

void PsoCache::clear() {
    const std::scoped_lock lock(mutex_);
    keys_.clear();
    lru_.clear();
    blobs_.clear();
    bytes_used_ = 0U;
}

Result<std::string> PsoCache::serialize() const {
    const std::scoped_lock lock(mutex_);
    if (keys_.size() > kMaxEntries || lru_.size() > kMaxEntries) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache exceeds maximum entry limit");
    }
    std::string payload;
    append_u32(payload, static_cast<std::uint32_t>(keys_.size()));
    for (const PipelineKey& k : keys_) {
        if (!append_string(payload, k.pass) || !append_string(payload, k.target) ||
            !append_string(payload, k.shader) || !append_string(payload, k.kind)) {
            return make_error(ErrorCode::InvalidArgument,
                              "PSO cache key field exceeds maximum serialized length");
        }
        append_u8(payload, static_cast<std::uint8_t>(k.cull));
        append_u8(payload, static_cast<std::uint8_t>(k.blend));
        append_u8(payload, k.blended ? 1U : 0U);
        append_u8(payload, k.clustered ? 1U : 0U);
    }
    append_u32(payload, static_cast<std::uint32_t>(lru_.size()));
    for (const std::string& key : lru_) {
        const auto it = blobs_.find(key);
        if (it == blobs_.end()) {
            continue;
        }
        if (!append_string(payload, key)) {
            return make_error(ErrorCode::InvalidArgument,
                              "PSO cache blob key exceeds maximum serialized length");
        }
        append_u64(payload, static_cast<std::uint64_t>(it->second.data.size()));
        if (!it->second.data.empty()) {
            payload.append(reinterpret_cast<const char*>(it->second.data.data()),
                           it->second.data.size());
        }
    }

    const std::string fp_hash = fingerprint_digest(fingerprint_);
    const std::string payload_hash = sha256_hex(payload);

    std::string out;
    out.reserve(kHeaderSize + payload.size());
    out.append(kMagic.data(), kMagic.size());
    append_u32(out, kFormatVersion);
    out.append(fp_hash.data(), kDigestSize);
    append_u64(out, static_cast<std::uint64_t>(payload.size()));
    out.append(payload_hash.data(), kDigestSize);
    out.append(payload);
    return out;
}

Result<bool> PsoCache::deserialize(std::string_view bytes) {
    if (bytes.size() < kHeaderSize) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache file is truncated");
    }
    if (std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache has invalid magic header");
    }
    std::size_t cursor = 4U;
    std::uint32_t version = 0;
    if (!read_u32(bytes, cursor, version) || version != kFormatVersion) {
        return false;
    }
    const std::string expected_fp = fingerprint_digest(fingerprint_);
    if (bytes.substr(cursor, kDigestSize) != expected_fp) {
        return false;
    }
    cursor += kDigestSize;
    std::uint64_t payload_len = 0;
    if (!read_u64(bytes, cursor, payload_len)) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache header is truncated");
    }
    const std::string_view stored_hash = bytes.substr(cursor, kDigestSize);
    cursor += kDigestSize;

    if (payload_len != bytes.size() - cursor) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache payload length mismatch");
    }
    const std::string_view payload = bytes.substr(cursor);
    if (sha256_hex(payload) != stored_hash) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache integrity checksum mismatch");
    }

    std::size_t pcur = 0;
    std::uint32_t key_count = 0;
    if (!read_u32(payload, pcur, key_count) || key_count > kMaxEntries ||
        key_count > (payload.size() - pcur) / kMinKeyEntryBytes) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache key count is invalid");
    }
    std::vector<PipelineKey> loaded_keys;
    loaded_keys.reserve(key_count);
    for (std::uint32_t i = 0; i < key_count; ++i) {
        PipelineKey k;
        std::uint8_t cull = 0;
        std::uint8_t blend = 0;
        std::uint8_t blended = 0;
        std::uint8_t clustered = 0;
        if (!read_string(payload, pcur, k.pass) || !read_string(payload, pcur, k.target) ||
            !read_string(payload, pcur, k.shader) || !read_string(payload, pcur, k.kind) ||
            !read_u8(payload, pcur, cull) || !read_u8(payload, pcur, blend) ||
            !read_u8(payload, pcur, blended) || !read_u8(payload, pcur, clustered)) {
            return make_error(ErrorCode::InvalidArgument, "PSO cache key entry is truncated");
        }
        if (cull > static_cast<std::uint8_t>(CullMode::Disabled) ||
            blend > static_cast<std::uint8_t>(BlendMode::PremulAlpha) || blended > 1U ||
            clustered > 1U) {
            return make_error(ErrorCode::InvalidArgument, "PSO cache key enum value is invalid");
        }
        k.cull = static_cast<CullMode>(cull);
        k.blend = static_cast<BlendMode>(blend);
        k.blended = blended != 0U;
        k.clustered = clustered != 0U;
        loaded_keys.push_back(std::move(k));
    }

    std::uint32_t blob_count = 0;
    if (!read_u32(payload, pcur, blob_count) || blob_count > kMaxEntries ||
        blob_count > (payload.size() - pcur) / kMinBlobEntryBytes) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache blob count is invalid");
    }
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> loaded_blobs;
    loaded_blobs.reserve(blob_count);
    for (std::uint32_t i = 0; i < blob_count; ++i) {
        std::string bkey;
        std::uint64_t blen = 0;
        if (!read_string(payload, pcur, bkey) || !read_u64(payload, pcur, blen) ||
            blen > payload.size() - pcur) {
            return make_error(ErrorCode::InvalidArgument, "PSO cache blob entry is truncated");
        }
        std::vector<std::uint8_t> data(static_cast<std::size_t>(blen));
        if (blen > 0U) {
            std::memcpy(data.data(), payload.data() + pcur, static_cast<std::size_t>(blen));
            pcur += static_cast<std::size_t>(blen);
        }
        loaded_blobs.emplace_back(std::move(bkey), std::move(data));
    }
    if (pcur != payload.size()) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache has trailing bytes");
    }

    const std::scoped_lock lock(mutex_);
    keys_.clear();
    lru_.clear();
    blobs_.clear();
    bytes_used_ = 0U;
    for (PipelineKey& k : loaded_keys) {
        if (std::ranges::find(keys_, k) == keys_.end()) {
            keys_.push_back(std::move(k));
        }
    }
    for (auto& [bkey, bdata] : loaded_blobs) {
        if (blobs_.contains(bkey)) {
            continue;
        }
        if (max_bytes_ > 0U && bdata.size() > max_bytes_) {
            continue;
        }
        lru_.push_back(bkey);
        auto it = std::prev(lru_.end());
        bytes_used_ += bdata.size();
        blobs_.emplace(std::move(bkey), BlobEntry{.data = std::move(bdata), .lru_it = it});
    }
    evict_locked();
    return true;
}

Result<void> PsoCache::save_file(std::string_view path) const {
    if (path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache path is empty");
    }
    auto bytes = serialize();
    if (!bytes) {
        return bytes.error();
    }
    const std::string target(path);
    if (const std::size_t slash = target.find_last_of("/\\");
        slash != std::string::npos && slash > 0U) {
        if (auto mk = platform::create_directories(target.substr(0U, slash)); !mk) {
            return mk.error();
        }
    }
    static std::atomic<std::uint64_t> seq{0};
    const auto stamp =
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string tmp = target + ".tmp-" + std::to_string(current_pid()) + "-" +
                            std::to_string(stamp) + "-" +
                            std::to_string(seq.fetch_add(1U, std::memory_order_relaxed));
    if (auto written = platform::write_file(tmp, bytes.value()); !written) {
        (void)platform::remove_file(tmp);
        return written.error();
    }
    if (auto renamed = platform::rename_file(tmp, target); !renamed) {
        (void)platform::remove_file(tmp);
        return renamed.error();
    }
    return {};
}

Result<bool> PsoCache::load_file(std::string_view path) {
    if (path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "PSO cache path is empty");
    }
    if (!platform::exists(std::string(path))) {
        return false;
    }
    auto bytes = platform::read_file(std::string(path));
    if (!bytes) {
        return bytes.error();
    }
    return deserialize(bytes.value());
}

PsoCacheStats PsoCache::stats() const {
    const std::scoped_lock lock(mutex_);
    return {
        .hits = hits_,
        .misses = misses_,
        .stored_blobs = blobs_.size(),
        .stored_keys = keys_.size(),
        .bytes_used = bytes_used_,
        .evictions = evictions_,
        .warmed = warmed_,
    };
}

void PsoCache::note_warmed(std::uint64_t count) {
    const std::scoped_lock lock(mutex_);
    warmed_ += count;
}

PsoPrewarmer::~PsoPrewarmer() {
    cancel();
    wait();
}

void PsoPrewarmer::start(std::vector<PipelineKey> keys, Builder builder, jobs::Pool* pool,
                         PsoCache* cache) {
    wait();
    cancelled_.store(false, std::memory_order_release);
    completed_.store(0U, std::memory_order_release);
    failed_.store(0U, std::memory_order_release);
    if (keys.empty() || !builder) {
        total_.store(0U, std::memory_order_release);
        const std::scoped_lock lock(state_mutex_);
        pool_ = nullptr;
        group_id_ = 0U;
        has_group_ = false;
        return;
    }
    total_.store(static_cast<std::uint32_t>(keys.size()), std::memory_order_release);

    auto shared_keys = std::make_shared<std::vector<PipelineKey>>(std::move(keys));
    auto shared_builder = std::make_shared<Builder>(std::move(builder));
    auto run_item = [this, shared_keys, shared_builder, cache](std::size_t index) {
        if (cancelled_.load(std::memory_order_acquire)) {
            return;
        }
        const PipelineKey& key = (*shared_keys)[index];
        const Result<void> res = (*shared_builder)(key);
        if (res.ok()) {
            if (cache != nullptr) {
                cache->record_key(key);
                cache->note_warmed(1U);
            }
            completed_.fetch_add(1U, std::memory_order_release);
        } else {
            failed_.fetch_add(1U, std::memory_order_release);
        }
    };

    if (pool != nullptr && pool->thread_count() > 0) {
        const std::scoped_lock lock(state_mutex_);
        pool_ = pool;
        group_id_ = pool->add_group_task(std::move(run_item), shared_keys->size());
        has_group_ = true;
    } else {
        {
            const std::scoped_lock lock(state_mutex_);
            pool_ = nullptr;
            group_id_ = 0U;
            has_group_ = false;
        }
        for (std::size_t i = 0; i < shared_keys->size(); ++i) {
            run_item(i);
        }
    }
}

void PsoPrewarmer::cancel() noexcept {
    cancelled_.store(true, std::memory_order_release);
}

void PsoPrewarmer::wait() {
    jobs::Pool* wait_pool = nullptr;
    std::uint64_t wait_group = 0U;
    {
        const std::scoped_lock lock(state_mutex_);
        if (has_group_ && pool_ != nullptr) {
            wait_pool = pool_;
            wait_group = group_id_;
            has_group_ = false;
            pool_ = nullptr;
        }
    }
    if (wait_pool != nullptr) {
        wait_pool->wait_for_group_task_completion(wait_group);
    }
}

PrewarmProgress PsoPrewarmer::progress() const noexcept {
    return {
        .total = total_.load(std::memory_order_acquire),
        .completed = completed_.load(std::memory_order_acquire),
        .failed = failed_.load(std::memory_order_acquire),
        .cancelled = cancelled_.load(std::memory_order_acquire),
    };
}

bool PsoPrewarmer::done() const {
    {
        const std::scoped_lock lock(state_mutex_);
        if (has_group_ && pool_ != nullptr) {
            return pool_->is_group_task_completed(group_id_);
        }
    }
    const PrewarmProgress p = progress();
    return p.cancelled || (p.completed + p.failed >= p.total);
}

}
