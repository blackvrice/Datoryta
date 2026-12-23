#pragma once
// 시험 공용: 임시 폴더 · 장애 주입 백엔드 · 파일 조작

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include <datoryta/Datoryta.hpp>

namespace daty_test {

using namespace datoryta;

// 시험마다 비어 있는 새 폴더 (소멸하면 지운다)
class TempDir {
public:
    TempDir() {
        static std::atomic<unsigned> counter{0};
        std::random_device rd;
        path_ = std::filesystem::temp_directory_path() /
                ("datoryta-test-" + std::to_string(rd()) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    [[nodiscard]] std::filesystem::path operator/(std::string_view name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

inline std::filesystem::path walOf(const std::filesystem::path& db) {
    auto s = db.native();
    s += std::filesystem::path("-wal").native();
    return s;
}

inline std::vector<char> readAll(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

inline void writeAll(const std::filesystem::path& p, const std::vector<char>& data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

// 파일의 offset 바이트를 xor 로 뒤집는다
inline void flipByte(const std::filesystem::path& p, u64 offset, unsigned char mask = 0x5A) {
    auto d = readAll(p);
    REQUIRE(offset < d.size());
    d[offset] = static_cast<char>(d[offset] ^ static_cast<char>(mask));
    writeAll(p, d);
}

#define REQUIRE_OK(expr)                                                                                               \
    do {                                                                                                               \
        auto&& _r = (expr);                                                                                            \
        if (!_r) {                                                                                                     \
            FAIL_CHECK(#expr << " failed: " << _r.error().describe());                                                \
        }                                                                                                              \
        REQUIRE(static_cast<bool>(_r));                                                                                \
    } while (0)

#define CHECK_ERR(expr, errcode)                                                                                       \
    do {                                                                                                               \
        auto&& _r = (expr);                                                                                            \
        REQUIRE_FALSE(static_cast<bool>(_r));                                                                          \
        CHECK_MESSAGE(_r.error().code == (errcode), _r.error().describe());                                            \
    } while (0)

// ---- 장애 주입 백엔드 (OS 파일 백엔드를 감싼다) ----
struct FaultPlan {
    // 각 카운터: 0 이상이면 그만큼의 연산이 성공한 다음 실패한다. -1 = 끔
    std::atomic<i64> failWriteAfter{-1};
    std::atomic<i64> shortWriteAfter{-1};  // 앞 절반만 쓰고 IoError
    std::atomic<i64> diskFullAfter{-1};    // DiskFull
    std::atomic<i64> failSyncAfter{-1};
    std::atomic<i64> failReadAfter{-1};
    std::atomic<i64> shortReadAfter{-1};   // 요청의 절반만 읽은 것으로 돌려준다
    std::atomic<bool> walOnly{false};      // -wal 파일에만
    std::atomic<bool> dataOnly{false};     // 데이터 파일에만
    std::atomic<u64> writes{0}, syncs{0}, reads{0};

    void reset() {
        failWriteAfter = shortWriteAfter = diskFullAfter = failSyncAfter = failReadAfter = shortReadAfter = -1;
        walOnly = dataOnly = false;
    }
};

inline bool trigger(std::atomic<i64>& c) {
    i64 v = c.load();
    while (v >= 0) {
        if (c.compare_exchange_weak(v, v - 1)) {
            return v == 0;
        }
    }
    return false;
}

class FaultFile final : public StorageFile {
public:
    FaultFile(std::unique_ptr<StorageFile> inner, std::shared_ptr<FaultPlan> plan, bool isWal)
        : inner_(std::move(inner)), plan_(std::move(plan)), wal_(isWal) {}
    Result<usize> readAt(u64 offset, ByteSpan out) override {
        if (applies()) {
            ++plan_->reads;
            if (trigger(plan_->failReadAfter)) {
                return makeError(ErrorCode::IoError, "injected read failure");
            }
            if (trigger(plan_->shortReadAfter) && out.size() > 1) {
                auto r = inner_->readAt(offset, out.first(out.size() / 2));
                return r;
            }
        }
        return inner_->readAt(offset, out);
    }
    Status writeAt(u64 offset, ConstByteSpan data) override {
        if (applies()) {
            ++plan_->writes;
            if (trigger(plan_->failWriteAfter)) {
                return makeError(ErrorCode::IoError, "injected write failure");
            }
            if (trigger(plan_->diskFullAfter)) {
                return makeError(ErrorCode::DiskFull, "injected disk full");
            }
            if (trigger(plan_->shortWriteAfter)) {
                (void)inner_->writeAt(offset, data.first(data.size() / 2));
                return makeError(ErrorCode::IoError, "injected short write");
            }
        }
        return inner_->writeAt(offset, data);
    }
    Status sync() override {
        if (applies()) {
            ++plan_->syncs;
            if (trigger(plan_->failSyncAfter)) {
                return makeError(ErrorCode::IoError, "injected sync failure");
            }
        }
        return inner_->sync();
    }
    Result<u64> size() override { return inner_->size(); }
    Status truncate(u64 size) override { return inner_->truncate(size); }

private:
    bool applies() const { return (!plan_->walOnly || wal_) && (!plan_->dataOnly || !wal_); }
    std::unique_ptr<StorageFile> inner_;
    std::shared_ptr<FaultPlan> plan_;
    bool wal_;
};

class FaultBackend final : public StorageBackend {
public:
    explicit FaultBackend(std::shared_ptr<FaultPlan> plan) : plan_(std::move(plan)) {}
    std::string_view name() const noexcept override { return "fault"; }
    bool persistent() const noexcept override { return true; }
    Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path,
                                                  const FileOpenOptions& options) override {
        auto f = fileStorage()->openFile(path, options);
        if (!f) {
            return std::unexpected(f.error());
        }
        const auto n = path.filename().string();
        const bool isWal = n.size() > 4 && n.ends_with("-wal");
        return std::unique_ptr<StorageFile>(std::make_unique<FaultFile>(std::move(*f), plan_, isWal));
    }
    Result<bool> exists(const std::filesystem::path& p) override { return fileStorage()->exists(p); }
    Status remove(const std::filesystem::path& p) override { return fileStorage()->remove(p); }
    Status renameNoReplace(const std::filesystem::path& a, const std::filesystem::path& b) override {
        return fileStorage()->renameNoReplace(a, b);
    }
    Status syncDirectory(const std::filesystem::path& d) override { return fileStorage()->syncDirectory(d); }
    Result<std::unique_ptr<StorageLock>> lock(const std::filesystem::path& p, LockMode m,
                                              std::chrono::milliseconds t) override {
        return fileStorage()->lock(p, m, t);
    }

private:
    std::shared_ptr<FaultPlan> plan_;
};

inline std::string valueFor(u64 i, usize size = 0) {
    std::string v = "value-" + std::to_string(i) + "-";
    if (size == 0) {
        return v;
    }
    std::mt19937_64 g(i * 7919 + size);
    while (v.size() < size) {
        v.push_back(static_cast<char>('a' + g() % 26));
    }
    v.resize(size);
    return v;
}

inline std::string keyFor(u64 i) {
    char b[32];
    std::snprintf(b, sizeof b, "key%08llu", static_cast<unsigned long long>(i));
    return b;
}

} // namespace daty_test
