# 바이너리 SDK 패키지를 만든다 (Debug + Release 를 한 패키지에).
#
#   cmake -DPRESET=windows-msvc [-DOUTPUT_DIR=out/packages] -P tools/package.cmake
#
# 앞서 빌드되어 있어야 한다: cmake --build --preset <PRESET>-debug 와 -release (이 스크립트는 다시 빌드하지 않는다)
# 결과 (OUTPUT_DIR):
#   Datoryta-<ver>-<platform>[-shared]/      include · lib (cmake/Datoryta) · bin · licenses · examples · docs ·
#                                               README.md · CHANGELOG.md · ROADMAP.md · VERSION · manifest.json ·
#                                               checksums.sha256
#   Datoryta-<ver>-<platform>[-shared].zip   (Windows) / .tar.gz (그 밖) + .sha256
# 의존 SDK (Axiontela · Compressoryta · 선택: Archivoryta · Serivexa) 는 들어 있지 않다 — manifest.json 의 dependencies 와
# lib/cmake/Datoryta/datoryta.lock.json (버전 · SHA-256) 이 정확한 패키지를 가리킨다.
cmake_minimum_required(VERSION 3.28)

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT PRESET)
    message(FATAL_ERROR "usage: cmake -DPRESET=<configure preset> -P tools/package.cmake")
endif()
if(NOT OUTPUT_DIR)
    set(OUTPUT_DIR "${ROOT}/out/packages")
endif()
get_filename_component(OUTPUT_DIR "${OUTPUT_DIR}" ABSOLUTE BASE_DIR "${ROOT}")
if(NOT BUILD_DIR)
    set(BUILD_DIR "${ROOT}/build/${PRESET}")
endif()
set(info_file "${BUILD_DIR}/CMakeFiles/datoryta-package-info.txt")
if(NOT EXISTS "${info_file}")
    message(FATAL_ERROR "not configured with DATORYTA_INSTALL=ON: ${BUILD_DIR} (run cmake --preset ${PRESET})")
endif()
file(STRINGS "${info_file}" info_lines)
foreach(line IN LISTS info_lines)
    if(line MATCHES "^([A-Z0-9_]+)=(.*)$")
        set(INFO_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endif()
endforeach()
if(NOT INFO_DEPENDENCY_MODE MATCHES "^(PACKAGE|SYSTEM)$")
    message(FATAL_ERROR "release packages must be built with DATORYTA_DEPENDENCY_MODE=PACKAGE or SYSTEM, "
                        "got ${INFO_DEPENDENCY_MODE}")
endif()
if(NOT CONFIGS)
    set(CONFIGS Debug Release)
endif()

set(name "Datoryta-${INFO_VERSION}-${INFO_PLATFORM}")
if(INFO_LIBRARY_TYPE STREQUAL "shared")
    string(APPEND name "-shared")
endif()
set(stage "${OUTPUT_DIR}/${name}")
file(REMOVE_RECURSE "${stage}")

# Debug 먼저, Release 나중 (bin/datoryta 는 Release 가 남는다)
foreach(config IN LISTS CONFIGS)
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config ${config} --prefix "${stage}"
        RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "install (${config}) failed - build it first: cmake --build --preset ${PRESET}-<config>")
    endif()
endforeach()

# 필수 배치 확인
foreach(required IN ITEMS include/datoryta/Datoryta.hpp include/datoryta/core/Version.hpp lib/cmake/Datoryta/DatorytaConfig.cmake
        lib/cmake/Datoryta/datoryta.lock.json licenses/LICENSE licenses/THIRD_PARTY_NOTICES.md
        examples/CMakeLists.txt docs/Architecture.md README.md)
    if(NOT EXISTS "${stage}/${required}")
        message(FATAL_ERROR "package is missing ${required}")
    endif()
endforeach()

# 개발 환경의 절대 경로가 남지 않았는가
file(GLOB_RECURSE text_files "${stage}/*.cmake" "${stage}/*.hpp" "${stage}/*.h" "${stage}/*.md" "${stage}/*.txt"
    "${stage}/*.json")
foreach(root_dir IN ITEMS "${ROOT}" "${BUILD_DIR}")
    set(root_path "${root_dir}/")
    string(REPLACE "/" "\\" root_native "${root_path}")
    foreach(f IN LISTS text_files)
        file(READ "${f}" content)
        string(FIND "${content}" "${root_path}" p1)
        string(FIND "${content}" "${root_native}" p2)
        if(NOT p1 EQUAL -1 OR NOT p2 EQUAL -1)
            message(FATAL_ERROR "absolute development path '${root_path}' found in ${f}")
        endif()
    endforeach()
endforeach()

# 구현 소스 · 내부 헤더가 섞이지 않았는가 (examples/ 의 예제 소스는 제외)
file(GLOB_RECURSE leaked RELATIVE "${stage}" "${stage}/*.c" "${stage}/*.cpp" "${stage}/*Internal.hpp")
list(FILTER leaked EXCLUDE REGEX "^examples/")
if(leaked)
    message(FATAL_ERROR "package contains implementation sources: ${leaked}")
endif()

