// datoryta CLI — SDK 와 같은 트랜잭션 · 보안 정책. docs/CLI.md
//
// 종료 코드: 0 성공 · 1 오류 · 2 사용법 오류 · 3 검증 실패 (verify 가 문제를 찾음) · 4 키 없음 (get)
// 읽기 명령 (info · collections · get · scan · stats · verify · export) 은 데이터베이스를 읽기 전용으로 연다 —
// 복구가 필요한 WAL 도 메모리에서만 적용하고 파일을 바꾸지 않는다. 쓰기 명령은 --read-only 를 거부한다.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/Datoryta.hpp>
#include <serivexa/base/Base64.hpp>
#include <serivexa/datamodel/Value.hpp>
#include <serivexa/json/JsonReader.hpp>
#include <serivexa/json/JsonWriter.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace dt = datoryta;
namespace fs = std::filesystem;
using dt::u64;
using dt::usize;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitUsage = 2;
constexpr int kExitVerifyFailed = 3;
constexpr int kExitNotFound = 4;

const char* kUsage = R"(usage: datoryta <command> [options]

commands:
  create      <db>                               create a new database (fails if it exists)
  info        <db>                               file format, sizes, transaction and WAL state
  collections <db>                               list collections with record counts
  put         <db> <collection> <key> [value]    store a value (creates the collection if missing)
  get         <db> <collection> <key>            print a value (exit code 4 if the key is missing)
  erase       <db> <collection> <key>            delete a key
  scan        <db> <collection>                  list records in key order
  stats       <db>                               cache, page and collection statistics
  verify      <db>                               full integrity check (exit code 3 on problems)
  checkpoint  <db>                               write committed pages to the database file, reset the WAL
  backup      <db> <target>                      consistent snapshot into a new database file
  restore     <backup> <target>                  verify a backup and restore it (keeps the old target)
  export      <db> <output.jsonl>                all records as JSON lines
  import      <db> <input.jsonl>                 load records written by export
  version                                        library and format versions

options:
  --json                       machine-readable output on stdout
  --read-only                  open read-only (default for read commands; refused by write commands)
  --page-size <n>              create: 4096 (default), 8192, 16384, 32768, 65536
  --no-sync                    write commands: commit without syncing the WAL (Durability::NoSync)
  --lock-timeout <ms>          wait for locks this long (default 5000)
  --max-value-size <n[K|M|G]>  limit for values read from files or the database
  --insert | --update          put: fail if the key exists / does not exist (default: upsert)
  --value-file <path>          put: read the value from a file (binary safe)
  --hex-key | --hex-value      keys / values given as hexadecimal
  --hex                        get / scan: print values as hexadecimal
  -o, --output <path>          get: write the value to a file (refuses to overwrite without --force)
  --prefix <p> --from <k> --to <k> --reverse --limit <n> --keys-only     scan options (--to is exclusive)
  --collection <name>          export: only this collection
  --batch <n>                  import: records per transaction (default 10000; 0 = one transaction)
  --compression <none|lz4|zstd>  put: compression for a newly created collection
  --package                    backup / restore: .tar.zst package with manifest (if built with Archive)
  --force                      replace an existing target file (backup keeps no copy; restore keeps the old one)
)";

struct UsageError {
    std::string message;
};

struct Args {
    std::string command;
    std::vector<std::string> positional;
    bool json = false;
    bool readOnly = false;
    bool noSync = false;
    std::optional<dt::u32> pageSize;
    std::optional<u64> lockTimeout;
    std::optional<u64> maxValueSize;
    dt::PutMode mode = dt::PutMode::Upsert;
    std::optional<std::string> valueFile;
    bool hexKey = false;
    bool hexValue = false;
    bool hex = false;
    std::optional<std::string> output;
    std::optional<std::string> prefix, from, to;
    bool reverse = false;
    u64 limit = 0;
    bool keysOnly = false;
    std::optional<std::string> collection;
    u64 batch = 10000;
    dt::ValueCompression compression = dt::ValueCompression::None;
    bool package = false;
    bool force = false;
};

std::optional<u64> parseNumber(std::string_view s, bool allowSuffix) {
    if (s.empty()) {
        return std::nullopt;
    }
    u64 mult = 1;
    if (allowSuffix) {
        const char last = s.back();
        if (last == 'K' || last == 'k') {
            mult = dt::kKiB;
        } else if (last == 'M' || last == 'm') {
            mult = dt::kMiB;
        } else if (last == 'G' || last == 'g') {
            mult = dt::kGiB;
        }
        if (mult != 1) {
            s.remove_suffix(1);
        }
    }
    if (s.empty()) {
        return std::nullopt;
    }
    u64 v = 0;
    for (char c : s) {
        if (c < '0' || c > '9' || v > (~u64{0} - 9) / 10) {
            return std::nullopt;
        }
        v = v * 10 + static_cast<u64>(c - '0');
    }
    if (v > ~u64{0} / mult) {
        return std::nullopt;
    }
    return v * mult;
}

