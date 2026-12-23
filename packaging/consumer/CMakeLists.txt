# 외부 소비자 프로젝트 — Datoryta 소스 없이 설치된 바이너리 패키지만으로 빌드 · 실행한다.
#   cmake -S packaging/consumer -B <build> -DCMAKE_PREFIX_PATH="<Datoryta 패키지>;<Axiontela>;<Compressoryta>;..."
# (tools/test_consumer.cmake 가 자동으로 한다)
cmake_minimum_required(VERSION 3.28)
project(DatorytaConsumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8> /W4 /WX)
endif()

find_package(Datoryta 0.1 CONFIG REQUIRED)
message(STATUS "Datoryta ${Datoryta_VERSION} (shared=${Datoryta_SHARED}, C API=${Datoryta_HAS_C_API}, "
               "compression=${Datoryta_HAS_COMPRESSION}, archive=${Datoryta_HAS_ARCHIVE})")

enable_testing()
add_executable(consumer_cpp consumer.cpp)
target_link_libraries(consumer_cpp PRIVATE Datoryta::Datoryta)
add_test(NAME consumer_cpp COMMAND consumer_cpp "${CMAKE_CURRENT_BINARY_DIR}/work-cpp")

if(Datoryta_HAS_C_API)
    add_executable(consumer_c consumer.c)
    set_target_properties(consumer_c PROPERTIES C_STANDARD 11 LINKER_LANGUAGE CXX)
    target_link_libraries(consumer_c PRIVATE Datoryta::Datoryta)
    if(MSVC)
        target_compile_definitions(consumer_c PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME consumer_c COMMAND consumer_c "${CMAKE_CURRENT_BINARY_DIR}/work-c")
endif()

if(WIN32 AND Datoryta_SHARED)
    get_target_property(_dll Datoryta::Datoryta IMPORTED_LOCATION_RELEASE)
    get_filename_component(_bin "${_dll}" DIRECTORY)
    set_tests_properties(consumer_cpp PROPERTIES ENVIRONMENT "PATH=${_bin}\;$ENV{PATH}")
    if(TARGET consumer_c)
        set_tests_properties(consumer_c PROPERTIES ENVIRONMENT "PATH=${_bin}\;$ENV{PATH}")
    endif()
endif()
