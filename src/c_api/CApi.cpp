// C ABI 구현. include/datoryta/c_api/datoryta.h · docs/C_API.md
// 모든 진입점은 try/catch 로 감싸 예외가 C 경계를 넘지 않게 한다.

#include <datoryta/c_api/datoryta.h>

#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <variant>

#include <datoryta/Datoryta.hpp>

using namespace datoryta;

struct daty_db {
    Database db;
};

struct daty_txn {
    std::variant<ReadTransaction, WriteTransaction> tx;
    [[nodiscard]] const Transaction& base() const {
        return std::visit([](const auto& t) -> const Transaction& { return t; }, tx);
    }
    [[nodiscard]] WriteTransaction* write() { return std::get_if<WriteTransaction>(&tx); }
};

struct daty_collection {
    Collection c; // 엔진을 공유한다 — db 핸들이 먼저 닫혀도 연산은 InvalidState 로 안전하게 끝난다
};

struct daty_cursor {
    Cursor c;
};

namespace {

struct LastError {
    daty_status code = DATY_OK;
    std::string message;
};

LastError& lastError() {
    thread_local LastError e;
    return e;
}

daty_status fail(daty_status code, std::string message) {
    auto& e = lastError();
    e.code = code;
    try {
        e.message = std::move(message);
    } catch (...) {
        e.message.clear();
    }
    return code;
}

daty_status fail(const Error& err) {
    return fail(static_cast<daty_status>(err.code), err.describe());
}

daty_status ok() {
    auto& e = lastError();
    e.code = DATY_OK;
    e.message.clear();
    return DATY_OK;
}

template <typename F>
daty_status guard(F&& f) noexcept {
    try {
        return f();
    } catch (const std::bad_alloc&) {
        return fail(DATY_ERROR_OUT_OF_MEMORY, "OutOfMemory: memory allocation failed");
    } catch (const std::exception& e) {
        return fail(DATY_ERROR_INTERNAL, std::string("InternalError: unexpected exception: ") + e.what());
    } catch (...) {
        return fail(DATY_ERROR_INTERNAL, "InternalError: unexpected exception");
    }
}

daty_status nullArg(const char* what) {
    return fail(DATY_ERROR_INVALID_ARGUMENT, std::string("InvalidArgument: ") + what + " is NULL");
}

daty_status check(const Status& s) { return s ? ok() : fail(s.error()); }

BytesView bytes(const void* p, uint64_t n) { return BytesView(p, static_cast<usize>(n)); }

bool validBytes(const void* p, uint64_t n) { return p != nullptr || n == 0; }

daty_status fillBuffer(daty_buffer* out, std::string_view data) {
    out->data = nullptr;
    out->size = 0;
    if (data.empty()) {
        return ok();
    }
    auto* mem = static_cast<uint8_t*>(std::malloc(data.size()));
    if (!mem) {
        return fail(DATY_ERROR_OUT_OF_MEMORY, "OutOfMemory: buffer allocation failed");
    }
    std::memcpy(mem, data.data(), data.size());
    out->data = mem;
    out->size = data.size();
    return ok();
}

// struct_size 까지만 읽는다 (구조체 버전 관리)
template <typename T>
bool readVersioned(const T* in, T& out, usize minimum) {
    out = T{};
    if (!in) {
        return true;
    }
    if (in->struct_size < minimum) {
        return false;
    }
    std::memcpy(&out, in, std::min<usize>(in->struct_size, sizeof(T)));
    out.struct_size = sizeof(T);
    return true;
}

template <typename T>
void writeVersioned(T* out, const T& value) {
    const usize n = std::min<usize>(out->struct_size, sizeof(T));
    T copy = value;
    copy.struct_size = out->struct_size;
    std::memcpy(out, &copy, n);
}

daty_status toOptions(const daty_open_options* in, DatabaseOptions& o) {
    daty_open_options c{};
    daty_open_options_init(&c);
    if (in) {
        if (!readVersioned(in, c, offsetof(daty_open_options, cache_size))) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: daty_open_options.struct_size is too small");
        }
    }
    switch (c.mode) {
    case DATY_OPEN_OR_CREATE:
        o.mode = OpenMode::OpenOrCreate;
        break;
    case DATY_OPEN_EXISTING:
        o.mode = OpenMode::OpenExisting;
        break;
    case DATY_CREATE_NEW:
        o.mode = OpenMode::CreateNew;
        break;
    default:
        return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown open mode");
    }
    const uint32_t known = DATY_OPEN_READ_ONLY | DATY_OPEN_NO_SYNC | DATY_OPEN_NO_CHECKPOINT_ON_CLOSE |
                           DATY_OPEN_NO_PRESERVE_DISCARDED_WAL;
    if (c.flags & ~known) {
        return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown open flags");
    }
    o.readOnly = (c.flags & DATY_OPEN_READ_ONLY) != 0;
    o.durability = (c.flags & DATY_OPEN_NO_SYNC) ? Durability::NoSync : Durability::Full;
    o.checkpointOnClose = (c.flags & DATY_OPEN_NO_CHECKPOINT_ON_CLOSE) == 0;
    o.preserveDiscardedWal = (c.flags & DATY_OPEN_NO_PRESERVE_DISCARDED_WAL) == 0;
    if (c.page_size) {
        o.pageSize = c.page_size;
    }
    if (c.cache_size) {
        o.cacheSize = c.cache_size;
    }
    o.walCheckpointSize = c.wal_checkpoint_size;
    if (c.lock_timeout_ms) {
        o.lockTimeout = std::chrono::milliseconds(c.lock_timeout_ms);
    }
    if (c.max_key_size) {
        if (c.max_key_size > UINT32_MAX) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: max_key_size is too large");
        }
        o.limits.maxKeySize = static_cast<u32>(c.max_key_size);
    }
    if (c.max_value_size) {
        o.limits.maxValueSize = c.max_value_size;
    }
    return DATY_OK;
}