Args parseArgs(const std::vector<std::string>& argv) {
    Args a;
    if (argv.size() < 2) {
        throw UsageError{""};
    }
    a.command = argv[1];
    auto need = [&](usize& i) -> const std::string& {
        if (i + 1 >= argv.size()) {
            throw UsageError{"option " + argv[i] + " needs a value"};
        }
        return argv[++i];
    };
    auto number = [&](usize& i, bool suffix) -> u64 {
        const auto& opt = argv[i];
        auto v = parseNumber(need(i), suffix);
        if (!v) {
            throw UsageError{"invalid number for " + opt};
        }
        return *v;
    };
    for (usize i = 2; i < argv.size(); ++i) {
        const std::string& s = argv[i];
        if (s == "--json") {
            a.json = true;
        } else if (s == "--read-only") {
            a.readOnly = true;
        } else if (s == "--no-sync") {
            a.noSync = true;
        } else if (s == "--page-size") {
            const u64 v = number(i, true);
            if (v > 0xFFFFFFFFu) {
                throw UsageError{"page size is too large"};
            }
            a.pageSize = static_cast<dt::u32>(v);
        } else if (s == "--lock-timeout") {
            a.lockTimeout = number(i, false);
        } else if (s == "--max-value-size") {
            a.maxValueSize = number(i, true);
        } else if (s == "--insert") {
            a.mode = dt::PutMode::InsertOnly;
        } else if (s == "--update") {
            a.mode = dt::PutMode::UpdateOnly;
        } else if (s == "--value-file") {
            a.valueFile = need(i);
        } else if (s == "--hex-key") {
            a.hexKey = true;
        } else if (s == "--hex-value") {
            a.hexValue = true;
        } else if (s == "--hex") {
            a.hex = true;
        } else if (s == "-o" || s == "--output") {
            a.output = need(i);
        } else if (s == "--prefix") {
            a.prefix = need(i);
        } else if (s == "--from") {
            a.from = need(i);
        } else if (s == "--to") {
            a.to = need(i);
        } else if (s == "--reverse") {
            a.reverse = true;
        } else if (s == "--limit") {
            a.limit = number(i, false);
        } else if (s == "--keys-only") {
            a.keysOnly = true;
        } else if (s == "--collection") {
            a.collection = need(i);
        } else if (s == "--batch") {
            a.batch = number(i, false);
        } else if (s == "--compression") {
            const auto& c = need(i);
            if (c == "none") {
                a.compression = dt::ValueCompression::None;
            } else if (c == "lz4") {
                a.compression = dt::ValueCompression::Lz4;
            } else if (c == "zstd") {
                a.compression = dt::ValueCompression::Zstd;
            } else {
                throw UsageError{"unknown compression '" + c + "'"};
            }
        } else if (s == "--package") {
            a.package = true;
        } else if (s == "--force") {
            a.force = true;
        } else if (s.size() > 1 && s[0] == '-' && s != "-") {
            throw UsageError{"unknown option " + s};
        } else {
            a.positional.push_back(s);
        }
    }
    return a;
}

