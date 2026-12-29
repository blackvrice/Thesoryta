cmake_minimum_required(VERSION 3.28)
project(Thesoryta VERSION 0.3.0 DESCRIPTION "Cross-platform C++23 asset & resource management SDK" LANGUAGES CXX)

# Thesoryta — 독립 C++23 에셋 · 리소스 관리 SDK (Axiontela 기반). docs/ARCHITECTURE.md
# 모듈 그래프: cmake/ThesorytaModuleGraph.cmake (단일 진실원)

set(THESORYTA_IS_TOP_LEVEL ${PROJECT_IS_TOP_LEVEL})

option(THESORYTA_BUILD_TESTS "Build Thesoryta tests" ${THESORYTA_IS_TOP_LEVEL})
option(THESORYTA_BUILD_EXAMPLES "Build Thesoryta examples" ${THESORYTA_IS_TOP_LEVEL})
option(THESORYTA_BUILD_TOOLS "Build the thesoryta CLI" ${THESORYTA_IS_TOP_LEVEL})
option(THESORYTA_BUILD_BENCHMARKS "Build Thesoryta benchmarks" OFF)
option(THESORYTA_BUILD_SERIVEXA_ADAPTER "Build optional Thesoryta::SerivexaAdapter (requires Serivexa 0.2.0)" OFF)
option(THESORYTA_INSTALL "Generate Thesoryta install rules" ON)
option(THESORYTA_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
option(THESORYTA_ENABLE_SANITIZERS "Build with ASan + UBSan (GCC/Clang) or ASan (MSVC)" OFF)
option(THESORYTA_ENABLE_TSAN "Build with ThreadSanitizer (GCC/Clang only)" OFF)

if(BUILD_SHARED_LIBS)
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
    endif()
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/ThesorytaModuleGraph.cmake)
include(cmake/ThesorytaCompilerSettings.cmake)
include(cmake/ThesorytaModules.cmake)

# --- Axiontela ---------------------------------------------------------------
# PACKAGE (기본): axiontela.lock.json 의 정확한 버전 · SHA-256 으로 바이너리 패키지를 받는다.
# SYSTEM: 설치된 패키지 (CMAKE_PREFIX_PATH). SOURCE: 로컬 체크아웃 add_subdirectory (SDK 개발 전용).
set(THESORYTA_AXIONTELA_MODE "PACKAGE" CACHE STRING "How to obtain Axiontela (PACKAGE | SYSTEM | SOURCE)")
set_property(CACHE THESORYTA_AXIONTELA_MODE PROPERTY STRINGS PACKAGE SYSTEM SOURCE)
set(THESORYTA_AXIONTELA_SOURCE_DIR "${PROJECT_SOURCE_DIR}/../Axiontela" CACHE PATH "Axiontela checkout (SOURCE mode)")
include(cmake/AxiontelaDependency.cmake)
axiontela_dependency(
    MODE ${THESORYTA_AXIONTELA_MODE}
    LOCKFILE "${PROJECT_SOURCE_DIR}/axiontela.lock.json"
    SOURCE_DIR "${THESORYTA_AXIONTELA_SOURCE_DIR}"
    COMPONENTS ${THESORYTA_AXIONTELA_COMPONENTS})
file(READ "${PROJECT_SOURCE_DIR}/axiontela.lock.json" _thesoryta_lock)
string(JSON THESORYTA_AXIONTELA_VERSION GET "${_thesoryta_lock}" sdks Axiontela version)
if(THESORYTA_AXIONTELA_MODE STREQUAL "SOURCE")
    file(STRINGS "${THESORYTA_AXIONTELA_SOURCE_DIR}/CMakeLists.txt" _ax_project REGEX "^project\\(Axiontela VERSION")
    string(REGEX MATCH "VERSION ([0-9.]+)" _ax_match "${_ax_project}")
    set(Axiontela_VERSION "${CMAKE_MATCH_1}")
else()
    set(PACKAGE_FIND_VERSION "${THESORYTA_AXIONTELA_VERSION}")
    include("${Axiontela_DIR}/AxiontelaConfigVersion.cmake")
    set(Axiontela_VERSION "${PACKAGE_VERSION}")
endif()
string(REGEX MATCH "^[0-9]+\\.[0-9]+" _ax_found_mm "${Axiontela_VERSION}")
string(REGEX MATCH "^[0-9]+\\.[0-9]+" _ax_lock_mm "${THESORYTA_AXIONTELA_VERSION}")
if(NOT _ax_found_mm STREQUAL _ax_lock_mm)
    message(FATAL_ERROR "Thesoryta: Axiontela ${Axiontela_VERSION} found, lock file requires ${_ax_lock_mm}.x ABI")
endif()

# --- 버전 헤더 (설치된다) -------------------------------------------------
set(THESORYTA_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/generated/include")
if(NOT DEFINED THESORYTA_GIT_COMMIT)
    find_package(Git QUIET)
    set(THESORYTA_GIT_COMMIT "unknown")
    if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE THESORYTA_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT THESORYTA_GIT_COMMIT)
            set(THESORYTA_GIT_COMMIT "unknown")
        endif()
    endif()
endif()
configure_file(cmake/Version.hpp.in "${THESORYTA_GENERATED_INCLUDE_DIR}/thesoryta/core/Version.hpp" @ONLY)

# --- 모듈 ------------------------------------------------------------------
thesoryta_resolve_enabled_modules()
foreach(module IN LISTS THESORYTA_MODULES)
    if(module IN_LIST THESORYTA_ENABLED_MODULES)
        thesoryta_add_module(${module})
    endif()
endforeach()
target_include_directories(ThesorytaCore PUBLIC "$<BUILD_INTERFACE:${THESORYTA_GENERATED_INCLUDE_DIR}>")

# Thesoryta::Asset — 켜진 모든 모듈 (+ 묶음 헤더 <thesoryta/asset.hpp>)
add_library(ThesorytaAsset INTERFACE)
add_library(Thesoryta::Asset ALIAS ThesorytaAsset)
set_target_properties(ThesorytaAsset PROPERTIES EXPORT_NAME Asset)
foreach(module IN LISTS THESORYTA_ENABLED_MODULES)
    target_link_libraries(ThesorytaAsset INTERFACE Thesoryta${module})
endforeach()

message(STATUS "Thesoryta ${PROJECT_VERSION}: modules = ${THESORYTA_ENABLED_MODULES}, Axiontela ${Axiontela_VERSION} (${THESORYTA_AXIONTELA_MODE})")

# --- 선택적 SDK 어댑터 (기본 OFF — 코어가 외부 SDK 에 의존하지 않는다) ---
if(THESORYTA_BUILD_SERIVEXA_ADAPTER)
    add_subdirectory(adapters/serivexa)
endif()

# --- 테스트 · 예제 · 도구 · 벤치마크 ---------------------------------------
if(THESORYTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(THESORYTA_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(THESORYTA_BUILD_TOOLS)
    add_subdirectory(tools/cli)
endif()
if(THESORYTA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

# --- 설치 · 패키지 --------------------------------------------------------
if(THESORYTA_INSTALL)
    include(cmake/ThesorytaInstall.cmake)
endif()