daty_status needWrite(daty_txn* t, WriteTransaction*& w) {
    w = nullptr;
    if (!t) {
        return DATY_OK;
    }
    w = t->write();
    if (!w) {
        return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: operation needs a write transaction");
    }
    return DATY_OK;
}

} // namespace

extern "C" {

const char* daty_version_string(void) { return DATORYTA_VERSION_STRING; }
uint32_t daty_c_abi_version(void) { return DATY_C_ABI_VERSION; }

int32_t daty_compression_supported(uint32_t compression) {
    switch (compression) {
    case DATY_COMPRESSION_NONE:
        return 1;
    case DATY_COMPRESSION_LZ4:
        return isCompressionSupported(ValueCompression::Lz4) ? 1 : 0;
    case DATY_COMPRESSION_ZSTD:
        return isCompressionSupported(ValueCompression::Zstd) ? 1 : 0;
    default:
        return 0;
    }
}

daty_status daty_last_error_code(void) { return lastError().code; }
const char* daty_last_error_message(void) { return lastError().message.c_str(); }

const char* daty_status_name(daty_status status) {
    switch (status) {
    case DATY_OK:
        return "Ok";
    case DATY_ERROR_UNKNOWN:
        return "Unknown";
    case DATY_ERROR_INVALID_ARGUMENT:
        return "InvalidArgument";
    case DATY_ERROR_INVALID_STATE:
        return "InvalidState";
    case DATY_ERROR_NOT_FOUND:
        return "NotFound";
    case DATY_ERROR_ALREADY_EXISTS:
        return "AlreadyExists";
    case DATY_ERROR_IO:
        return "IoError";
    case DATY_ERROR_PERMISSION_DENIED:
        return "PermissionDenied";
    case DATY_ERROR_DISK_FULL:
        return "DiskFull";
    case DATY_ERROR_BUSY:
        return "Busy";
    case DATY_ERROR_READ_ONLY:
        return "ReadOnly";
    case DATY_ERROR_UNSUPPORTED_FORMAT:
        return "UnsupportedFormat";
    case DATY_ERROR_UNSUPPORTED_FEATURE:
        return "UnsupportedFeature";
    case DATY_ERROR_CORRUPTED:
        return "Corrupted";
    case DATY_ERROR_CHECKSUM_MISMATCH:
        return "ChecksumMismatch";
    case DATY_ERROR_LIMIT_EXCEEDED:
        return "LimitExceeded";
    case DATY_ERROR_TRANSACTION_FAILED:
        return "TransactionFailed";
    case DATY_ERROR_OUT_OF_MEMORY:
        return "OutOfMemory";
    case DATY_ERROR_COMPRESSION:
        return "CompressionError";
    case DATY_ERROR_BUFFER_TOO_SMALL:
        return "BufferTooSmall";
    case DATY_ERROR_TIMEOUT:
        return "Timeout";
    case DATY_ERROR_INTERNAL:
        return "InternalError";
    default:
        return "UnknownStatus";
    }
}

void daty_buffer_free(daty_buffer* buffer) {
    if (buffer) {
        std::free(buffer->data);
        buffer->data = nullptr;
        buffer->size = 0;
    }
}

// ---- 데이터베이스 ----

void daty_open_options_init(daty_open_options* options) {
    if (!options) {
        return;
    }
    const DatabaseOptions d;
    *options = daty_open_options{};
    options->struct_size = sizeof(daty_open_options);
    options->mode = DATY_OPEN_OR_CREATE;
    options->page_size = d.pageSize;
    options->cache_size = d.cacheSize;
    options->wal_checkpoint_size = d.walCheckpointSize;
    options->lock_timeout_ms = static_cast<uint32_t>(d.lockTimeout.count());
}

daty_status daty_db_open(const char* path, const daty_open_options* options, daty_db** out_db) {
    return guard([&]() -> daty_status {
        if (!out_db) {
            return nullArg("out_db");
        }
        *out_db = nullptr;
        if (!path) {
            return nullArg("path");
        }
        DatabaseOptions o;
        if (auto s = toOptions(options, o); s != DATY_OK) {
            return s;
        }
        auto db = Database::open(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path))), o);
        if (!db) {
            return fail(db.error());
        }
        *out_db = new daty_db{std::move(*db)};
        return ok();
    });
}