fs::path toPath(const std::string& utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string toUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

void out(std::string_view s) { std::fwrite(s.data(), 1, s.size(), stdout); }

bool isUtf8(std::string_view s) {
    usize i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        usize n = 0;
        unsigned cp = 0;
        if ((c & 0xE0) == 0xC0) {
            n = 1;
            cp = c & 0x1Fu;
        } else if ((c & 0xF0) == 0xE0) {
            n = 2;
            cp = c & 0x0Fu;
        } else if ((c & 0xF8) == 0xF0) {
            n = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (s.size() - i <= n) {
            return false;
        }
        for (usize k = 1; k <= n; ++k) {
            const auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += n + 1;
    }
    return true;
}

std::string toHex(std::string_view s) {
    static constexpr char k[] = "0123456789abcdef";
    std::string r;
    r.reserve(s.size() * 2);
    for (unsigned char c : s) {
        r.push_back(k[c >> 4]);
        r.push_back(k[c & 15]);
    }
    return r;
}

std::optional<std::string> fromHex(std::string_view s) {
    if (s.size() % 2 != 0) {
        return std::nullopt;
    }
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    std::string r;
    for (usize i = 0; i < s.size(); i += 2) {
        const int h = nib(s[i]), l = nib(s[i + 1]);
        if (h < 0 || l < 0) {
            return std::nullopt;
        }
        r.push_back(static_cast<char>(h * 16 + l));
    }
    return r;
}

// 사람이 읽는 출력: 인쇄할 수 없는 바이트는 \xNN
std::string printable(std::string_view s) {
    if (isUtf8(s)) {
        bool clean = true;
        for (unsigned char c : s) {
            if (c < 0x20 || c == 0x7F || c == '\\') {
                clean = false;
                break;
            }
        }
        if (clean) {
            return std::string(s);
        }
    }
    std::string r;
    char buf[8];
    for (unsigned char c : s) {
        if (c >= 0x20 && c < 0x7F && c != '\\') {
            r.push_back(static_cast<char>(c));
        } else {
            std::snprintf(buf, sizeof buf, "\\x%02x", c);
            r += buf;
        }
    }
    return r;
}

// JSON 에 바이트열: UTF-8 이면 문자열 필드, 아니면 <name>Base64 필드
void setBytes(serivexa::Object& o, const std::string& name, std::string_view bytes) {
    if (isUtf8(bytes)) {
        o.set(name, serivexa::Value(std::string(bytes)));
    } else {
        o.set(name + "Base64", serivexa::Value(serivexa::encodeBase64(
                                   std::span<const dt::u8>(reinterpret_cast<const dt::u8*>(bytes.data()), bytes.size()))));
    }
}

void printJson(serivexa::Value v, bool pretty = true) {
    serivexa::json::WriteOptions wo;
    if (pretty) {
        wo.indent = 2;
    }
    if (auto t = serivexa::json::write(v, wo); t) {
        out(*t);
        out("\n");
    } else {
        std::fprintf(stderr, "datoryta: cannot write JSON: %s\n", t.error().describe().c_str());
    }
}

int fail(const dt::Error& e, bool json) {
    if (json) {
        serivexa::Object o;
        o.set("ok", serivexa::Value(false));
        o.set("error", serivexa::Value(std::string(dt::errorCodeName(e.code))));
        o.set("message", serivexa::Value(e.message));
        o.set("context", serivexa::Value(e.context));
        printJson(serivexa::Value(std::move(o)), false);
    }
    std::fprintf(stderr, "datoryta: error: %s\n", e.describe().c_str());
    return kExitError;
}

int usage(const std::string& message) {
    if (!message.empty()) {
        std::fprintf(stderr, "datoryta: %s\n\n", message.c_str());
    }
    std::fputs(kUsage, stderr);
    return kExitUsage;
}

void requireArgs(const Args& a, usize n, const char* shape) {
    if (a.positional.size() != n) {
        throw UsageError{std::string("usage: datoryta ") + a.command + " " + shape};
    }
}

dt::DatabaseOptions dbOptions(const Args& a, bool write) {
    dt::DatabaseOptions o;
    o.mode = dt::OpenMode::OpenExisting;
    o.readOnly = !write || a.readOnly;
    if (a.noSync) {
        o.durability = dt::Durability::NoSync;
    }
    if (a.lockTimeout) {
        o.lockTimeout = std::chrono::milliseconds(*a.lockTimeout);
    }
    if (a.maxValueSize) {
        o.limits.maxValueSize = *a.maxValueSize;
        o.limits.maxCompressionOutputSize = std::min(o.limits.maxCompressionOutputSize, *a.maxValueSize);
    }
    return o;
}

dt::Result<dt::Database> openDb(const Args& a, bool write) {
    if (write && a.readOnly) {
        return dt::makeError(dt::ErrorCode::InvalidArgument, "command '" + a.command + "' writes; --read-only refused");
    }
    return dt::Database::open(toPath(a.positional.at(0)), dbOptions(a, write));
}

std::optional<std::string> readFileLimited(const fs::path& p, u64 limit, dt::Error& err) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec) {
        err = dt::Error{dt::ErrorCode::IoError, "cannot read file: " + ec.message(), toUtf8(p), 0};
        return std::nullopt;
    }
    if (size > limit) {
        err = dt::Error{dt::ErrorCode::LimitExceeded, "file is larger than the value size limit", toUtf8(p), 0};
        return std::nullopt;
    }
    std::ifstream f(p, std::ios::binary);
    std::string data(static_cast<usize>(size), '\0');
    if (!f.read(data.data(), static_cast<std::streamsize>(size))) {
        err = dt::Error{dt::ErrorCode::IoError, "cannot read file", toUtf8(p), 0};
        return std::nullopt;
    }
    return data;
}

std::string keyArg(const Args& a, const std::string& raw) {
    if (!a.hexKey) {
        return raw;
    }
    auto k = fromHex(raw);
    if (!k) {
        throw UsageError{"--hex-key: invalid hexadecimal key"};
    }
    return *k;
}

serivexa::Value infoJson(const dt::DatabaseInfo& i) {
    serivexa::Object o;
    o.set("path", serivexa::Value(i.path));
    o.set("databaseId", serivexa::Value(i.databaseId));
    o.set("formatVersion", serivexa::Value(static_cast<u64>(i.formatVersion)));
    o.set("minReaderVersion", serivexa::Value(static_cast<u64>(i.minReaderVersion)));
    o.set("pageSize", serivexa::Value(static_cast<u64>(i.pageSize)));
    o.set("pageCount", serivexa::Value(i.pageCount));
    o.set("freePageCount", serivexa::Value(i.freePageCount));
    o.set("fileSize", serivexa::Value(i.fileSize));
    o.set("walSize", serivexa::Value(i.walSize));
    o.set("lastCommittedTransaction", serivexa::Value(i.lastCommittedTransaction));
    o.set("walGeneration", serivexa::Value(i.walGeneration));
    o.set("collectionCount", serivexa::Value(i.collectionCount));
    o.set("requiredFeatures", serivexa::Value(i.requiredFeatures));
    o.set("createdUnixMs", serivexa::Value(i.createdUnixMs));
    o.set("readOnly", serivexa::Value(i.readOnly));
    o.set("failed", serivexa::Value(i.failed));
    o.set("durability", serivexa::Value(std::string(dt::durabilityName(i.durability))));
    return serivexa::Value(std::move(o));
}

void printRecoveryNote(const dt::Database& db) {
    const auto r = db.recoveryReport();
    if (r.performed) {
        std::fprintf(stderr, "datoryta: recovered %llu transaction(s) from the WAL%s\n",
                     static_cast<unsigned long long>(r.transactionsApplied),
                     r.appliedInMemoryOnly ? " (in memory only — read-only open)" : "");
    }
    if (!r.preservedWalPath.empty()) {
        std::fprintf(stderr, "datoryta: discarded WAL tail preserved at %s\n", r.preservedWalPath.c_str());
    }
}

