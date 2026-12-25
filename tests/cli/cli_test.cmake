# CLI 시험: cmake -DCLI=<datoryta> -DWORK=<dir> -P cli_test.cmake
# 명령 · 종료 코드 · JSON 출력 · 덮어쓰기 거부 · 읽기 전용 정책

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(DB "${WORK}/game.daty")
set(FAILURES 0)

function(run expected_code)
    execute_process(COMMAND "${CLI}" ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(LAST_OUT "${out}" PARENT_SCOPE)
    set(LAST_ERR "${err}" PARENT_SCOPE)
    if(NOT rc STREQUAL "${expected_code}")
        message(SEND_ERROR "datoryta ${ARGN}: exit ${rc}, expected ${expected_code}\nstdout: ${out}\nstderr: ${err}")
        math(EXPR f "${FAILURES} + 1")
        set(FAILURES ${f} PARENT_SCOPE)
    endif()
endfunction()

function(expect_contains text needle)
    string(FIND "${text}" "${needle}" pos)
    if(pos EQUAL -1)
        message(SEND_ERROR "expected output to contain '${needle}', got:\n${text}")
    endif()
endfunction()

run(0 version)
expect_contains("${LAST_OUT}" "datoryta 0.2.0")
run(2)
run(2 frobnicate)
run(2 put "${DB}")

run(0 create "${DB}")
run(1 create "${DB}")                      # 이미 있다
run(0 put "${DB}" players player_1 "Player1")
run(0 put "${DB}" players player_2 "Player2")
run(1 put "${DB}" players player_1 "X" --insert)
run(1 put "${DB}" players nobody "X" --update)
run(0 get "${DB}" players player_1)
if(NOT LAST_OUT STREQUAL "Player1")
    message(SEND_ERROR "get printed '${LAST_OUT}'")
endif()
run(4 get "${DB}" players missing)
run(0 get "${DB}" players player_1 --json)
expect_contains("${LAST_OUT}" "\"value\":\"Player1\"")
run(0 get "${DB}" players player_1 --hex)
expect_contains("${LAST_OUT}" "506c6179657231")

# 바이너리 키 · 값
run(0 put "${DB}" bin 00ff10 deadbeef00 --hex-key --hex-value)
run(0 get "${DB}" bin 00ff10 --hex-key --hex)
expect_contains("${LAST_OUT}" "deadbeef00")
run(0 scan "${DB}" bin --json)
expect_contains("${LAST_OUT}" "keyBase64")

# 파일 입력 · 출력
file(WRITE "${WORK}/blob.bin" "file-content-123")
run(0 put "${DB}" files blob --value-file "${WORK}/blob.bin")
run(0 get "${DB}" files blob -o "${WORK}/out.bin")
file(READ "${WORK}/out.bin" got)
if(NOT got STREQUAL "file-content-123")
    message(SEND_ERROR "get -o wrote '${got}'")
endif()
run(1 get "${DB}" files blob -o "${WORK}/out.bin")          # 덮어쓰기 거부
run(0 get "${DB}" files blob -o "${WORK}/out.bin" --force)
run(1 put "${DB}" files big --value-file "${WORK}/blob.bin" --max-value-size 4)

run(0 scan "${DB}" players)
expect_contains("${LAST_OUT}" "player_1\tPlayer1")
run(0 scan "${DB}" players --prefix player_ --reverse --limit 1 --keys-only)
if(NOT LAST_OUT STREQUAL "player_2\n")
    message(SEND_ERROR "scan --reverse --limit printed '${LAST_OUT}'")
endif()
run(0 collections "${DB}" --json)
expect_contains("${LAST_OUT}" "\"players\"")
run(0 info "${DB}" --json)
expect_contains("${LAST_OUT}" "\"pageSize\": 4096")
run(0 stats "${DB}")
run(0 verify "${DB}")
expect_contains("${LAST_OUT}" "ok:")
run(0 checkpoint "${DB}")
run(0 erase "${DB}" players player_2)
run(4 erase "${DB}" players player_2)
run(1 put "${DB}" players a b --read-only)

# 백업 · 복원
run(0 backup "${DB}" "${WORK}/backup.daty")
run(1 backup "${DB}" "${WORK}/backup.daty")
run(0 verify "${WORK}/backup.daty" --json)
expect_contains("${LAST_OUT}" "\"ok\": true")
run(1 restore "${WORK}/backup.daty" "${DB}")                 # 대상이 있다
run(0 restore "${WORK}/backup.daty" "${WORK}/restored.daty")
run(0 get "${WORK}/restored.daty" players player_1)

# 내보내기 · 가져오기
run(0 export "${DB}" "${WORK}/dump.jsonl")
run(1 export "${DB}" "${WORK}/dump.jsonl")
run(1 import "${WORK}/imported.daty" "${WORK}/dump.jsonl")   # 대상 없음 — import 는 기존 데이터베이스만
run(0 create "${WORK}/imported.daty")
run(0 import "${WORK}/imported.daty" "${WORK}/dump.jsonl" --batch 2)
run(0 get "${WORK}/imported.daty" bin 00ff10 --hex-key --hex)
expect_contains("${LAST_OUT}" "deadbeef00")
file(WRITE "${WORK}/bad.jsonl" "{\"format\":\"something-else\",\"version\":1}\n")
run(1 import "${WORK}/imported.daty" "${WORK}/bad.jsonl")

# 데이터베이스가 아닌 파일
file(WRITE "${WORK}/garbage.daty" "not a database at all, definitely not")
run(1 info "${WORK}/garbage.daty")

if(FAILURES GREATER 0)
    message(FATAL_ERROR "${FAILURES} CLI check(s) failed")
endif()
message(STATUS "cli_test: all checks passed")