daty_status daty_db_open_memory(const daty_open_options* options, daty_db** out_db) {
    return guard([&]() -> daty_status {
        if (!out_db) {
            return nullArg("out_db");
        }
        *out_db = nullptr;
        DatabaseOptions o;
        if (auto s = toOptions(options, o); s != DATY_OK) {
            return s;
        }
        auto db = Database::openInMemory(o);
        if (!db) {
            return fail(db.error());
        }
        *out_db = new daty_db{std::move(*db)};
        return ok();
    });
}

daty_status daty_db_close(daty_db* db) {
    if (!db) {
        return ok();
    }
    const daty_status s = guard([&]() -> daty_status { return check(db->db.close()); });
    delete db;
    return s;
}

daty_status daty_db_checkpoint(daty_db* db) {
    return guard([&]() -> daty_status { return db ? check(db->db.checkpoint()) : nullArg("db"); });
}

daty_status daty_db_sync(daty_db* db) {
    return guard([&]() -> daty_status { return db ? check(db->db.sync()) : nullArg("db"); });
}

void daty_db_info_init(daty_db_info* info) {
    if (info) {
        *info = daty_db_info{};
        info->struct_size = sizeof(daty_db_info);
    }
}

daty_status daty_db_info_get(daty_db* db, daty_db_info* out_info) {
    return guard([&]() -> daty_status {
        if (!db) {
            return nullArg("db");
        }
        if (!out_info) {
            return nullArg("out_info");
        }
        if (out_info->struct_size < offsetof(daty_db_info, format_version)) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: daty_db_info.struct_size is too small");
        }
        auto info = db->db.info();
        if (!info) {
            return fail(info.error());
        }
        daty_db_info r{};
        r.page_size = info->pageSize;
        r.page_count = info->pageCount;
        r.free_page_count = info->freePageCount;
        r.file_size = info->fileSize;
        r.wal_size = info->walSize;
        r.last_committed_transaction = info->lastCommittedTransaction;
        r.collection_count = info->collectionCount;
        r.format_version = info->formatVersion;
        r.read_only = info->readOnly ? 1 : 0;
        r.failed = info->failed ? 1 : 0;
        writeVersioned(out_info, r);
        return ok();
    });
}