// ---- 명령 ----

int cmdCreate(const Args& a) {
    requireArgs(a, 1, "<db>");
    if (a.readOnly) {
        throw UsageError{"create writes; --read-only refused"};
    }
    dt::DatabaseOptions o;
    o.mode = dt::OpenMode::CreateNew;
    if (a.pageSize) {
        o.pageSize = *a.pageSize;
    }
    auto db = dt::Database::open(toPath(a.positional[0]), o);
    if (!db) {
        return fail(db.error(), a.json);
    }
    if (auto s = db->close(); !s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}, {"path", serivexa::Value(a.positional[0])}}));
    } else {
        std::printf("created %s\n", a.positional[0].c_str());
    }
    return kExitOk;
}

int cmdInfo(const Args& a) {
    requireArgs(a, 1, "<db>");
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    printRecoveryNote(*db);
    auto i = db->info();
    if (!i) {
        return fail(i.error(), a.json);
    }
    if (a.json) {
        printJson(infoJson(*i));
        return kExitOk;
    }
    std::printf("path:               %s\n", i->path.c_str());
    std::printf("database id:        %s\n", i->databaseId.c_str());
    std::printf("format version:     %u (min reader %u)\n", i->formatVersion, i->minReaderVersion);
    std::printf("page size:          %u\n", i->pageSize);
    std::printf("pages:              %llu (%llu free)\n", static_cast<unsigned long long>(i->pageCount),
                static_cast<unsigned long long>(i->freePageCount));
    std::printf("file size:          %llu bytes\n", static_cast<unsigned long long>(i->fileSize));
    std::printf("wal size:           %llu bytes (generation %llu)\n", static_cast<unsigned long long>(i->walSize),
                static_cast<unsigned long long>(i->walGeneration));
    std::printf("last transaction:   %llu\n", static_cast<unsigned long long>(i->lastCommittedTransaction));
    std::printf("collections:        %llu\n", static_cast<unsigned long long>(i->collectionCount));
    std::printf("required features:  0x%llx\n", static_cast<unsigned long long>(i->requiredFeatures));
    return kExitOk;
}

int cmdCollections(const Args& a) {
    requireArgs(a, 1, "<db>");
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto list = db->listCollections();
    if (!list) {
        return fail(list.error(), a.json);
    }
    if (a.json) {
        serivexa::Array arr;
        for (const auto& c : *list) {
            serivexa::Object o;
            o.set("name", serivexa::Value(c.name));
            o.set("id", serivexa::Value(c.id));
            o.set("records", serivexa::Value(c.recordCount));
            o.set("compression", serivexa::Value(std::string(dt::valueCompressionName(c.options.compression))));
            arr.push_back(serivexa::Value(std::move(o)));
        }
        printJson(serivexa::Value(std::move(arr)));
        return kExitOk;
    }
    for (const auto& c : *list) {
        std::printf("%s\t%llu\n", printable(c.name).c_str(), static_cast<unsigned long long>(c.recordCount));
    }
    return kExitOk;
}

int cmdPut(const Args& a) {
    if (a.positional.size() != (a.valueFile ? 3u : 4u)) {
        throw UsageError{"usage: datoryta put <db> <collection> <key> <value>   (or --value-file <path> instead of <value>)"};
    }
    const std::string key = keyArg(a, a.positional[2]);
    std::string value;
    auto opts = dbOptions(a, true);
    if (a.valueFile) {
        dt::Error err;
        auto v = readFileLimited(toPath(*a.valueFile), opts.limits.maxValueSize, err);
        if (!v) {
            return fail(err, a.json);
        }
        value = std::move(*v);
    } else if (a.hexValue) {
        auto v = fromHex(a.positional[3]);
        if (!v) {
            throw UsageError{"--hex-value: invalid hexadecimal value"};
        }
        value = std::move(*v);
    } else {
        value = a.positional[3];
    }
    auto db = openDb(a, true);
    if (!db) {
        return fail(db.error(), a.json);
    }
    printRecoveryNote(*db);
    auto tx = db->beginWrite();
    if (!tx) {
        return fail(tx.error(), a.json);
    }
    auto c = db->openOrCreateCollection(*tx, a.positional[1], dt::CollectionOptions{.compression = a.compression});
    if (!c) {
        return fail(c.error(), a.json);
    }
    if (auto s = c->put(*tx, key, value, a.mode); !s) {
        return fail(s.error(), a.json);
    }
    if (auto s = tx->commit(); !s) {
        return fail(s.error(), a.json);
    }
    if (auto s = db->close(); !s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}}), false);
    }
    return kExitOk;
}

