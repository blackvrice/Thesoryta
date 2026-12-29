# 설치 · export. 빌드 트리와 설치 트리가 같은 타깃 이름 (Thesoryta::<Module>, Thesoryta::Core) 을 쓴다.

set(THESORYTA_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Thesoryta")

get_property(_thesoryta_targets GLOBAL PROPERTY THESORYTA_BUILT_TARGETS)
install(TARGETS ${_thesoryta_targets} ThesorytaAsset
    EXPORT ThesorytaTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Development
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")

foreach(_module IN LISTS THESORYTA_ENABLED_MODULES)
    thesoryta_module_dir(${_module} _dir)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/thesoryta/${_dir}"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/thesoryta" COMPONENT Development
        FILES_MATCHING PATTERN "*.hpp")
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/include/thesoryta/asset.hpp" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/thesoryta" COMPONENT Development)
if(EXISTS "${PROJECT_SOURCE_DIR}/include/thesoryta/adapters")
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/thesoryta/adapters"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/thesoryta" COMPONENT Development
        FILES_MATCHING PATTERN "*.hpp")
endif()
install(FILES "${THESORYTA_GENERATED_INCLUDE_DIR}/thesoryta/core/Version.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/thesoryta/core" COMPONENT Development)

if(MSVC)
    install(DIRECTORY "${PROJECT_BINARY_DIR}/pdb/$<CONFIG>/"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Symbols
        FILES_MATCHING PATTERN "*.pdb")
endif()

install(EXPORT ThesorytaTargets
    NAMESPACE Thesoryta::
    DESTINATION "${THESORYTA_CMAKE_INSTALL_DIR}"
    COMPONENT Development)

set(THESORYTA_INSTALLED_MODULES ${THESORYTA_ENABLED_MODULES})
list(JOIN THESORYTA_AXIONTELA_COMPONENTS " " THESORYTA_AXIONTELA_COMPONENTS_STR)
configure_package_config_file(cmake/ThesorytaConfig.cmake.in
    "${PROJECT_BINARY_DIR}/ThesorytaConfig.cmake"
    INSTALL_DESTINATION "${THESORYTA_CMAKE_INSTALL_DIR}")
# 0.x: MINOR 가 같아야 호환
write_basic_package_version_file("${PROJECT_BINARY_DIR}/ThesorytaConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
    "${PROJECT_BINARY_DIR}/ThesorytaConfig.cmake"
    "${PROJECT_BINARY_DIR}/ThesorytaConfigVersion.cmake"
    DESTINATION "${THESORYTA_CMAKE_INSTALL_DIR}"
    COMPONENT Development)

install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION "." COMPONENT Development)
install(FILES README.md docs/API.md docs/PACKAGE-FORMAT.md docs/ASSET-FORMAT.md DESTINATION "docs" COMPONENT Development)
# 소비자가 PACKAGE 모드로 Thesoryta (+ Axiontela) 를 받는 도구
install(FILES packaging/consumer/ThesorytaDependency.cmake cmake/AxiontelaDependency.cmake axiontela.lock.json
    DESTINATION "${THESORYTA_CMAKE_INSTALL_DIR}/consumer" COMPONENT Development)

include(cmake/ThesorytaPlatformId.cmake)
thesoryta_platform_id(_thesoryta_platform)
string(REGEX MATCH "^[a-z]+" _thesoryta_os "${_thesoryta_platform}")
string(REGEX REPLACE "^[a-z]+-([a-z0-9_]+)-.*$" "\\1" _thesoryta_arch "${_thesoryta_platform}")
if(MSVC)
    set(_thesoryta_is_msvc 1)
else()
    set(_thesoryta_is_msvc "")
endif()
file(WRITE "${PROJECT_BINARY_DIR}/CMakeFiles/thesoryta-package-info.txt"
"VERSION=${PROJECT_VERSION}
PLATFORM=${_thesoryta_platform}
OS=${_thesoryta_os}
ARCH=${_thesoryta_arch}
COMPILER_ID=${CMAKE_CXX_COMPILER_ID}
COMPILER_VERSION=${CMAKE_CXX_COMPILER_VERSION}
ABI_TAG=${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
GIT_COMMIT=${THESORYTA_GIT_COMMIT}
MODULES=${THESORYTA_ENABLED_MODULES}
MSVC=${_thesoryta_is_msvc}
AXIONTELA_VERSION=${THESORYTA_AXIONTELA_VERSION}
AXIONTELA_MODE=${THESORYTA_AXIONTELA_MODE}
AXIONTELA_COMPONENTS=${THESORYTA_AXIONTELA_COMPONENTS}
")
