cmake_minimum_required(VERSION 3.28)
project(Datoryta VERSION 0.2.0 DESCRIPTION "Cross-platform C++23 embedded data storage SDK" LANGUAGES C CXX)

# Datoryta — 독립 C++23 범용 데이터 저장 SDK. docs/Architecture.md
#
# 타깃: Datoryta::Datoryta (정적 또는 공유 — 한 빌드 트리에 한 종류)
#   Core · Storage (File · Memory) · Page · Buffer · Record · BTree (Index) · WAL · Recovery · Transaction ·
#   Collection · Query (Cursor · Scan) · Compression (선택) · Backup · Integrity · C ABI (선택) · CLI (선택)
#
# 의존 SDK (datoryta.lock.json — 정확한 버전 + SHA-256, 바이너리 패키지 우선):
#   Axiontela 0.3.0      Base (Error 연동) · Text (UTF-8) · Utility (UUID)
#   Compressoryta 0.1.0  CRC-32C (페이지 · WAL 체크섬, 항상) · LZ4 / Zstandard 값 압축 (DATORYTA_ENABLE_COMPRESSION)
#   Serivexa 0.2.0       (CLI 전용) --json 출력 · export / import (JSON Lines)
#   Archivoryta 0.1.0    (선택, DATORYTA_ENABLE_ARCHIVE) 백업 패키지 (.tar.zst)
#   Nexoryta · Mathoryta · Computoryta 는 0.1.0 에서 의존하지 않는다 (docs/Dependencies.md)

set(DATORYTA_IS_TOP_LEVEL ${PROJECT_IS_TOP_LEVEL})

# --- 라이브러리 형태 · 기능 ------------------------------------------------------------
option(DATORYTA_BUILD_SHARED "Build Datoryta as a shared library" OFF)
set(BUILD_SHARED_LIBS ${DATORYTA_BUILD_SHARED})

option(DATORYTA_BUILD_TESTS "Build Datoryta tests" ${DATORYTA_IS_TOP_LEVEL})
option(DATORYTA_BUILD_EXAMPLES "Build Datoryta examples" ${DATORYTA_IS_TOP_LEVEL})
option(DATORYTA_BUILD_BENCHMARKS "Build Datoryta benchmarks" ${DATORYTA_IS_TOP_LEVEL})
option(DATORYTA_BUILD_CLI "Build the datoryta CLI (needs Serivexa::Json)" ${DATORYTA_IS_TOP_LEVEL})
option(DATORYTA_BUILD_C_API "C ABI (datoryta/c_api/datoryta.h)" ON)
option(DATORYTA_BUILD_FUZZERS "Build libFuzzer targets (Clang -fsanitize=fuzzer); fuzz_smoke always runs with tests" OFF)
option(DATORYTA_ENABLE_COMPRESSION "Value compression (Compressoryta LZ4 / Zstandard)" ON)
option(DATORYTA_ENABLE_ARCHIVE "Backup packages through Archivoryta (.tar.zst)" ON)
option(DATORYTA_INSTALL "Generate install rules" ON)
option(DATORYTA_WARNINGS_AS_ERRORS "Treat warnings as errors (Datoryta sources only)" OFF)
option(DATORYTA_ENABLE_SANITIZERS "ASan (+UBSan on GCC/Clang)" OFF)

set(DATORYTA_DEPENDENCY_MODE "PACKAGE" CACHE STRING "How to obtain dependency SDKs (PACKAGE | SYSTEM | SOURCE)")
set_property(CACHE DATORYTA_DEPENDENCY_MODE PROPERTY STRINGS PACKAGE SYSTEM SOURCE)
set(DATORYTA_SDK_ROOT "${PROJECT_SOURCE_DIR}/.." CACHE PATH "Folder holding the dependency SDK checkouts (SOURCE mode)")

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/DatorytaCompilerSettings.cmake)
include(cmake/DatorytaDependency.cmake)

# --- 의존 SDK ----------------------------------------------------------------
set(DATORYTA_LOCKFILE "${PROJECT_SOURCE_DIR}/datoryta.lock.json")
datoryta_sdk_dependency(NAME Axiontela MODE ${DATORYTA_DEPENDENCY_MODE} LOCKFILE "${DATORYTA_LOCKFILE}"
    SOURCE_DIR "${DATORYTA_SDK_ROOT}/Axiontela")
datoryta_sdk_dependency(NAME Compressoryta MODE ${DATORYTA_DEPENDENCY_MODE} LOCKFILE "${DATORYTA_LOCKFILE}"
    SOURCE_DIR "${DATORYTA_SDK_ROOT}/Compressoryta")
# Serivexa: CLI (JSON) 가 직접 쓰고, Archivoryta 패키지가 Package 기능으로 의존한다
if(DATORYTA_BUILD_CLI OR DATORYTA_ENABLE_ARCHIVE)
    datoryta_sdk_dependency(NAME Serivexa MODE ${DATORYTA_DEPENDENCY_MODE} LOCKFILE "${DATORYTA_LOCKFILE}"
        SOURCE_DIR "${DATORYTA_SDK_ROOT}/Serivexa")