int cmdGet(const Args& a) {
    requireArgs(a, 3, "<db> <collection> <key>");
    const std::string key = keyArg(a, a.positional[2]);
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto c = db->openCollection(a.positional[1]);
    if (!c) {
        return fail(c.error(), a.json);
    }
    auto v = c->find(key);
    if (!v) {
        return fail(v.error(), a.json);
    }
    if (!*v) {
        if (a.json) {
            printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}, {"found", serivexa::Value(false)}}),
                      false);
        } else {
            std::fprintf(stderr, "datoryta: key not found\n");
        }
        return kExitNotFound;
    }
    if (a.output) {
        const auto p = toPath(*a.output);
        if (fs::exists(p) && !a.force) {
            return fail(dt::Error{dt::ErrorCode::AlreadyExists, "output file exists (use --force)", *a.output, 0}, a.json);
        }
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write((*v)->data(), static_cast<std::streamsize>((*v)->size()));
        if (!f) {
            return fail(dt::Error{dt::ErrorCode::IoError, "cannot write output file", *a.output, 0}, a.json);
        }
        return kExitOk;
    }
    if (a.json) {
        serivexa::Object o;
        o.set("ok", serivexa::Value(true));
        o.set("found", serivexa::Value(true));
        setBytes(o, "key", key);
        setBytes(o, "value", **v);
        printJson(serivexa::Value(std::move(o)), false);
    } else if (a.hex) {
        out(toHex(**v));
        out("\n");
    } else {
        out(**v); // 원본 바이트
    }
    return kExitOk;
}

int cmdErase(const Args& a) {
    requireArgs(a, 3, "<db> <collection> <key>");
    const std::string key = keyArg(a, a.positional[2]);
    auto db = openDb(a, true);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto c = db->openCollection(a.positional[1]);
    if (!c) {
        return fail(c.error(), a.json);
    }
    auto r = c->erase(key);
    if (!r) {
        return fail(r.error(), a.json);
    }
    if (auto s = db->close(); !s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}, {"erased", serivexa::Value(*r)}}),
                  false);
    } else if (!*r) {
        std::fprintf(stderr, "datoryta: key not found\n");
    }
    return *r ? kExitOk : kExitNotFound;
}

int cmdScan(const Args& a) {
    requireArgs(a, 2, "<db> <collection>");
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto c = db->openCollection(a.positional[1]);
    if (!c) {
        return fail(c.error(), a.json);
    }
    dt::ScanOptions o;
    if (a.prefix) {
        o.prefix = a.hexKey ? keyArg(a, *a.prefix) : *a.prefix;
    }
    if (a.from) {
        o.lowerBound = keyArg(a, *a.from);
    }
    if (a.to) {
        o.upperBound = keyArg(a, *a.to);
    }
    o.reverse = a.reverse;
    o.limit = a.limit;
    o.keysOnly = a.keysOnly;
    auto r = c->scan(o);
    if (!r) {
        return fail(r.error(), a.json);
    }
    if (a.json) {
        serivexa::Array arr;
        for (const auto& rec : *r) {
            serivexa::Object e;
            setBytes(e, "key", rec.key);
            if (!a.keysOnly) {
                setBytes(e, "value", rec.value);
            }
            arr.push_back(serivexa::Value(std::move(e)));
        }
        printJson(serivexa::Value(std::move(arr)));
        return kExitOk;
    }
    for (const auto& rec : *r) {
        std::string line = printable(rec.key);
        if (!a.keysOnly) {
            line += "\t";
            line += a.hex ? toHex(rec.value) : printable(rec.value);
        }
        line += "\n";
        out(line);
    }
    return kExitOk;
}

int cmdStats(const Args& a) {
    requireArgs(a, 1, "<db>");
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto s = db->statistics(true);
    if (!s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        serivexa::Object o;
        o.set("info", infoJson(s->info));
        serivexa::Object cache;
        cache.set("capacityPages", serivexa::Value(s->cache.capacityPages));
        cache.set("cachedPages", serivexa::Value(s->cache.cachedPages));
        cache.set("dirtyPages", serivexa::Value(s->cache.dirtyPages));
        cache.set("hits", serivexa::Value(s->cache.hits));
        cache.set("misses", serivexa::Value(s->cache.misses));
        cache.set("evictions", serivexa::Value(s->cache.evictions));
        o.set("cache", serivexa::Value(std::move(cache)));
        serivexa::Array colls;
        for (const auto& c : s->collections) {
            serivexa::Object e;
            e.set("name", serivexa::Value(c.name));
            e.set("records", serivexa::Value(c.recordCount));
            e.set("treeHeight", serivexa::Value(static_cast<u64>(c.treeHeight)));
            e.set("leafPages", serivexa::Value(c.leafPages));
            e.set("internalPages", serivexa::Value(c.internalPages));
            e.set("overflowPages", serivexa::Value(c.overflowPages));
            e.set("keyBytes", serivexa::Value(c.keyBytes));
            e.set("storedValueBytes", serivexa::Value(c.storedValueBytes));
            colls.push_back(serivexa::Value(std::move(e)));
        }
        o.set("collections", serivexa::Value(std::move(colls)));
        printJson(serivexa::Value(std::move(o)));
        return kExitOk;
    }
    std::printf("pages:        %llu (%llu free), page size %u\n", static_cast<unsigned long long>(s->info.pageCount),
                static_cast<unsigned long long>(s->info.freePageCount), s->info.pageSize);
    std::printf("file / wal:   %llu / %llu bytes\n", static_cast<unsigned long long>(s->info.fileSize),
                static_cast<unsigned long long>(s->info.walSize));
    std::printf("cache:        %llu/%llu pages, %llu hits, %llu misses\n",
                static_cast<unsigned long long>(s->cache.cachedPages),
                static_cast<unsigned long long>(s->cache.capacityPages), static_cast<unsigned long long>(s->cache.hits),
                static_cast<unsigned long long>(s->cache.misses));
    for (const auto& c : s->collections) {
        std::printf("collection %s: %llu records, height %u, %llu leaf + %llu internal + %llu overflow pages\n",
                    printable(c.name).c_str(), static_cast<unsigned long long>(c.recordCount), c.treeHeight,
                    static_cast<unsigned long long>(c.leafPages), static_cast<unsigned long long>(c.internalPages),
                    static_cast<unsigned long long>(c.overflowPages));
    }
    return kExitOk;
}