void daty_verify_result_init(daty_verify_result* result) {
    if (result) {
        *result = daty_verify_result{};
        result->struct_size = sizeof(daty_verify_result);
    }
}

namespace {
daty_status writeVerify(const IntegrityReport& rep, daty_verify_result* out) {
    daty_verify_result r{};
    r.ok = rep.ok ? 1 : 0;
    r.issue_count = rep.issues.size();
    r.pages_checked = rep.pagesChecked;
    r.records_checked = rep.recordsChecked;
    r.unreferenced_pages = rep.unreferencedPages;
    writeVersioned(out, r);
    return ok();
}
} // namespace

daty_status daty_db_verify(daty_db* db, daty_verify_result* out_result) {
    return guard([&]() -> daty_status {
        if (!db) {
            return nullArg("db");
        }
        if (!out_result) {
            return nullArg("out_result");
        }
        if (out_result->struct_size < offsetof(daty_verify_result, issue_count)) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: daty_verify_result.struct_size is too small");
        }
        auto rep = db->db.verify();
        if (!rep) {
            return fail(rep.error());
        }
        return writeVerify(*rep, out_result);
    });
}

// ---- 트랜잭션 ----

daty_status daty_txn_begin(daty_db* db, uint32_t kind, uint32_t lock_timeout_ms, daty_txn** out_txn) {
    return guard([&]() -> daty_status {
        if (!out_txn) {
            return nullArg("out_txn");
        }
        *out_txn = nullptr;
        if (!db) {
            return nullArg("db");
        }
        TransactionOptions o;
        o.lockTimeout = std::chrono::milliseconds(lock_timeout_ms);
        if (kind == DATY_TXN_WRITE) {
            auto t = db->db.beginWrite(o);
            if (!t) {
                return fail(t.error());
            }
            *out_txn = new daty_txn{std::move(*t)};
        } else if (kind == DATY_TXN_READ) {
            auto t = db->db.beginRead(o);
            if (!t) {
                return fail(t.error());
            }
            *out_txn = new daty_txn{std::move(*t)};
        } else {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown transaction kind");
        }
        return ok();
    });
}

daty_status daty_txn_commit(daty_txn* txn) {
    return guard([&]() -> daty_status {
        if (!txn) {
            return nullArg("txn");
        }
        if (auto* w = txn->write()) {
            return check(w->commit());
        }
        std::get<ReadTransaction>(txn->tx).end();
        return ok();
    });
}

daty_status daty_txn_rollback(daty_txn* txn) {
    return guard([&]() -> daty_status {
        if (!txn) {
            return nullArg("txn");
        }
        if (auto* w = txn->write()) {
            w->rollback();
        } else {
            std::get<ReadTransaction>(txn->tx).end();
        }
        return ok();
    });
}

uint64_t daty_txn_id(const daty_txn* txn) { return txn ? txn->base().id() : 0; }

void daty_txn_free(daty_txn* txn) {
    try {
        delete txn;
    } catch (...) {
    }
}

// ---- 컬렉션 ----

daty_status daty_collection_open(daty_db* db, daty_txn* txn, const char* name, int32_t create_if_missing,
                                 uint32_t compression, daty_collection** out_collection) {
    return guard([&]() -> daty_status {
        if (!out_collection) {
            return nullArg("out_collection");
        }
        *out_collection = nullptr;
        if (!db) {
            return nullArg("db");
        }
        if (!name) {
            return nullArg("name");
        }
        CollectionOptions co;
        switch (compression) {
        case DATY_COMPRESSION_NONE:
            co.compression = ValueCompression::None;
            break;
        case DATY_COMPRESSION_LZ4:
            co.compression = ValueCompression::Lz4;
            break;
        case DATY_COMPRESSION_ZSTD:
            co.compression = ValueCompression::Zstd;
            break;
        default:
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown compression");
        }
        Result<Collection> c = makeError(ErrorCode::Unknown, "");
        if (txn) {
            if (create_if_missing) {
                WriteTransaction* w = nullptr;
                if (auto s = needWrite(txn, w); s != DATY_OK) {
                    return s;
                }
                c = db->db.openOrCreateCollection(*w, name, co);
            } else {
                c = db->db.openCollection(txn->base(), name);
            }
        } else {
            c = create_if_missing ? db->db.openOrCreateCollection(name, co) : db->db.openCollection(name);
        }
        if (!c) {
            return fail(c.error());
        }
        *out_collection = new daty_collection{std::move(*c)};
        return ok();
    });
}

