// Windows 파일 IO: CreateFileW · ReadFile/WriteFile (OVERLAPPED 위치) · FlushFileBuffers · LockFileEx · MoveFileExW.
#include "storage/OsFile.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <string>
#include <thread>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail::os {

namespace {

ErrorCode codeFromWin32(DWORD e) noexcept {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE: return ErrorCode::NotFound;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return ErrorCode::AlreadyExists;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_WRITE_PROTECT: return ErrorCode::PermissionDenied;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return ErrorCode::DiskFull;
    case ERROR_LOCK_VIOLATION: return ErrorCode::Busy;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return ErrorCode::OutOfMemory;
    default: return ErrorCode::IoError;
    }
}

std::unexpected<Error> win32Error(std::string what, const std::filesystem::path& path, DWORD e = GetLastError()) {
    return makeError(codeFromWin32(e), std::move(what) + " failed (Win32 error " + std::to_string(e) + ")",
                     displayPath(path), static_cast<i32>(e));
}

class WinFile final : public StorageFile {
public:
    WinFile(HANDLE h, std::filesystem::path path) noexcept : h_(h), path_(std::move(path)) {}
    ~WinFile() override {
        if (h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
        }
    }

    Result<usize> readAt(u64 offset, ByteSpan out) override {
        usize done = 0;
        while (done < out.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<usize>(out.size() - done, 1u << 30));
            OVERLAPPED ov{};
            const u64 at = offset + done;
            ov.Offset = static_cast<DWORD>(at & 0xFFFFFFFFu);
            ov.OffsetHigh = static_cast<DWORD>(at >> 32);
            DWORD got = 0;
            if (!ReadFile(h_, out.data() + done, chunk, &got, &ov)) {
                const DWORD e = GetLastError();
                if (e == ERROR_HANDLE_EOF) {
                    break;
                }
                return win32Error("ReadFile", path_, e);
            }
            if (got == 0) {
                break; // EOF
            }
            done += got;
        }
        return done;
    }

    Status writeAt(u64 offset, ConstByteSpan data) override {
        usize done = 0;
        while (done < data.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<usize>(data.size() - done, 1u << 30));
            OVERLAPPED ov{};
            const u64 at = offset + done;
            ov.Offset = static_cast<DWORD>(at & 0xFFFFFFFFu);
            ov.OffsetHigh = static_cast<DWORD>(at >> 32);
            DWORD wrote = 0;
            if (!WriteFile(h_, data.data() + done, chunk, &wrote, &ov)) {
                return win32Error("WriteFile", path_);
            }
            if (wrote == 0) {
                return makeError(ErrorCode::IoError, "WriteFile wrote nothing", displayPath(path_));
            }
            done += wrote;
        }
        return {};
    }

    Status sync() override {
        if (!FlushFileBuffers(h_)) {
            return win32Error("FlushFileBuffers", path_);
        }
        return {};
    }

    Result<u64> size() override {
        LARGE_INTEGER s{};
        if (!GetFileSizeEx(h_, &s)) {
            return win32Error("GetFileSizeEx", path_);
        }
        return static_cast<u64>(s.QuadPart);
    }

    Status truncate(u64 newSize) override {
        FILE_END_OF_FILE_INFO info{};
        info.EndOfFile.QuadPart = static_cast<LONGLONG>(newSize);
        if (!SetFileInformationByHandle(h_, FileEndOfFileInfo, &info, sizeof(info))) {
            return win32Error("SetFileInformationByHandle(EndOfFile)", path_);
        }
        return {};
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    std::filesystem::path path_;
};

class WinLock final : public StorageLock {
public:
    explicit WinLock(HANDLE h) noexcept : h_(h) {}
    ~WinLock() override {
        OVERLAPPED ov{};
        ov.OffsetHigh = kLockOffsetHigh;
        UnlockFileEx(h_, 0, 1, 0, &ov);
        CloseHandle(h_);
    }
    // 잠금 바이트: 파일 내용과 겹치지 않는 먼 위치 (2^62) — 데이터 읽기 · 쓰기를 막지 않는다
    static constexpr DWORD kLockOffsetHigh = 0x40000000u;

private:
    HANDLE h_;
};

} // namespace

Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path, const FileOpenOptions& options) {
    DWORD disposition = OPEN_EXISTING;
    switch (options.mode) {
    case FileOpenMode::OpenExisting: disposition = OPEN_EXISTING; break;
    case FileOpenMode::CreateNew: disposition = CREATE_NEW; break;
    case FileOpenMode::OpenOrCreate: disposition = OPEN_ALWAYS; break;
    }
    if (options.mode != FileOpenMode::OpenExisting && !options.write) {
        return makeError(ErrorCode::InvalidArgument, "creating a file needs write access", displayPath(path));
    }
    const DWORD access = GENERIC_READ | (options.write ? GENERIC_WRITE : 0);
    HANDLE h = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return win32Error("CreateFileW", path);
    }
    return std::unique_ptr<StorageFile>(new WinFile(h, path));
}

Result<bool> exists(const std::filesystem::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            return false;
        }
        return win32Error("GetFileAttributesW", path, e);
    }
    return true;
}

Status remove(const std::filesystem::path& path) {
    if (!DeleteFileW(path.c_str())) {
        return win32Error("DeleteFileW", path);
    }
    return {};
}

Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) {
    // 백신 · 색인기가 방금 쓴 파일을 잠깐 열면 ERROR_ACCESS_DENIED / 공유 위반 — 짧게 기다리며 다시 (합 약 2 초)
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) {
            return {};
        }
        const DWORD e = GetLastError();
        if ((e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) && attempt < 40) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        return win32Error("MoveFileExW", to, e);
    }
}

Status syncDirectory(const std::filesystem::path&) {
    // NTFS 는 디렉터리 핸들 동기화를 지원하지 않는다 — MoveFileExW(MOVEFILE_WRITE_THROUGH) 와 파일 동기화로 대신한다
    return {};
}

Result<std::unique_ptr<StorageLock>> lockFile(const std::filesystem::path& path, LockMode mode,
                                              std::chrono::milliseconds timeout) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return win32Error("CreateFileW (lock)", path);
    }
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        OVERLAPPED ov{};
        ov.OffsetHigh = WinLock::kLockOffsetHigh;
        DWORD flags = LOCKFILE_FAIL_IMMEDIATELY;
        if (mode == LockMode::Exclusive) {
            flags |= LOCKFILE_EXCLUSIVE_LOCK;
        }
        if (LockFileEx(h, flags, 0, 1, 0, &ov)) {
            return std::unique_ptr<StorageLock>(new WinLock(h));
        }
        const DWORD e = GetLastError();
        if (e != ERROR_LOCK_VIOLATION && e != ERROR_IO_PENDING) {
            CloseHandle(h);
            return win32Error("LockFileEx", path, e);
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            CloseHandle(h);
            return makeError(ErrorCode::Busy, "database file is locked by another connection or process",
                             displayPath(path));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

} // namespace datoryta::detail::os
