# 컴파일러 설정 — 다른 자체 SDK (Axiontela · Compressoryta) 와 같은 기준 (C++23 · 경고 · /MD 런타임 · 새니타이저).
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 23)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT CMAKE_C_STANDARD)
    set(CMAKE_C_STANDARD 11) # C ABI 시험 · 예제
endif()
set(CMAKE_DEBUG_POSTFIX d)

# 의존 SDK 패키지와 같은 MSVC 런타임 (/MD) — 섞으면 링크가 깨진다
option(DATORYTA_MSVC_STATIC_RUNTIME "Use the static MSVC runtime (/MT) — dependency packages must match" OFF)
if(DATORYTA_MSVC_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    # 시험 · 예제 · CLI 실행 파일 (와 공유 빌드의 DLL) 을 한 폴더에 모은다
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
endif()

add_library(datoryta_warnings INTERFACE)
if(MSVC)
    target_compile_options(datoryta_warnings INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor>
        $<$<COMPILE_LANGUAGE:C>:/W4>
        # C4251/C4275: DLL 로 내보내는 클래스의 STL 멤버 · 기반 — C++ API 는 같은 툴셋 · CRT 를 전제로 한다
        # (docs/C_API.md: 언어 · 컴파일러 경계를 넘는 안정 ABI 는 C ABI)
        $<$<COMPILE_LANGUAGE:CXX>:/wd4251 /wd4275>)
    if(DATORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(datoryta_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(datoryta_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow
        $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual>
        -Wno-missing-field-initializers)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-Wmissing-designated-field-initializers DATY_HAS_WMISSING_DESIGNATED)
    if(DATY_HAS_WMISSING_DESIGNATED)
        target_compile_options(datoryta_warnings INTERFACE
            $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-designated-field-initializers>)
    endif()
    if(DATORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(datoryta_warnings INTERFACE -Werror)
    endif()
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()

if(DATORYTA_ENABLE_SANITIZERS)
    if(MSVC)
        add_compile_options(/fsanitize=address)
        # 의존 SDK 패키지는 ASan 없이 빌드됐다 — STL 컨테이너 주석 (annotation) 불일치를 끈다
        add_compile_definitions(_DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION)
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

option(DATORYTA_ENABLE_TSAN "ThreadSanitizer (GCC/Clang only)" OFF)
if(DATORYTA_ENABLE_TSAN)
    if(MSVC)
        message(FATAL_ERROR "DATORYTA_ENABLE_TSAN: MSVC has no ThreadSanitizer")
    endif()
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()