void daty_collection_free(daty_collection* collection) {
    try {
        delete collection;
    } catch (...) {
    }
}

daty_status daty_collection_drop(daty_db* db, daty_txn* txn, const char* name) {
    return guard([&]() -> daty_status {
        if (!db) {
            return nullArg("db");
        }
        if (!name) {
            return nullArg("name");
        }
        WriteTransaction* w = nullptr;
        if (auto s = needWrite(txn, w); s != DATY_OK) {
            return s;
        }
        return check(w ? db->db.dropCollection(*w, name) : db->db.dropCollection(name));
    });
}

daty_status daty_collection_rename(daty_db* db, daty_txn* txn, const char* from, const char* to) {
    return guard([&]() -> daty_status {
        if (!db) {
            return nullArg("db");
        }
        if (!from || !to) {
            return nullArg("name");
        }
        WriteTransaction* w = nullptr;
        if (auto s = needWrite(txn, w); s != DATY_OK) {
            return s;
        }
        return check(w ? db->db.renameCollection(*w, from, to) : db->db.renameCollection(from, to));
    });
}

daty_status daty_collection_list(daty_db* db, daty_txn* txn, daty_buffer* out_names, uint64_t* out_count) {
    return guard([&]() -> daty_status {
        if (!out_names) {
            return nullArg("out_names");
        }
        out_names->data = nullptr;
        out_names->size = 0;
        if (!db) {
            return nullArg("db");
        }
        auto list = txn ? db->db.listCollections(txn->base()) : db->db.listCollections();
        if (!list) {
            return fail(list.error());
        }
        std::string joined;
        for (const auto& c : *list) {
            joined += c.name;
            joined.push_back('\0');
        }
        if (out_count) {
            *out_count = list->size();
        }
        return fillBuffer(out_names, joined);
    });
}

daty_status daty_collection_count(daty_collection* collection, daty_txn* txn, uint64_t* out_count) {
    return guard([&]() -> daty_status {
        if (!collection) {
            return nullArg("collection");
        }
        if (!out_count) {
            return nullArg("out_count");
        }
        auto n = txn ? collection->c.count(txn->base()) : collection->c.count();
        if (!n) {
            return fail(n.error());
        }
        *out_count = *n;
        return ok();
    });
}

// ---- 레코드 ----

daty_status daty_put(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                     const void* value, uint64_t value_size, uint32_t mode) {
    return guard([&]() -> daty_status {
        if (!collection) {
            return nullArg("collection");
        }
        if (!validBytes(key, key_size) || !validBytes(value, value_size)) {
            return nullArg("key or value");
        }
        PutMode m;
        switch (mode) {
        case DATY_PUT_UPSERT:
            m = PutMode::Upsert;
            break;
        case DATY_PUT_INSERT_ONLY:
            m = PutMode::InsertOnly;
            break;
        case DATY_PUT_UPDATE_ONLY:
            m = PutMode::UpdateOnly;
            break;
        default:
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown put mode");
        }
        WriteTransaction* w = nullptr;
        if (auto s = needWrite(txn, w); s != DATY_OK) {
            return s;
        }
        const auto k = bytes(key, key_size);
        const auto v = bytes(value, value_size);
        return check(w ? collection->c.put(*w, k, v, m) : collection->c.put(k, v, m));
    });
}

