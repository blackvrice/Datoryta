// POSIX 파일 IO: open · pread/pwrite · fdatasync (macOS F_FULLFSYNC) · flock · renameat2(RENAME_NOREPLACE) / link.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif
#include "storage/OsFile.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#if defined(__APPLE__)
#include <stdio.h> // renamex_np
#endif

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail::os {

namespace {

ErrorCode codeFromErrno(int e) noexcept {
    switch (e) {
    case ENOENT:
    case ENOTDIR: return ErrorCode::NotFound;
    case EEXIST: return ErrorCode::AlreadyExists;
    case EACCES:
    case EPERM:
    case EROFS: return ErrorCode::PermissionDenied;
    case ENOSPC:
#ifdef EDQUOT
    case EDQUOT:
#endif
        return ErrorCode::DiskFull;
    case EWOULDBLOCK: return ErrorCode::Busy;
    case ENOMEM: return ErrorCode::OutOfMemory;
    default: return ErrorCode::IoError;
    }
}

std::unexpected<Error> posixError(std::string what, const std::filesystem::path& path, int e = errno) {
    return makeError(codeFromErrno(e), std::move(what) + " failed: " + std::strerror(e), displayPath(path), e);
}

class PosixFile final : public StorageFile {
public:
    PosixFile(int fd, std::filesystem::path path) noexcept : fd_(fd), path_(std::move(path)) {}
    ~PosixFile() override { ::close(fd_); }

    Result<usize> readAt(u64 offset, ByteSpan out) override {
        usize done = 0;
        while (done < out.size()) {
            const ssize_t n = ::pread(fd_, out.data() + done, out.size() - done, static_cast<off_t>(offset + done));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return posixError("pread", path_);
            }
            if (n == 0) {
                break; // EOF
            }
            done += static_cast<usize>(n);
        }
        return done;
    }

    Status writeAt(u64 offset, ConstByteSpan data) override {
        usize done = 0;
        while (done < data.size()) {
            const ssize_t n = ::pwrite(fd_, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return posixError("pwrite", path_);
            }
            if (n == 0) {
                return makeError(ErrorCode::IoError, "pwrite wrote nothing", displayPath(path_));
            }
            done += static_cast<usize>(n); // 짧은 쓰기 — 나머지를 이어 쓴다
        }
        return {};
    }

    Status sync() override {
#if defined(__APPLE__)
        // macOS fsync 는 드라이브 캐시를 비우지 않는다 — F_FULLFSYNC, 지원하지 않는 파일 시스템이면 fsync
        if (::fcntl(fd_, F_FULLFSYNC) == 0) {
            return {};
        }
        if (::fsync(fd_) != 0) {
            return posixError("fsync", path_);
        }
        return {};
#elif defined(__linux__)
        int r = 0;
        do {
            r = ::fdatasync(fd_);
        } while (r != 0 && errno == EINTR);
        if (r != 0) {
            return posixError("fdatasync", path_);
        }
        return {};
#else
        if (::fsync(fd_) != 0) {
            return posixError("fsync", path_);
        }
        return {};
#endif
    }

    Result<u64> size() override {
        struct stat st {};
        if (::fstat(fd_, &st) != 0) {
            return posixError("fstat", path_);
        }
        return static_cast<u64>(st.st_size);
    }

    Status truncate(u64 newSize) override {
        int r = 0;
        do {
            r = ::ftruncate(fd_, static_cast<off_t>(newSize));
        } while (r != 0 && errno == EINTR);
        if (r != 0) {
            return posixError("ftruncate", path_);
        }
        return {};
    }

private:
    int fd_;
    std::filesystem::path path_;
};

class PosixLock final : public StorageLock {
public:
    explicit PosixLock(int fd) noexcept : fd_(fd) {}
    ~PosixLock() override {
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
    }

private:
    int fd_;
};

} // namespace

Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path, const FileOpenOptions& options) {
    int flags = O_CLOEXEC | (options.write ? O_RDWR : O_RDONLY);
    switch (options.mode) {
    case FileOpenMode::OpenExisting: break;
    case FileOpenMode::CreateNew: flags |= O_CREAT | O_EXCL; break;
    case FileOpenMode::OpenOrCreate: flags |= O_CREAT; break;
    }
    if (options.mode != FileOpenMode::OpenExisting && !options.write) {
        return makeError(ErrorCode::InvalidArgument, "creating a file needs write access", displayPath(path));
    }
    int fd = -1;
    do {
        fd = ::open(path.c_str(), flags, 0644);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return posixError("open", path);
    }
    return std::unique_ptr<StorageFile>(new PosixFile(fd, path));
}

Result<bool> exists(const std::filesystem::path& path) {
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0) {
        return true;
    }
    if (errno == ENOENT || errno == ENOTDIR) {
        return false;
    }
    return posixError("stat", path);
}

Status remove(const std::filesystem::path& path) {
    if (::unlink(path.c_str()) != 0) {
        return posixError("unlink", path);
    }
    return {};
}

Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) {
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) {
        return {};
    }
    if (errno != ENOSYS && errno != EINVAL) {
        return posixError("renameat2", to);
    }
#elif defined(__APPLE__)
    if (::renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0) {
        return {};
    }
    if (errno != ENOTSUP) {
        return posixError("renamex_np", to);
    }
#endif
    // 대안: link (대상이 있으면 EEXIST) + unlink
    if (::link(from.c_str(), to.c_str()) != 0) {
        return posixError("link", to);
    }
    if (::unlink(from.c_str()) != 0) {
        return posixError("unlink", from);
    }
    return {};
}

Status syncDirectory(const std::filesystem::path& directory) {
    const std::filesystem::path dir = directory.empty() ? std::filesystem::path(".") : directory;
    int fd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC
#ifdef O_DIRECTORY
                                     | O_DIRECTORY
#endif
    );
    if (fd < 0) {
        return posixError("open (directory)", dir);
    }
    int r = ::fsync(fd);
    const int e = errno;
    ::close(fd);
    // 일부 파일 시스템은 디렉터리 fsync 를 지원하지 않는다 (EINVAL) — 무시
    if (r != 0 && e != EINVAL) {
        return posixError("fsync (directory)", dir, e);
    }
    return {};
}

Result<std::unique_ptr<StorageLock>> lockFile(const std::filesystem::path& path, LockMode mode,
                                              std::chrono::milliseconds timeout) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return posixError("open (lock)", path);
    }
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const int op = (mode == LockMode::Exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB;
    for (;;) {
        if (::flock(fd, op) == 0) {
            return std::unique_ptr<StorageLock>(new PosixLock(fd));
        }
        const int e = errno;
        if (e == EINTR) {
            continue;
        }
        if (e != EWOULDBLOCK) {
            ::close(fd);
            return posixError("flock", path, e);
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            ::close(fd);
            return makeError(ErrorCode::Busy, "database file is locked by another connection or process",
                             displayPath(path));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

} // namespace datoryta::detail::os
