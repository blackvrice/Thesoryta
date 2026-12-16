# 패키지 설치 검증: 압축을 푼 패키지 폴더만으로 tests/consumer 를 Debug · Release 로 빌드하고 실행한다.
#   cmake -DPACKAGE_DIR=out/packages/Thesoryta-0.1.0-windows-x64-msvc [-DAXIONTELA_DIR=<Axiontela 패키지>]
#         [-DGENERATOR="Ninja Multi-Config"] -P tools/test_consumer.cmake
#
# 1) checksums.sha256 · manifest.json 검증, 소스 유출 검사
# 2) FIND_PACKAGE 모드: CMAKE_PREFIX_PATH = Thesoryta 패키지 + Axiontela 패키지
# 3) LOCKFILE 모드: 패키지 아카이브 (.zip/.tar.gz) 를 file:// URL 로 가리키는 잠금 파일을 만들고, 빈 캐시에서
#    ThesorytaDependency.cmake (패키지 안의 consumer/ 사본) 가 받아 · SHA-256 확인 · find_package 하는지
cmake_minimum_required(VERSION 3.28)
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT PACKAGE_DIR)
    message(FATAL_ERROR "usage: cmake -DPACKAGE_DIR=<unpacked package> -P tools/test_consumer.cmake")
endif()
get_filename_component(PACKAGE_DIR "${PACKAGE_DIR}" ABSOLUTE BASE_DIR "${ROOT}")
if(NOT GENERATOR)
    set(GENERATOR "Ninja Multi-Config")
endif()
get_filename_component(pkgname "${PACKAGE_DIR}" NAME)
set(build "${ROOT}/build/consumer-${pkgname}")
file(REMOVE_RECURSE "${build}")

# 1) 체크섬 · 매니페스트
file(STRINGS "${PACKAGE_DIR}/checksums.sha256" lines)
foreach(line IN LISTS lines)
    if(line MATCHES "^([0-9a-f]+)  (.+)$")
        file(SHA256 "${PACKAGE_DIR}/${CMAKE_MATCH_2}" actual)
        if(NOT actual STREQUAL CMAKE_MATCH_1)
            message(FATAL_ERROR "checksum mismatch: ${CMAKE_MATCH_2}")
        endif()
    endif()
endforeach()
list(LENGTH lines n)
message(STATUS "checksums OK (${n} files)")
file(READ "${PACKAGE_DIR}/manifest.json" manifest)
string(JSON version GET "${manifest}" version)
string(JSON dep_name GET "${manifest}" dependencies 0 name)
string(JSON dep_version GET "${manifest}" dependencies 0 version)
if(NOT dep_name STREQUAL "Axiontela" OR NOT dep_version)
    message(FATAL_ERROR "manifest.json does not record the Axiontela dependency")
endif()
message(STATUS "manifest: Thesoryta ${version}, depends on Axiontela ${dep_version}")

file(GLOB_RECURSE leaked RELATIVE "${PACKAGE_DIR}" "${PACKAGE_DIR}/*.cpp" "${PACKAGE_DIR}/*.c" "${PACKAGE_DIR}/*.inl")
if(leaked)
    message(FATAL_ERROR "package contains implementation sources: ${leaked}")
endif()
foreach(required lib/cmake/Thesoryta/ThesorytaConfig.cmake lib/cmake/Thesoryta/consumer/ThesorytaDependency.cmake
        lib/cmake/Thesoryta/consumer/AxiontelaDependency.cmake LICENSE THIRD_PARTY_NOTICES.md docs/API.md)
    if(NOT EXISTS "${PACKAGE_DIR}/${required}")
        message(FATAL_ERROR "package is missing ${required}")
    endif()
endforeach()

# Axiontela 패키지: 지정이 없으면 Thesoryta 저장소의 잠금 파일이 가리키는 캐시 위치
if(NOT AXIONTELA_DIR)
    include("${ROOT}/cmake/AxiontelaDependency.cmake")
    _axiontela_dep_cache_dir(cache)
    string(REGEX REPLACE "^Thesoryta-[0-9.]+-" "" plat "${pkgname}")
    set(AXIONTELA_DIR "${cache}/Axiontela/${dep_version}/${plat}/Axiontela-${dep_version}-${plat}")
