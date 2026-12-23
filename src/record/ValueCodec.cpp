#include "record/ValueCodec.hpp"

#include "core/Internal.hpp"

#if DATORYTA_HAS_COMPRESSION
#include <compressoryta/core/Compress.hpp>
#endif

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

#if DATORYTA_HAS_COMPRESSION
namespace {
compressoryta::CompressionFormat formatOf(u8 algorithm) {
    return algorithm == 1 ? compressoryta::CompressionFormat::Lz4Frame : compressoryta::CompressionFormat::Zstd;
}
} // namespace
#endif

Result<EncodedValue> encodeValue(std::string_view raw, const CollectionOptions& options) {
    EncodedValue out;
    if (options.compression == ValueCompression::None || raw.size() < options.compressionMinSize ||
        raw.size() > 0xFFFFFFFFu) {
        out.bytes.assign(raw);
        return out;
    }
#if DATORYTA_HAS_COMPRESSION
    const u8 algorithm = options.compression == ValueCompression::Lz4 ? 1 : 2;
    compressoryta::CompressionOptions co;
    co.format = formatOf(algorithm);
    if (options.compressionLevel != 0) {
        co.level = options.compressionLevel;
    }
    co.includeChecksum = false; // 페이지 체크섬이 저장 바이트를 덮는다
    auto packed = compressoryta::compress(asBytes(raw), co);
    if (!packed) {
        return makeError(ErrorCode::CompressionError, packed.error().describe());
    }
    if (packed->size() + kCompressionHeaderSize >= raw.size() - raw.size() / 8) {
        out.bytes.assign(raw); // 이득이 없다 — 원본 그대로
        return out;
    }
    out.bytes.resize(kCompressionHeaderSize + packed->size());
    auto* p = reinterpret_cast<std::byte*>(out.bytes.data());
    p[0] = static_cast<std::byte>(algorithm);
    storeU32(p + 4, static_cast<u32>(raw.size()));
    std::memcpy(p + kCompressionHeaderSize, packed->data(), packed->size());
    out.compressed = true;
    return out;
#else
    return makeError(ErrorCode::UnsupportedFeature, "this build has no value compression (DATORYTA_ENABLE_COMPRESSION)");
#endif
}

Status decodeValue(std::string_view stored, bool compressed, const DatabaseLimits& limits, std::string& out) {
    if (!compressed) {
        out.assign(stored);
        return {};
    }
    if (stored.size() < kCompressionHeaderSize) {
        return corrupted("compressed value is shorter than its header");
    }
    const auto* p = reinterpret_cast<const std::byte*>(stored.data());
    const u8 algorithm = static_cast<u8>(p[0]);
    const u32 originalSize = loadU32(p + 4);
    if (algorithm != 1 && algorithm != 2) {
        return makeError(ErrorCode::UnsupportedFeature, "unknown value compression algorithm " + std::to_string(algorithm));
    }
    // 압축 폭탄 방어: 기록된 원본 크기를 할당 전에 한도로 확인
    if (originalSize > limits.maxValueSize || originalSize > limits.maxCompressionOutputSize) {
        return makeError(ErrorCode::LimitExceeded, "compressed value claims an original size above the limits");
    }
#if DATORYTA_HAS_COMPRESSION
    compressoryta::DecompressionOptions d;
    d.format = formatOf(algorithm);
    d.expectedSize = originalSize;
    d.allowConcatenated = false;
    d.limits.maxOutputSize = originalSize;
    d.limits.maxInputSize = stored.size();
    out.resize(originalSize);
    auto r = compressoryta::decompress(asBytes(stored.substr(kCompressionHeaderSize)),
                                       compressoryta::ByteSpan(reinterpret_cast<std::byte*>(out.data()), out.size()), d);
    if (!r) {
        out.clear();
        if (r.error().code == compressoryta::ErrorCode::LimitExceeded) {
            return makeError(ErrorCode::LimitExceeded, "decompression: " + r.error().describe());
        }
        return makeError(ErrorCode::Corrupted, "compressed value is corrupted: " + r.error().describe());
    }
    if (r->outputSize != originalSize) {
        out.clear();
        return corrupted("decompressed size does not match the recorded size");
    }
    return {};
#else
    return makeError(ErrorCode::UnsupportedFeature,
                     "value is compressed but this build has no compression support (DATORYTA_ENABLE_COMPRESSION=OFF)");
#endif
}

} // namespace datoryta::detail