file(GLOB_RECURSE all_files RELATIVE "${stage}" "${stage}/*")
list(SORT all_files)
set(checksums "")
set(libs_json "")
foreach(f IN LISTS all_files)
    file(SHA256 "${stage}/${f}" h)
    string(APPEND checksums "${h}  ${f}\n")
    if(f MATCHES "^(lib|bin)/[^/]+\\.(lib|a|dll|so[.0-9]*|dylib|exe)$" OR f MATCHES "^bin/datoryta$")
        if(libs_json)
            string(APPEND libs_json ",\n    ")
        endif()
        string(APPEND libs_json "{\"file\": \"${f}\", \"sha256\": \"${h}\"}")
    endif()
endforeach()

set(configs_json "")
foreach(c IN LISTS CONFIGS)
    if(configs_json)
        string(APPEND configs_json ", ")
    endif()
    string(APPEND configs_json "\"${c}\"")
endforeach()
if(INFO_C_API)
    set(c_api_json "{\"header\": \"include/datoryta/c_api/datoryta.h\", \"prefix\": \"daty_\", \"version\": ${INFO_C_ABI_VERSION}}")
else()
    set(c_api_json "null")
endif()
set(deps_json "{\"name\": \"Axiontela\", \"version\": \"${INFO_AXIONTELA_VERSION}\", \"components\": [\"Base\", \"Text\", \"Utility\"]},
    {\"name\": \"Compressoryta\", \"version\": \"${INFO_COMPRESSORYTA_VERSION}\"}")
if(INFO_ARCHIVE)
    # Archivoryta 의 패키지 설정이 Serivexa 를 찾는다 (전이 의존)
    string(APPEND deps_json ",
    {\"name\": \"Archivoryta\", \"version\": \"${INFO_ARCHIVORYTA_VERSION}\"},
    {\"name\": \"Serivexa\", \"version\": \"${INFO_SERIVEXA_VERSION}\", \"components\": [\"Json\"]}")
endif()
foreach(flag IN ITEMS COMPRESSION ARCHIVE CLI)
    if(INFO_${flag})
        set(JSON_${flag} true)
    else()
        set(JSON_${flag} false)
    endif()
endforeach()
string(TIMESTAMP now "%Y-%m-%dT%H:%M:%SZ" UTC)
file(WRITE "${stage}/manifest.json" "{
  \"format\": 1,
  \"name\": \"Datoryta\",
  \"version\": \"${INFO_VERSION}\",
  \"gitCommit\": \"${INFO_GIT_COMMIT}\",
  \"createdUtc\": \"${now}\",
  \"platform\": \"${INFO_PLATFORM}\",
  \"compiler\": {\"id\": \"${INFO_COMPILER_ID}\", \"version\": \"${INFO_COMPILER_VERSION}\"},
  \"cxxStandard\": 23,
  \"abi\": {\"namespace\": \"datoryta::abi_v0_1\", \"compatibility\": \"same MAJOR.MINOR (0.x)\"},
  \"configurations\": [${configs_json}],
  \"debugPostfix\": \"d\",
  \"libraryType\": \"${INFO_LIBRARY_TYPE}\",
  \"target\": \"Datoryta::Datoryta\",
  \"features\": {\"compression\": ${JSON_COMPRESSION}, \"backupPackage\": ${JSON_ARCHIVE}, \"cli\": ${JSON_CLI}},
  \"fileFormatVersion\": ${INFO_FILE_FORMAT_VERSION},
  \"cApi\": ${c_api_json},
  \"dependencies\": [
    ${deps_json}
  ],
  \"dependencyLock\": \"lib/cmake/Datoryta/datoryta.lock.json\",
  \"files\": [
    ${libs_json}
  ],
  \"checksums\": \"checksums.sha256\"
}
")
file(READ "${stage}/manifest.json" manifest)
string(JSON _check ERROR_VARIABLE json_error GET "${manifest}" name)
if(json_error)
    message(FATAL_ERROR "manifest.json is not valid JSON: ${json_error}")
endif()
file(SHA256 "${stage}/manifest.json" mh)
string(APPEND checksums "${mh}  manifest.json\n")
file(WRITE "${stage}/checksums.sha256" "${checksums}")

if(INFO_PLATFORM MATCHES "^windows")
    set(archive "${OUTPUT_DIR}/${name}.zip")
    set(tarfmt --format=zip)
else()
    set(archive "${OUTPUT_DIR}/${name}.tar.gz")
    set(tarfmt --format=gnutar)
endif()
file(REMOVE "${archive}" "${archive}.sha256")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${archive}" ${tarfmt} "${name}"
    WORKING_DIRECTORY "${OUTPUT_DIR}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "archiving ${name} failed")
endif()
if(NOT INFO_PLATFORM MATCHES "^windows")
    # cmake -E tar 는 확장자로 압축을 고르지 않는다 — gzip 은 z 플래그로
    file(REMOVE "${archive}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${archive}" "${name}" WORKING_DIRECTORY "${OUTPUT_DIR}"
        RESULT_VARIABLE rc)
endif()
file(SHA256 "${archive}" ah)
get_filename_component(archive_name "${archive}" NAME)
file(WRITE "${archive}.sha256" "${ah}  ${archive_name}\n")
list(LENGTH all_files n)
message(STATUS "package: ${archive} (${n} files, sha256 ${ah})")
