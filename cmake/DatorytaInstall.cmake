# 설치 규칙 · CMake 패키지 설정 (find_package(Datoryta CONFIG)).
#
# 배치 (docs/Installation.md):
#   include/datoryta/...             공개 헤더 (+ 생성된 core/Version.hpp)
#   lib/  (Windows 공유: bin/*.dll)  Datoryta / Datorytad
#   lib/cmake/Datoryta/              DatorytaConfig*.cmake · Targets · datoryta.lock.json
#   bin/datoryta(.exe)               CLI
#   licenses/ · examples/ · docs/    LICENSE · THIRD_PARTY_NOTICES · 예제 소스 · 문서
#   README.md · CHANGELOG.md · ROADMAP.md · VERSION

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(DATORYTA_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Datoryta")

install(TARGETS Datoryta EXPORT DatorytaTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT sdk
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT sdk
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT sdk
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/datoryta" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT sdk
    PATTERN "c_api" EXCLUDE)
if(DATORYTA_BUILD_C_API)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/datoryta/c_api" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/datoryta
        COMPONENT sdk)
endif()
install(FILES "${DATORYTA_GENERATED_INCLUDE_DIR}/datoryta/core/Version.hpp"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/datoryta/core COMPONENT sdk)

if(MSVC)
    if(BUILD_SHARED_LIBS)
        install(FILES "$<TARGET_PDB_FILE:Datoryta>" DESTINATION ${CMAKE_INSTALL_BINDIR} OPTIONAL COMPONENT sdk)
    else()
        install(DIRECTORY "${PROJECT_BINARY_DIR}/pdb/" DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT sdk
            FILES_MATCHING PATTERN "Datoryta*.pdb")
    endif()
endif()

install(EXPORT DatorytaTargets NAMESPACE Datoryta:: DESTINATION "${DATORYTA_CMAKE_INSTALL_DIR}" COMPONENT sdk)

set(DATORYTA_CONFIG_SHARED ${BUILD_SHARED_LIBS})
set(DATORYTA_CONFIG_COMPRESSION ${DATORYTA_ENABLE_COMPRESSION})
set(DATORYTA_CONFIG_ARCHIVE ${DATORYTA_ENABLE_ARCHIVE})
set(DATORYTA_CONFIG_C_API ${DATORYTA_BUILD_C_API})
set(DATORYTA_CONFIG_AXIONTELA_VERSION "${Axiontela_VERSION}")
set(DATORYTA_CONFIG_COMPRESSORYTA_VERSION "${Compressoryta_VERSION}")
set(DATORYTA_CONFIG_ARCHIVORYTA_VERSION "${Archivoryta_VERSION}")
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/DatorytaConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/DatorytaConfig.cmake"
    INSTALL_DESTINATION "${DATORYTA_CMAKE_INSTALL_DIR}")
# 0.x: MINOR 가 바뀌면 호환되지 않는다
write_basic_package_version_file("${PROJECT_BINARY_DIR}/DatorytaConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/DatorytaConfig.cmake" "${PROJECT_BINARY_DIR}/DatorytaConfigVersion.cmake"
    DESTINATION "${DATORYTA_CMAKE_INSTALL_DIR}" COMPONENT sdk)

# ---- 바이너리 패키지 (tools/package.cmake) 에 들어가는 것 ----
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION licenses COMPONENT package OPTIONAL)
# 의존 SDK 는 정적 링크되어 CLI · 공유 라이브러리 바이너리에 들어간다 — 그 고지 (LZ4 · Zstandard · zlib · xxHash 포함) 를 함께 담는다
foreach(_daty_dep IN ITEMS Axiontela Compressoryta Archivoryta Serivexa)
    if(DATORYTA_DEP_${_daty_dep}_ROOT AND EXISTS "${DATORYTA_DEP_${_daty_dep}_ROOT}/licenses")
        install(DIRECTORY "${DATORYTA_DEP_${_daty_dep}_ROOT}/licenses/" DESTINATION licenses/${_daty_dep} COMPONENT package)
    elseif(DATORYTA_DEP_${_daty_dep}_ROOT)
        install(FILES "${DATORYTA_DEP_${_daty_dep}_ROOT}/LICENSE" "${DATORYTA_DEP_${_daty_dep}_ROOT}/THIRD_PARTY_NOTICES.md"
            DESTINATION licenses/${_daty_dep} COMPONENT package OPTIONAL)
    endif()
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/datoryta.lock.json" DESTINATION "${DATORYTA_CMAKE_INSTALL_DIR}" COMPONENT sdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/" DESTINATION examples COMPONENT package OPTIONAL)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/docs/" DESTINATION docs COMPONENT package OPTIONAL)
install(FILES "${PROJECT_SOURCE_DIR}/README.md" "${PROJECT_SOURCE_DIR}/CHANGELOG.md" "${PROJECT_SOURCE_DIR}/ROADMAP.md"
    "${PROJECT_SOURCE_DIR}/VERSION" DESTINATION . COMPONENT package OPTIONAL)

datoryta_platform_id(_daty_pkg_platform)
if(BUILD_SHARED_LIBS)
    set(_daty_pkg_type shared)
else()
    set(_daty_pkg_type static)
endif()
file(WRITE "${PROJECT_BINARY_DIR}/CMakeFiles/datoryta-package-info.txt"
"VERSION=${PROJECT_VERSION}
PLATFORM=${_daty_pkg_platform}
LIBRARY_TYPE=${_daty_pkg_type}
COMPILER_ID=${CMAKE_CXX_COMPILER_ID}
COMPILER_VERSION=${CMAKE_CXX_COMPILER_VERSION}
GIT_COMMIT=${DATORYTA_GIT_COMMIT}
C_API=${DATORYTA_BUILD_C_API}
COMPRESSION=${DATORYTA_ENABLE_COMPRESSION}
ARCHIVE=${DATORYTA_ENABLE_ARCHIVE}
CLI=${DATORYTA_BUILD_CLI}
AXIONTELA_VERSION=${Axiontela_VERSION}
COMPRESSORYTA_VERSION=${Compressoryta_VERSION}
SERIVEXA_VERSION=${Serivexa_VERSION}
ARCHIVORYTA_VERSION=${Archivoryta_VERSION}
DEPENDENCY_MODE=${DATORYTA_DEPENDENCY_MODE}
FILE_FORMAT_VERSION=${DATORYTA_FILE_FORMAT_VERSION}
C_ABI_VERSION=${DATORYTA_C_ABI_VERSION}
")
