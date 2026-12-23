// MemoryStorage — 프로세스 메모리 안의 이름 있는 파일. 잠금은 같은 백엔드 안에서만 의미가 있다.
#include <datoryta/storage/StorageBackend.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace {

struct MemFileData {
    std::mutex mutex;
    std::vector<std::byte> bytes;
};

std::string keyOf(const std::filesystem::path& p) { return p.lexically_normal().generic_string(); }

class MemFile final : public StorageFile {
public:
    MemFile(std::shared_ptr<MemFileData> data, bool write) noexcept : data_(std::move(data)), write_(write) {}

    Result<usize> readAt(u64 offset, ByteSpan out) override {
        std::lock_guard lock(data_->mutex);
        if (offset >= data_->bytes.size()) {
            return usize{0};
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), data_->bytes.size() - offset));
        std::memcpy(out.data(), data_->bytes.data() + offset, n);
        return n;
    }
    Status writeAt(u64 offset, ConstByteSpan data) override {
        if (!write_) {
            return makeError(ErrorCode::PermissionDenied, "file opened read-only");
        }
        std::lock_guard lock(data_->mutex);
        const u64 end = offset + data.size();
        if (end < offset || end > (u64{1} << 46)) {
            return makeError(ErrorCode::DiskFull, "memory file too large");
        }
        if (data_->bytes.size() < end) {
            data_->bytes.resize(static_cast<usize>(end));
        }
        if (!data.empty()) {
            std::memcpy(data_->bytes.data() + offset, data.data(), data.size());
        }
        return {};
    }
    Status sync() override { return {}; }
    Result<u64> size() override {
        std::lock_guard lock(data_->mutex);
        return static_cast<u64>(data_->bytes.size());
    }
    Status truncate(u64 newSize) override {
        if (!write_) {
            return makeError(ErrorCode::PermissionDenied, "file opened read-only");
        }
        std::lock_guard lock(data_->mutex);
        data_->bytes.resize(static_cast<usize>(newSize));
        return {};
    }

private:
    std::shared_ptr<MemFileData> data_;
    bool write_;
};

class MemoryStorageBackend;

struct LockTable {
    std::mutex mutex;
    std::condition_variable cv;
    std::map<std::string, int> holders; // >0: 공유 잠금 수, -1: 배타
};

class MemLock final : public StorageLock {
public:
    MemLock(std::shared_ptr<LockTable> table, std::string key) : table_(std::move(table)), key_(std::move(key)) {}
    ~MemLock() override {
        std::lock_guard lock(table_->mutex);
        auto it = table_->holders.find(key_);
        if (it != table_->holders.end()) {
            if (it->second > 1) {
                --it->second;
            } else {
                table_->holders.erase(it);
            }
        }
        table_->cv.notify_all();
    }

private:
    std::shared_ptr<LockTable> table_;
    std::string key_;
};

class MemoryStorageBackend final : public StorageBackend {
public:
    std::string_view name() const noexcept override { return "memory"; }
    bool persistent() const noexcept override { return false; }

    Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path,
                                                  const FileOpenOptions& options) override {
        std::lock_guard lock(mutex_);
        const auto key = keyOf(path);
        auto it = files_.find(key);
        if (it == files_.end()) {
            if (options.mode == FileOpenMode::OpenExisting) {
                return makeError(ErrorCode::NotFound, "no such memory file", key);
            }
            if (!options.write) {
                return makeError(ErrorCode::InvalidArgument, "creating a file needs write access", key);
            }
            it = files_.emplace(key, std::make_shared<MemFileData>()).first;
        } else if (options.mode == FileOpenMode::CreateNew) {
            return makeError(ErrorCode::AlreadyExists, "memory file already exists", key);
        }
        return std::unique_ptr<StorageFile>(new MemFile(it->second, options.write));
    }
    Result<bool> exists(const std::filesystem::path& path) override {
        std::lock_guard lock(mutex_);
        return files_.contains(keyOf(path));
    }
    Status remove(const std::filesystem::path& path) override {
        std::lock_guard lock(mutex_);
        if (files_.erase(keyOf(path)) == 0) {
            return makeError(ErrorCode::NotFound, "no such memory file", keyOf(path));
        }
        return {};
    }
    Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) override {
        std::lock_guard lock(mutex_);
        auto it = files_.find(keyOf(from));
        if (it == files_.end()) {
            return makeError(ErrorCode::NotFound, "no such memory file", keyOf(from));
        }
        if (files_.contains(keyOf(to))) {
            return makeError(ErrorCode::AlreadyExists, "memory file already exists", keyOf(to));
        }
        auto data = it->second;
        files_.erase(it);
        files_.emplace(keyOf(to), std::move(data));
        return {};
    }
    Status syncDirectory(const std::filesystem::path&) override { return {}; }
    Result<std::unique_ptr<StorageLock>> lock(const std::filesystem::path& path, LockMode mode,
                                              std::chrono::milliseconds timeout) override {
        const auto key = keyOf(path);
        {
            std::lock_guard l(mutex_);
            if (!files_.contains(key)) {
                return makeError(ErrorCode::NotFound, "no such memory file", key);
            }
        }
        std::unique_lock l(locks_->mutex);
        const auto canTake = [&] {
            auto it = locks_->holders.find(key);
            if (it == locks_->holders.end()) {
                return true;
            }
            return mode == LockMode::Shared && it->second > 0;
        };
        if (!locks_->cv.wait_for(l, timeout, canTake)) {
            return makeError(ErrorCode::Busy, "database file is locked by another connection", key);
        }
        auto& h = locks_->holders[key];
        h = (mode == LockMode::Exclusive) ? -1 : h + 1;
        return std::unique_ptr<StorageLock>(new MemLock(locks_, key));
    }

private:
    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<MemFileData>> files_;
    std::shared_ptr<LockTable> locks_ = std::make_shared<LockTable>();
};

} // namespace

std::shared_ptr<StorageBackend> createMemoryStorage() { return std::make_shared<MemoryStorageBackend>(); }

} // namespace datoryta