endif()
if(DATORYTA_ENABLE_ARCHIVE)
    datoryta_sdk_dependency(NAME Archivoryta MODE ${DATORYTA_DEPENDENCY_MODE} LOCKFILE "${DATORYTA_LOCKFILE}"
        SOURCE_DIR "${DATORYTA_SDK_ROOT}/Archivoryta")
endif()

# --- 버전 헤더 ---------------------------------------------------------------
set(DATORYTA_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/generated/include")
if(NOT DEFINED DATORYTA_GIT_COMMIT)
    find_package(Git QUIET)
    set(DATORYTA_GIT_COMMIT "unknown")
    if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE DATORYTA_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT DATORYTA_GIT_COMMIT)
            set(DATORYTA_GIT_COMMIT "unknown")
        endif()
    endif()
endif()
set(DATORYTA_C_ABI_VERSION 1)
set(DATORYTA_FILE_FORMAT_VERSION 1)
foreach(feature COMPRESSION ARCHIVE)
    if(DATORYTA_ENABLE_${feature})
        set(DATORYTA_HAS_${feature}_VALUE 1)
    else()
        set(DATORYTA_HAS_${feature}_VALUE 0)
    endif()
endforeach()
configure_file(cmake/Version.hpp.in "${DATORYTA_GENERATED_INCLUDE_DIR}/datoryta/core/Version.hpp" @ONLY)

# --- 라이브러리 ---------------------------------------------------------------
add_library(Datoryta
    src/core/Error.cpp
    src/core/Version.cpp
    src/core/Checksum.cpp
    src/core/KeyEncoding.cpp
    src/storage/MemoryStorage.cpp
    src/storage/FileStorage.cpp
    src/page/PageFormat.cpp
    src/buffer/BufferPool.cpp
    src/record/ValueCodec.cpp
    src/btree/BTree.cpp
    src/wal/Wal.cpp
    src/engine/Engine.cpp
    src/engine/Recovery.cpp
    src/engine/Database.cpp
    src/engine/Transaction.cpp
    src/engine/SecondaryIndex.cpp
    src/engine/SchemaValidator.cpp
    src/engine/Collection.cpp
    src/engine/Cursor.cpp
    src/maintenance/Backup.cpp)
add_library(Datoryta::Datoryta ALIAS Datoryta)
if(WIN32)
    target_sources(Datoryta PRIVATE src/storage/windows/OsFileWindows.cpp)
else()
    target_sources(Datoryta PRIVATE src/storage/posix/OsFilePosix.cpp)
endif()
if(DATORYTA_ENABLE_ARCHIVE)
    target_sources(Datoryta PRIVATE src/maintenance/BackupPackage.cpp)
endif()
if(DATORYTA_BUILD_C_API)
    target_sources(Datoryta PRIVATE src/c_api/CApi.cpp)
endif()

set_target_properties(Datoryta PROPERTIES
    EXPORT_NAME Datoryta
    OUTPUT_NAME Datoryta
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(Datoryta PUBLIC DATORYTA_SHARED PRIVATE DATORYTA_BUILDING)
    if(MSVC)
        target_compile_options(Datoryta INTERFACE $<$<COMPILE_LANGUAGE:CXX>:/wd4251 /wd4275>)
    endif()
endif()
if(MSVC)
    set_target_properties(Datoryta PROPERTIES
        COMPILE_PDB_NAME Datoryta
        COMPILE_PDB_NAME_DEBUG Datorytad
        COMPILE_PDB_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/pdb/$<CONFIG>")
endif()
target_include_directories(Datoryta PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<BUILD_INTERFACE:${DATORYTA_GENERATED_INCLUDE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_include_directories(Datoryta PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(Datoryta PUBLIC cxx_std_23)
target_compile_options(Datoryta PUBLIC
    "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>"
    "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/utf-8>")
# 공개 헤더는 axiontela/base/Error.hpp 를 포함한다 (toAxiontelaError) — Base 는 PUBLIC.
# Compressoryta · Archivoryta 타입은 공개 헤더에 나오지 않는다 — PRIVATE.
target_link_libraries(Datoryta
    PUBLIC Axiontela::Base
    PRIVATE Axiontela::Text Axiontela::Utility Compressoryta::Compressoryta
            $<BUILD_INTERFACE:datoryta_warnings>)
if(DATORYTA_ENABLE_ARCHIVE)
    target_link_libraries(Datoryta PRIVATE Archivoryta::Archivoryta)
endif()
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(Datoryta PUBLIC Threads::Threads)
endif()

if(DATORYTA_BUILD_CLI)
    add_subdirectory(src/cli)
endif()
if(DATORYTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(DATORYTA_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(DATORYTA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
if(DATORYTA_INSTALL)
    include(cmake/DatorytaInstall.cmake)
endif()
