#pragma once
// 공개 심볼 내보내기 매크로.
//
// 정적 라이브러리: 비어 있다. 공유 라이브러리 (DATORYTA_SHARED, CMake 타깃이 자동으로 정의):
//   Windows — 라이브러리 빌드 중 dllexport, 소비자 dllimport
//   그 밖   — visibility("default") (라이브러리는 -fvisibility=hidden 으로 빌드된다)

#include <datoryta/core/Version.hpp>

#if defined(DATORYTA_SHARED)
#  if defined(_WIN32)
#    if defined(DATORYTA_BUILDING)
#      define DATORYTA_API __declspec(dllexport)
#    else
#      define DATORYTA_API __declspec(dllimport)
#    endif
#  else
#    define DATORYTA_API __attribute__((visibility("default")))
#  endif
#else
#  define DATORYTA_API
#endif
