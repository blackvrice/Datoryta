#include <datoryta/core/VersionInfo.hpp>
#include <datoryta/database/Options.hpp>

#include <axiontela/base/Version.hpp>
#include <compressoryta/core/Version.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

VersionInfo versionInfo() noexcept {
    VersionInfo v;
    v.major = DATORYTA_VERSION_MAJOR;
    v.minor = DATORYTA_VERSION_MINOR;
    v.patch = DATORYTA_VERSION_PATCH;
    v.string = DATORYTA_VERSION_STRING;
    v.gitCommit = DATORYTA_GIT_COMMIT;
    v.cAbiVersion = DATORYTA_C_ABI_VERSION;
    v.fileFormatVersion = DATORYTA_FILE_FORMAT_VERSION;
    v.compression = DATORYTA_HAS_COMPRESSION != 0;
    v.archive = DATORYTA_HAS_ARCHIVE != 0;
    v.axiontelaVersion = AXIONTELA_VERSION_STRING;
    v.compressorytaVersion = COMPRESSORYTA_VERSION_STRING;
    return v;
}

std::string_view durabilityName(Durability d) noexcept {
    switch (d) {
    case Durability::Full: return "full";
    case Durability::NoSync: return "nosync";
    }
    return "unknown";
}

std::string_view valueCompressionName(ValueCompression c) noexcept {
    switch (c) {
    case ValueCompression::None: return "none";
    case ValueCompression::Lz4: return "lz4";
    case ValueCompression::Zstd: return "zstd";
    }
    return "unknown";
}

bool isCompressionSupported(ValueCompression c) noexcept {
    if (c == ValueCompression::None) {
        return true;
    }
#if DATORYTA_HAS_COMPRESSION
    return c == ValueCompression::Lz4 || c == ValueCompression::Zstd;
#else
    return false;
#endif
}

} // namespace datoryta