daty_status daty_get(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                     daty_buffer* out_value) {
    return guard([&]() -> daty_status {
        if (!out_value) {
            return nullArg("out_value");
        }
        out_value->data = nullptr;
        out_value->size = 0;
        if (!collection) {
            return nullArg("collection");
        }
        if (!validBytes(key, key_size)) {
            return nullArg("key");
        }
        auto v = txn ? collection->c.get(txn->base(), bytes(key, key_size)) : collection->c.get(bytes(key, key_size));
        if (!v) {
            return fail(v.error());
        }
        return fillBuffer(out_value, *v);
    });
}

daty_status daty_get_into(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                          void* buffer, uint64_t capacity, uint64_t* out_size) {
    return guard([&]() -> daty_status {
        if (!collection) {
            return nullArg("collection");
        }
        if (!out_size) {
            return nullArg("out_size");
        }
        if (!validBytes(key, key_size) || !validBytes(buffer, capacity)) {
            return nullArg("key or buffer");
        }
        auto v = txn ? collection->c.get(txn->base(), bytes(key, key_size)) : collection->c.get(bytes(key, key_size));
        if (!v) {
            return fail(v.error());
        }
        *out_size = v->size();
        if (v->size() > capacity) {
            return fail(DATY_ERROR_BUFFER_TOO_SMALL,
                        "BufferTooSmall: value is " + std::to_string(v->size()) + " bytes");
        }
        if (!v->empty()) {
            std::memcpy(buffer, v->data(), v->size());
        }
        return ok();
    });
}

daty_status daty_contains(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                          int32_t* out_found) {
    return guard([&]() -> daty_status {
        if (!collection) {
            return nullArg("collection");
        }
        if (!out_found) {
            return nullArg("out_found");
        }
        if (!validBytes(key, key_size)) {
            return nullArg("key");
        }
        auto r = txn ? collection->c.contains(txn->base(), bytes(key, key_size))
                     : collection->c.contains(bytes(key, key_size));
        if (!r) {
            return fail(r.error());
        }
        *out_found = *r ? 1 : 0;
        return ok();
    });
}

daty_status daty_erase(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                       int32_t* out_erased) {
    return guard([&]() -> daty_status {
        if (!collection) {
            return nullArg("collection");
        }
        if (!validBytes(key, key_size)) {
            return nullArg("key");
        }
        WriteTransaction* w = nullptr;
        if (auto s = needWrite(txn, w); s != DATY_OK) {
            return s;
        }
        auto r = w ? collection->c.erase(*w, bytes(key, key_size)) : collection->c.erase(bytes(key, key_size));
        if (!r) {
            return fail(r.error());
        }
        if (out_erased) {
            *out_erased = *r ? 1 : 0;
        }
        return ok();
    });
}

// ---- 커서 ----

daty_status daty_cursor_open(daty_collection* collection, daty_txn* txn, daty_cursor** out_cursor) {
    return guard([&]() -> daty_status {
        if (!out_cursor) {
            return nullArg("out_cursor");
        }
        *out_cursor = nullptr;
        if (!collection) {
            return nullArg("collection");
        }
        if (!txn) {
            return nullArg("txn");
        }
        auto c = collection->c.cursor(txn->base());
        if (!c) {
            return fail(c.error());
        }
        *out_cursor = new daty_cursor{std::move(*c)};
        return ok();
    });
}

#define DATY_CURSOR_OP(name, call)                                                                                     \
    daty_status name(daty_cursor* cursor) {                                                                            \
        return guard([&]() -> daty_status {                                                                            \
            if (!cursor) {                                                                                             \
                return nullArg("cursor");                                                                              \
            }                                                                                                          \
            return check(cursor->c.call());                                                                            \
        });                                                                                                            \
    }

DATY_CURSOR_OP(daty_cursor_seek_first, seekFirst)
DATY_CURSOR_OP(daty_cursor_seek_last, seekLast)
DATY_CURSOR_OP(daty_cursor_next, next)
DATY_CURSOR_OP(daty_cursor_prev, prev)
#undef DATY_CURSOR_OP

daty_status daty_cursor_seek(daty_cursor* cursor, const void* key, uint64_t key_size) {
    return guard([&]() -> daty_status {
        if (!cursor) {
            return nullArg("cursor");
        }
        if (!validBytes(key, key_size)) {
            return nullArg("key");
        }
        return check(cursor->c.seek(bytes(key, key_size)));
    });
}

