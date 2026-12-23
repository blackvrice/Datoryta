#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

std::string_view errorCodeName(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::Unknown: return "Unknown";
    case ErrorCode::InvalidArgument: return "InvalidArgument";
    case ErrorCode::InvalidState: return "InvalidState";
    case ErrorCode::NotFound: return "NotFound";
    case ErrorCode::AlreadyExists: return "AlreadyExists";
    case ErrorCode::IoError: return "IoError";
    case ErrorCode::PermissionDenied: return "PermissionDenied";
    case ErrorCode::DiskFull: return "DiskFull";
    case ErrorCode::Busy: return "Busy";
    case ErrorCode::ReadOnly: return "ReadOnly";
    case ErrorCode::UnsupportedFormat: return "UnsupportedFormat";
    case ErrorCode::UnsupportedFeature: return "UnsupportedFeature";
    case ErrorCode::Corrupted: return "Corrupted";
    case ErrorCode::ChecksumMismatch: return "ChecksumMismatch";
    case ErrorCode::LimitExceeded: return "LimitExceeded";
    case ErrorCode::TransactionFailed: return "TransactionFailed";
    case ErrorCode::OutOfMemory: return "OutOfMemory";
    case ErrorCode::CompressionError: return "CompressionError";
    case ErrorCode::BufferTooSmall: return "BufferTooSmall";
    case ErrorCode::Timeout: return "Timeout";
    case ErrorCode::InternalError: return "InternalError";
    }
    return "Unknown";
}

axiontela::ErrorCode toAxiontelaCode(ErrorCode code) noexcept {
    using A = axiontela::ErrorCode;
    switch (code) {
    case ErrorCode::InvalidArgument: return A::InvalidArgument;
    case ErrorCode::NotFound: return A::NotFound;
    case ErrorCode::AlreadyExists: return A::AlreadyExists;
    case ErrorCode::IoError:
    case ErrorCode::DiskFull: return A::IoError;
    case ErrorCode::PermissionDenied:
    case ErrorCode::ReadOnly: return A::PermissionDenied;
    case ErrorCode::UnsupportedFormat: return A::VersionMismatch;
    case ErrorCode::UnsupportedFeature: return A::Unsupported;
    case ErrorCode::Corrupted:
    case ErrorCode::ChecksumMismatch: return A::ValidationFailed;
    case ErrorCode::LimitExceeded:
    case ErrorCode::BufferTooSmall: return A::OutOfRange;
    case ErrorCode::OutOfMemory: return A::OutOfMemory;
    case ErrorCode::Busy:
    case ErrorCode::Timeout: return A::Timeout;
    default: return A::Unknown;
    }
}

std::string Error::describe() const {
    std::string s(errorCodeName(code));
    if (!message.empty()) {
        s += ": ";
        s += message;
    }
    if (!context.empty()) {
        s += " [";
        s += context;
        s += "]";
    }
    return s;
}

axiontela::Error Error::toAxiontelaError() const {
    return axiontela::Error{toAxiontelaCode(code), message, context, systemCode};
}

Error fromAxiontelaError(const axiontela::Error& error) {
    using A = axiontela::ErrorCode;
    ErrorCode c = ErrorCode::Unknown;
    switch (error.code) {
    case A::InvalidArgument: c = ErrorCode::InvalidArgument; break;
    case A::NotFound: c = ErrorCode::NotFound; break;
    case A::AlreadyExists: c = ErrorCode::AlreadyExists; break;
    case A::IoError:
    case A::SystemError: c = ErrorCode::IoError; break;
    case A::PermissionDenied: c = ErrorCode::PermissionDenied; break;
    case A::OutOfMemory: c = ErrorCode::OutOfMemory; break;
    case A::Timeout: c = ErrorCode::Timeout; break;
    case A::Unsupported: c = ErrorCode::UnsupportedFeature; break;
    case A::OutOfRange: c = ErrorCode::LimitExceeded; break;
    default: c = ErrorCode::Unknown; break;
    }
    return Error{c, error.message, error.context, error.systemCode};
}

} // namespace datoryta