int cmdVerify(const Args& a) {
    requireArgs(a, 1, "<db>");
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    printRecoveryNote(*db);
    auto rep = db->verify();
    if (!rep) {
        return fail(rep.error(), a.json);
    }
    if (a.json) {
        serivexa::Object o;
        o.set("ok", serivexa::Value(rep->ok));
        o.set("pagesChecked", serivexa::Value(rep->pagesChecked));
        o.set("recordsChecked", serivexa::Value(rep->recordsChecked));
        o.set("collectionsChecked", serivexa::Value(rep->collectionsChecked));
        o.set("freePages", serivexa::Value(rep->freePages));
        o.set("unreferencedPages", serivexa::Value(rep->unreferencedPages));
        serivexa::Array issues;
        for (const auto& i : rep->issues) {
            serivexa::Object e;
            e.set("page", serivexa::Value(i.pageId));
            e.set("error", serivexa::Value(std::string(dt::errorCodeName(i.code))));
            e.set("collection", serivexa::Value(i.collection));
            e.set("message", serivexa::Value(i.message));
            issues.push_back(serivexa::Value(std::move(e)));
        }
        o.set("issues", serivexa::Value(std::move(issues)));
        printJson(serivexa::Value(std::move(o)));
    } else {
        std::printf("%s: %llu pages, %llu records, %llu collections checked\n", rep->ok ? "ok" : "FAILED",
                    static_cast<unsigned long long>(rep->pagesChecked), static_cast<unsigned long long>(rep->recordsChecked),
                    static_cast<unsigned long long>(rep->collectionsChecked));
        for (const auto& i : rep->issues) {
            std::printf("  page %llu %s: %s\n", static_cast<unsigned long long>(i.pageId), printable(i.collection).c_str(),
                        i.message.c_str());
        }
    }
    return rep->ok ? kExitOk : kExitVerifyFailed;
}

int cmdCheckpoint(const Args& a) {
    requireArgs(a, 1, "<db>");
    auto db = openDb(a, true);
    if (!db) {
        return fail(db.error(), a.json);
    }
    printRecoveryNote(*db);
    if (auto s = db->checkpoint(); !s) {
        return fail(s.error(), a.json);
    }
    if (auto s = db->close(); !s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}}), false);
    }
    return kExitOk;
}

int cmdBackup(const Args& a) {
    requireArgs(a, 2, "<db> <target>");
    auto db = openDb(a, false); // 읽기 전용으로 열어도 일관된 스냅샷을 만들 수 있다
    if (!db) {
        return fail(db.error(), a.json);
    }
    dt::BackupOptions o;
    o.overwrite = a.force;
    auto r = a.package ? dt::DatabaseBackup::createPackage(*db, toPath(a.positional[1]), o)
                       : dt::DatabaseBackup::create(*db, toPath(a.positional[1]), o);
    if (!r) {
        return fail(r.error(), a.json);
    }
    if (a.json) {
        serivexa::Object j;
        j.set("ok", serivexa::Value(true));
        j.set("path", serivexa::Value(toUtf8(r->path)));
        j.set("pages", serivexa::Value(r->pageCount));
        j.set("bytes", serivexa::Value(r->bytes));
        j.set("lastCommittedTransaction", serivexa::Value(r->lastCommittedTransaction));
        printJson(serivexa::Value(std::move(j)), false);
    } else {
        std::printf("backup written: %s (%llu pages, transaction %llu)\n", toUtf8(r->path).c_str(),
                    static_cast<unsigned long long>(r->pageCount),
                    static_cast<unsigned long long>(r->lastCommittedTransaction));
    }
    return kExitOk;
}

int cmdRestore(const Args& a) {
    requireArgs(a, 2, "<backup> <target>");
    if (a.readOnly) {
        throw UsageError{"restore writes; --read-only refused"};
    }
    dt::RestoreOptions o;
    o.overwrite = a.force;
    auto r = a.package ? dt::DatabaseBackup::restorePackage(toPath(a.positional[0]), toPath(a.positional[1]), o)
                       : dt::DatabaseBackup::restore(toPath(a.positional[0]), toPath(a.positional[1]), o);
    if (!r) {
        return fail(r.error(), a.json);
    }
    if (a.json) {
        serivexa::Object j;
        j.set("ok", serivexa::Value(true));
        j.set("path", serivexa::Value(toUtf8(r->path)));
        j.set("preserved", serivexa::Value(toUtf8(r->preservedPath)));
        printJson(serivexa::Value(std::move(j)), false);
    } else {
        std::printf("restored %s\n", toUtf8(r->path).c_str());
        if (!r->preservedPath.empty()) {
            std::printf("previous database kept at %s\n", toUtf8(r->preservedPath).c_str());
        }
    }
    return kExitOk;
}