endif()
if(NOT EXISTS "${AXIONTELA_DIR}/lib/cmake/Axiontela/AxiontelaConfig.cmake")
    message(FATAL_ERROR "Axiontela ${dep_version} package not found at ${AXIONTELA_DIR} (pass -DAXIONTELA_DIR=)")
endif()

macro(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}")
    endif()
endmacro()

# 2) FIND_PACKAGE
run("${CMAKE_COMMAND}" -S "${ROOT}/tests/consumer" -B "${build}/find" -G "${GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${PACKAGE_DIR}\;${AXIONTELA_DIR}")
foreach(config Debug Release)
    run("${CMAKE_COMMAND}" --build "${build}/find" --config ${config})
    run("${CMAKE_CTEST_COMMAND}" --test-dir "${build}/find" -C ${config} --output-on-failure)
endforeach()
message(STATUS "consumer (find_package) OK")

# 3) LOCKFILE — 패키지 아카이브를 file:// 로, Axiontela 는 저장소 잠금 파일의 항목 그대로
get_filename_component(outdir "${PACKAGE_DIR}" DIRECTORY)
file(GLOB archive "${outdir}/${pkgname}.zip" "${outdir}/${pkgname}.tar.gz")
if(NOT archive)
    message(FATAL_ERROR "archive for ${pkgname} not found next to the package folder")
endif()
file(SHA256 "${archive}" archive_sha)
file(TO_CMAKE_PATH "${archive}" archive_path)
string(REGEX REPLACE "^Thesoryta-[0-9.]+-" "" plat "${pkgname}")
file(READ "${ROOT}/axiontela.lock.json" axlock)
string(JSON axentry GET "${axlock}" sdks Axiontela)
if(AXIONTELA_ARCHIVE AND EXISTS "${AXIONTELA_ARCHIVE}")
    file(SHA256 "${AXIONTELA_ARCHIVE}" ax_archive_sha)
    file(TO_CMAKE_PATH "${AXIONTELA_ARCHIVE}" ax_archive_path)
    set(axentry "{\"version\": \"${dep_version}\", \"packages\": { \"${plat}\": { \"url\": \"file:///${ax_archive_path}\", \"sha256\": \"${ax_archive_sha}\" } } }")
endif()
set(lock "${build}/thesoryta.lock.json")
file(WRITE "${lock}" "{
  \"format\": 1,
  \"sdks\": {
    \"Axiontela\": ${axentry},
    \"Thesoryta\": {
      \"version\": \"${version}\",
      \"packages\": { \"${plat}\": { \"url\": \"file:///${archive_path}\", \"sha256\": \"${archive_sha}\" } }
    }
  }
}
")
set(cache "${build}/thesoryta-cache") # 빈 캐시 — 실제로 받아서 풀어야 한다
run("${CMAKE_COMMAND}" -S "${ROOT}/tests/consumer" -B "${build}/lock" -G "${GENERATOR}"
    -DTHESORYTA_CONSUMER_MODE=LOCKFILE
    "-DTHESORYTA_DEPENDENCY_SCRIPT=${PACKAGE_DIR}/lib/cmake/Thesoryta/consumer/ThesorytaDependency.cmake"
    "-DTHESORYTA_CONSUMER_LOCKFILE=${lock}" "-DTHESORYTA_CACHE_DIR=${cache}")
foreach(config Debug Release)
    run("${CMAKE_COMMAND}" --build "${build}/lock" --config ${config})
    run("${CMAKE_CTEST_COMMAND}" --test-dir "${build}/lock" -C ${config} --output-on-failure)
endforeach()
if(NOT EXISTS "${cache}/Thesoryta/${version}/${plat}/.verified-${archive_sha}")
    message(FATAL_ERROR "lock file mode did not go through the verified cache")
endif()
message(STATUS "consumer (lock file, verified download) OK")
message(STATUS "consumer test OK: ${PACKAGE_DIR}")