daty_status daty_cursor_seek_for_prev(daty_cursor* cursor, const void* key, uint64_t key_size) {
    return guard([&]() -> daty_status {
        if (!cursor) {
            return nullArg("cursor");
        }
        if (!validBytes(key, key_size)) {
            return nullArg("key");
        }
        return check(cursor->c.seekForPrev(bytes(key, key_size)));
    });
}

int32_t daty_cursor_valid(const daty_cursor* cursor) { return cursor && cursor->c.valid() ? 1 : 0; }

daty_status daty_cursor_key(daty_cursor* cursor, const uint8_t** out_data, uint64_t* out_size) {
    return guard([&]() -> daty_status {
        if (!cursor || !out_data || !out_size) {
            return nullArg("cursor or output");
        }
        if (!cursor->c.valid()) {
            return fail(DATY_ERROR_INVALID_STATE, "InvalidState: cursor is not positioned on a record");
        }
        const auto k = cursor->c.key();
        *out_data = reinterpret_cast<const uint8_t*>(k.data());
        *out_size = k.size();
        return ok();
    });
}

daty_status daty_cursor_value(daty_cursor* cursor, const uint8_t** out_data, uint64_t* out_size) {
    return guard([&]() -> daty_status {
        if (!cursor || !out_data || !out_size) {
            return nullArg("cursor or output");
        }
        auto v = cursor->c.value();
        if (!v) {
            return fail(v.error());
        }
        *out_data = reinterpret_cast<const uint8_t*>(v->data());
        *out_size = v->size();
        return ok();
    });
}

void daty_cursor_free(daty_cursor* cursor) {
    try {
        delete cursor;
    } catch (...) {
    }
}

// ---- 백업 ----

daty_status daty_backup_create(daty_db* db, const char* target_path, uint32_t flags) {
    return guard([&]() -> daty_status {
        if (!db) {
            return nullArg("db");
        }
        if (!target_path) {
            return nullArg("target_path");
        }
        if (flags & ~(DATY_BACKUP_OVERWRITE | DATY_BACKUP_NO_VERIFY)) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown backup flags");
        }
        BackupOptions o;
        o.overwrite = (flags & DATY_BACKUP_OVERWRITE) != 0;
        o.verify = (flags & DATY_BACKUP_NO_VERIFY) == 0;
        auto r = DatabaseBackup::create(db->db, std::filesystem::path(std::u8string(
                                                    reinterpret_cast<const char8_t*>(target_path))),
                                        o);
        return r ? ok() : fail(r.error());
    });
}

daty_status daty_backup_verify(const char* backup_path, daty_verify_result* out_result) {
    return guard([&]() -> daty_status {
        if (!backup_path) {
            return nullArg("backup_path");
        }
        if (!out_result) {
            return nullArg("out_result");
        }
        if (out_result->struct_size < offsetof(daty_verify_result, issue_count)) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: daty_verify_result.struct_size is too small");
        }
        auto rep = DatabaseBackup::verify(
            std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(backup_path))));
        if (!rep) {
            return fail(rep.error());
        }
        return writeVerify(*rep, out_result);
    });
}

daty_status daty_backup_restore(const char* backup_path, const char* target_path, uint32_t flags) {
    return guard([&]() -> daty_status {
        if (!backup_path || !target_path) {
            return nullArg("path");
        }
        if (flags & ~(DATY_BACKUP_OVERWRITE | DATY_BACKUP_NO_VERIFY)) {
            return fail(DATY_ERROR_INVALID_ARGUMENT, "InvalidArgument: unknown restore flags");
        }
        RestoreOptions o;
        o.overwrite = (flags & DATY_BACKUP_OVERWRITE) != 0;
        o.verify = (flags & DATY_BACKUP_NO_VERIFY) == 0;
        auto r = DatabaseBackup::restore(
            std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(backup_path))),
            std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(target_path))), o);
        return r ? ok() : fail(r.error());
    });
}

} // extern "C"