// export 형식 (JSON Lines): 첫 줄 {"format":"datoryta-export","version":1}
// 이어서 레코드마다 {"collection":..., "key"|"keyBase64":..., "value"|"valueBase64":...}
int cmdExport(const Args& a) {
    requireArgs(a, 2, "<db> <output.jsonl>");
    const auto outPath = toPath(a.positional[1]);
    if (fs::exists(outPath) && !a.force) {
        return fail(dt::Error{dt::ErrorCode::AlreadyExists, "output file exists (use --force)", a.positional[1], 0},
                    a.json);
    }
    auto db = openDb(a, false);
    if (!db) {
        return fail(db.error(), a.json);
    }
    auto rt = db->beginRead(); // 모든 컬렉션을 한 스냅샷에서
    if (!rt) {
        return fail(rt.error(), a.json);
    }
    auto list = db->listCollections(*rt);
    if (!list) {
        return fail(list.error(), a.json);
    }
    const auto tmp = fs::path(outPath).concat(".tmp");
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
        return fail(dt::Error{dt::ErrorCode::IoError, "cannot create output file", toUtf8(tmp), 0}, a.json);
    }
    f << "{\"format\":\"datoryta-export\",\"version\":1}\n";
    u64 records = 0;
    for (const auto& ci : *list) {
        if (a.collection && ci.name != *a.collection) {
            continue;
        }
        auto c = db->openCollection(*rt, ci.name);
        if (!c) {
            return fail(c.error(), a.json);
        }
        auto cur = c->cursor(*rt);
        if (!cur) {
            return fail(cur.error(), a.json);
        }
        for (auto s = cur->seekFirst(); cur->valid(); s = cur->next()) {
            if (!s) {
                return fail(s.error(), a.json);
            }
            auto v = cur->value();
            if (!v) {
                return fail(v.error(), a.json);
            }
            serivexa::Object o;
            o.set("collection", serivexa::Value(ci.name));
            setBytes(o, "key", cur->key());
            setBytes(o, "value", *v);
            auto line = serivexa::json::write(serivexa::Value(std::move(o)));
            if (!line) {
                return fail(dt::Error{dt::ErrorCode::InternalError, line.error().describe(), {}, 0}, a.json);
            }
            f << *line << "\n";
            ++records;
        }
    }
    f.close();
    if (!f) {
        return fail(dt::Error{dt::ErrorCode::IoError, "cannot write output file", toUtf8(tmp), 0}, a.json);
    }
    std::error_code ec;
    fs::rename(tmp, outPath, ec);
    if (ec) {
        return fail(dt::Error{dt::ErrorCode::IoError, "cannot rename output file: " + ec.message(), a.positional[1], 0},
                    a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}, {"records", serivexa::Value(records)}}),
                  false);
    } else {
        std::printf("exported %llu record(s)\n", static_cast<unsigned long long>(records));
    }
    return kExitOk;
}

std::optional<std::string> bytesField(const serivexa::Value& v, const std::string& name, std::string& error) {
    if (const auto* o = v.getObject()) {
        if (const auto* s = o->find(name); s && s->getString()) {
            return *s->getString();
        }
        if (const auto* b = o->find(name + "Base64"); b && b->getString()) {
            auto d = serivexa::decodeBase64(*b->getString());
            if (!d) {
                error = "invalid base64 in " + name + "Base64";
                return std::nullopt;
            }
            return std::string(reinterpret_cast<const char*>(d->data()), d->size());
        }
    }
    error = "missing " + name;
    return std::nullopt;
}

