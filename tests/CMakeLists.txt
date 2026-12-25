# Datoryta 테스트 (ctest). docs/Build.md
#   datoryta_tests   doctest — unit (정적 빌드) · integration · property · fault · crash · fuzz smoke
#   crash_worker     crash 시험이 실행하는 자식 프로세스
#   c_api_test       순수 C11 — C ABI
#   cli_test         CLI 명령 · 종료 코드 · JSON (cmake -P 스크립트)

add_library(datoryta_doctest INTERFACE)
target_include_directories(datoryta_doctest SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

add_executable(crash_worker crash/crash_worker.cpp)
target_include_directories(crash_worker PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(crash_worker PRIVATE Datoryta::Datoryta datoryta_warnings)
if(MSVC)
    target_compile_definitions(crash_worker PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

set(_test_sources
    test_main.cpp
    integration/test_database.cpp
    integration/test_backup.cpp
    integration/test_v0_2.cpp
    property/test_property.cpp
    fault/test_fault.cpp
    crash/test_crash.cpp
    fuzz/test_fuzz_smoke.cpp)
if(NOT BUILD_SHARED_LIBS)
    # 내부 구성 요소 — 내부 심볼은 정적 라이브러리에서만 보인다
    list(APPEND _test_sources unit/test_internal.cpp)
endif()

add_executable(datoryta_tests ${_test_sources})
target_include_directories(datoryta_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(datoryta_tests PRIVATE Datoryta::Datoryta datoryta_doctest datoryta_warnings)
if(DATORYTA_ENABLE_ARCHIVE)
    target_link_libraries(datoryta_tests PRIVATE Archivoryta::Archivoryta) # 잘못된 백업 패키지 만들기
    target_compile_definitions(datoryta_tests PRIVATE DATORYTA_TEST_ARCHIVE)
endif()
if(NOT BUILD_SHARED_LIBS)
    target_link_libraries(datoryta_tests PRIVATE Compressoryta::Compressoryta)
endif()
target_compile_definitions(datoryta_tests PRIVATE DATORYTA_CRASH_WORKER="$<TARGET_FILE:crash_worker>")
add_dependencies(datoryta_tests crash_worker)
if(MSVC)
    target_compile_options(datoryta_tests PRIVATE /bigobj)
    target_compile_definitions(datoryta_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME datoryta_tests COMMAND datoryta_tests --no-intro --duration=false)
set_tests_properties(datoryta_tests PROPERTIES TIMEOUT 1800)

# --- C ABI (C11) ---------------------------------------------------------------------
if(DATORYTA_BUILD_C_API)
    add_executable(c_api_test c_api/test_c_api.c)
    set_target_properties(c_api_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
        LINKER_LANGUAGE CXX)
    target_link_libraries(c_api_test PRIVATE Datoryta::Datoryta)
    if(MSVC)
        target_compile_options(c_api_test PRIVATE /W4 /WX)
        target_compile_definitions(c_api_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(c_api_test PRIVATE -Wall -Wextra -Werror -pedantic)
    endif()
    set(_c_api_work "${CMAKE_CURRENT_BINARY_DIR}/c_api_work")
    add_test(NAME c_api_prepare COMMAND "${CMAKE_COMMAND}" -DDIR=${_c_api_work} -P "${CMAKE_CURRENT_SOURCE_DIR}/prepare_dir.cmake")
    add_test(NAME c_api COMMAND c_api_test "${_c_api_work}")
    set_tests_properties(c_api_prepare PROPERTIES FIXTURES_SETUP c_api_dir)
    set_tests_properties(c_api PROPERTIES FIXTURES_REQUIRED c_api_dir)
endif()

# --- CLI ------------------------------------------------------------------------------
if(DATORYTA_BUILD_CLI)
    add_test(NAME cli_test COMMAND "${CMAKE_COMMAND}" -DCLI=$<TARGET_FILE:datoryta_cli>
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_work -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/cli_test.cmake")
    set_tests_properties(cli_test PROPERTIES TIMEOUT 300)
endif()

# --- libFuzzer (Clang) ----------------------------------------------------------------
if(DATORYTA_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "DATORYTA_BUILD_FUZZERS needs Clang (-fsanitize=fuzzer)")
    endif()
    add_executable(fuzz_open fuzz/fuzz_open.cpp)
    target_link_libraries(fuzz_open PRIVATE Datoryta::Datoryta)
    target_compile_options(fuzz_open PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_open PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

# --- fuzz_open 재실행 드라이버 (모든 컴파일러): 같은 입력 함수를 libFuzzer 없이 — 말뭉치 · 충돌 재현 ----------------
add_executable(fuzz_open_replay fuzz/fuzz_open.cpp fuzz/replay_main.cpp)
target_link_libraries(fuzz_open_replay PRIVATE Datoryta::Datoryta datoryta_warnings)
add_test(NAME fuzz_open_replay COMMAND fuzz_open_replay)