int cmdImport(const Args& a) {
    requireArgs(a, 2, "<db> <input.jsonl>");
    std::ifstream f(toPath(a.positional[1]), std::ios::binary);
    if (!f) {
        return fail(dt::Error{dt::ErrorCode::NotFound, "cannot open input file", a.positional[1], 0}, a.json);
    }
    auto db = openDb(a, true);
    if (!db) {
        return fail(db.error(), a.json);
    }
    const auto limits = dbOptions(a, true).limits;
    std::string line;
    u64 lineNo = 0, records = 0, inTx = 0;
    std::optional<dt::WriteTransaction> tx;
    auto commit = [&]() -> dt::Status {
        if (!tx) {
            return {};
        }
        auto s = tx->commit();
        tx.reset();
        inTx = 0;
        return s;
    };
    while (std::getline(f, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (line.size() > limits.maxValueSize * 2 + limits.maxKeySize * 2 + 4096) {
            return fail(dt::Error{dt::ErrorCode::LimitExceeded, "line is too long", "line " + std::to_string(lineNo), 0},
                        a.json);
        }
        auto v = serivexa::json::parse(line);
        if (!v) {
            return fail(dt::Error{dt::ErrorCode::InvalidArgument, "invalid JSON: " + v.error().describe(),
                                  "line " + std::to_string(lineNo), 0},
                        a.json);
        }
        if (lineNo == 1) {
            const auto* o = v->getObject();
            const auto* fmt = o ? o->find("format") : nullptr;
            if (!fmt || !fmt->getString() || *fmt->getString() != "datoryta-export") {
                return fail(dt::Error{dt::ErrorCode::UnsupportedFormat, "not a datoryta export file", a.positional[1], 0},
                            a.json);
            }
            const auto* ver = o->find("version");
            if (!ver || !ver->getUInt() || *ver->getUInt() != 1) {
                return fail(dt::Error{dt::ErrorCode::UnsupportedFormat, "unsupported export version", a.positional[1], 0},
                            a.json);
            }
            continue;
        }
        std::string err;
        auto coll = bytesField(*v, "collection", err);
        auto key = coll ? bytesField(*v, "key", err) : std::nullopt;
        auto value = key ? bytesField(*v, "value", err) : std::nullopt;
        if (!value) {
            return fail(dt::Error{dt::ErrorCode::InvalidArgument, err, "line " + std::to_string(lineNo), 0}, a.json);
        }
        if (!tx) {
            auto t = db->beginWrite();
            if (!t) {
                return fail(t.error(), a.json);
            }
            tx.emplace(std::move(*t));
        }
        auto c = db->openOrCreateCollection(*tx, *coll);
        if (!c) {
            return fail(c.error(), a.json);
        }
        if (auto s = c->put(*tx, *key, *value); !s) {
            auto e = s.error();
            e.context = "line " + std::to_string(lineNo);
            return fail(e, a.json); // tx 는 rollback — 이 배치는 반영되지 않는다
        }
        ++records;
        if (a.batch != 0 && ++inTx >= a.batch) {
            if (auto s = commit(); !s) {
                return fail(s.error(), a.json);
            }
        }
    }
    if (auto s = commit(); !s) {
        return fail(s.error(), a.json);
    }
    if (lineNo == 0) {
        return fail(dt::Error{dt::ErrorCode::UnsupportedFormat, "empty input file", a.positional[1], 0}, a.json);
    }
    if (auto s = db->close(); !s) {
        return fail(s.error(), a.json);
    }
    if (a.json) {
        printJson(serivexa::Value(serivexa::Object{{"ok", serivexa::Value(true)}, {"records", serivexa::Value(records)}}),
                  false);
    } else {
        std::printf("imported %llu record(s)\n", static_cast<unsigned long long>(records));
    }
    return kExitOk;
}

int cmdVersion(const Args& a) {
    const auto& v = dt::versionInfo();
    if (a.json) {
        serivexa::Object o;
        o.set("version", serivexa::Value(std::string(v.string)));
        o.set("axiontela", serivexa::Value(std::string(v.axiontelaVersion)));
        o.set("compressoryta", serivexa::Value(std::string(v.compressorytaVersion)));
        o.set("fileFormatVersion", serivexa::Value(static_cast<u64>(DATORYTA_FILE_FORMAT_VERSION)));
        o.set("cAbiVersion", serivexa::Value(static_cast<u64>(DATORYTA_C_ABI_VERSION)));
        o.set("compression", serivexa::Value(DATORYTA_HAS_COMPRESSION != 0));
        o.set("backupPackages", serivexa::Value(dt::DatabaseBackup::packageSupported()));
        o.set("gitCommit", serivexa::Value(std::string(DATORYTA_GIT_COMMIT)));
        printJson(serivexa::Value(std::move(o)));
    } else {
        std::printf("datoryta %s (file format %d, C ABI %d, compression %s, backup packages %s)\n", std::string(v.string).c_str(),
                    DATORYTA_FILE_FORMAT_VERSION, DATORYTA_C_ABI_VERSION, DATORYTA_HAS_COMPRESSION ? "yes" : "no",
                    dt::DatabaseBackup::packageSupported() ? "yes" : "no");
    }
    return kExitOk;
}

int run(const std::vector<std::string>& argv) {
    Args a;
    try {
        a = parseArgs(argv);
    } catch (const UsageError& e) {
        return usage(e.message);
    }
    try {
        const auto& c = a.command;
        if (c == "create") {
            return cmdCreate(a);
        }
        if (c == "info") {
            return cmdInfo(a);
        }
        if (c == "collections") {
            return cmdCollections(a);
        }
        if (c == "put") {
            return cmdPut(a);
        }
        if (c == "get") {
            return cmdGet(a);
        }
        if (c == "erase") {
            return cmdErase(a);
        }
        if (c == "scan") {
            return cmdScan(a);
        }
        if (c == "stats") {
            return cmdStats(a);
        }
        if (c == "verify") {
            return cmdVerify(a);
        }
        if (c == "checkpoint") {
            return cmdCheckpoint(a);
        }
        if (c == "backup") {
            return cmdBackup(a);
        }
        if (c == "restore") {
            return cmdRestore(a);
        }
        if (c == "export") {
            return cmdExport(a);
        }
        if (c == "import") {
            return cmdImport(a);
        }
        if (c == "version" || c == "--version") {
            return cmdVersion(a);
        }
        if (c == "help" || c == "--help" || c == "-h") {
            std::fputs(kUsage, stdout);
            return kExitOk;
        }
        return usage("unknown command '" + c + "'");
    } catch (const UsageError& e) {
        return usage(e.message);
    }
}

int guardedRun(const std::vector<std::string>& argv) {
    try {
        return run(argv);
    } catch (const std::bad_alloc&) {
        std::fprintf(stderr, "datoryta: out of memory\n");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "datoryta: internal error: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "datoryta: internal error\n");
    }
    return kExitError;
}

} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    (void)_setmode(_fileno(stdout), _O_BINARY); // get 은 원본 바이트를 쓴다
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        args.push_back(toUtf8(fs::path(argv[i])));
    }
    return guardedRun(args);
}
#else
int main(int argc, char** argv) {
    return guardedRun(std::vector<std::string>(argv, argv + argc));
}
#endif
