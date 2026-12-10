# 바이너리 SDK 패키지를 만든다 (Debug + Release 를 한 패키지에, 심볼은 별도 아카이브).
#
#   cmake -DPRESET=windows-msvc [-DOUTPUT_DIR=out/packages] -P tools/package.cmake
#
# 앞서 빌드되어 있어야 한다: cmake --build --preset <PRESET>-debug / -release (스크립트가 다시 빌드하지 않는다)
# 결과 (OUTPUT_DIR):
#   Thesoryta-<ver>-<platform>/            include · lib · lib/cmake/Thesoryta (+ consumer/) · docs · manifest.json · checksums.sha256 · LICENSE
#   Thesoryta-<ver>-<platform>.zip         (Windows) / .tar.gz (그 밖)
#   Thesoryta-<ver>-<platform>-symbols.zip (MSVC — PDB)
#   Thesoryta-<ver>-<platform>.zip.sha256  아카이브 자체의 체크섬
cmake_minimum_required(VERSION 3.28)

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT PRESET)
    message(FATAL_ERROR "usage: cmake -DPRESET=<configure preset> -P tools/package.cmake")
endif()
if(NOT OUTPUT_DIR)
    set(OUTPUT_DIR "${ROOT}/out/packages")
endif()
set(BUILD_DIR "${ROOT}/build/${PRESET}")
if(NOT EXISTS "${BUILD_DIR}/CMakeCache.txt")
    message(FATAL_ERROR "not configured: ${BUILD_DIR} (run cmake --preset ${PRESET})")
endif()

# 빌드 캐시에서 패키지 식별 정보를 읽는다
load_cache("${BUILD_DIR}" READ_WITH_PREFIX C_
    CMAKE_PROJECT_VERSION CMAKE_CXX_COMPILER CMAKE_CXX_COMPILER_ID CMAKE_CXX_COMPILER_VERSION THESORYTA_MSVC_STATIC_RUNTIME
    THESORYTA_GIT_COMMIT CMAKE_CXX_STANDARD)
file(STRINGS "${BUILD_DIR}/CMakeFiles/thesoryta-package-info.txt" info_lines)
foreach(line IN LISTS info_lines)
    if(line MATCHES "^([A-Z_]+)=(.*)$")
        set(INFO_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endif()
endforeach()

if(INFO_AXIONTELA_MODE STREQUAL "SOURCE")
    message(FATAL_ERROR "package: build with a released Axiontela package (THESORYTA_AXIONTELA_MODE=PACKAGE or SYSTEM), "
                        "not SOURCE — the package pins the exact Axiontela version it was built against")
endif()
set(name "Thesoryta-${INFO_VERSION}-${INFO_PLATFORM}")
set(stage "${OUTPUT_DIR}/${name}")
set(symstage "${OUTPUT_DIR}/${name}-symbols")
file(REMOVE_RECURSE "${stage}" "${symstage}")

foreach(config Debug Release)
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config ${config} --prefix "${stage}"
        --component Development RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "install (${config}) failed — build it first: cmake --build --preset ${PRESET}-<config>")
    endif()
    if(INFO_MSVC)
        execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config ${config} --prefix "${symstage}"
            --component Symbols RESULT_VARIABLE rc)
    endif()
endforeach()

# 라이브러리 목록 · 체크섬
file(GLOB_RECURSE all_files RELATIVE "${stage}" "${stage}/*")
list(SORT all_files)
set(checksums "")
set(libs_json "")
foreach(f IN LISTS all_files)
    file(SHA256 "${stage}/${f}" h)
    string(APPEND checksums "${h}  ${f}\n")
    if(f MATCHES "^lib/[^/]+\\.(lib|a)$")
        if(libs_json)
            string(APPEND libs_json ",\n    ")
        endif()
        string(APPEND libs_json "{\"file\": \"${f}\", \"sha256\": \"${h}\"}")
    endif()
endforeach()

set(modules_json "")
foreach(m IN LISTS INFO_MODULES)
    if(modules_json)
        string(APPEND modules_json ", ")
    endif()
    string(APPEND modules_json "\"${m}\"")
endforeach()

set(axiontela_components_json "")
foreach(c IN LISTS INFO_AXIONTELA_COMPONENTS)
    if(axiontela_components_json)
        string(APPEND axiontela_components_json ", ")
    endif()
    string(APPEND axiontela_components_json "\"${c}\"")
endforeach()

string(TIMESTAMP now "%Y-%m-%dT%H:%M:%SZ" UTC)
set(runtime "n/a")
if(INFO_MSVC)
    if(C_THESORYTA_MSVC_STATIC_RUNTIME)
        set(runtime "static (/MT, /MTd)")
    else()
        set(runtime "dynamic (/MD, /MDd)")
    endif()
endif()
file(WRITE "${stage}/manifest.json" "{
  \"format\": 1,
  \"name\": \"Thesoryta\",
  \"version\": \"${INFO_VERSION}\",
  \"gitCommit\": \"${INFO_GIT_COMMIT}\",
  \"createdUtc\": \"${now}\",
  \"os\": \"${INFO_OS}\",
  \"architecture\": \"${INFO_ARCH}\",
  \"compiler\": {\"id\": \"${INFO_COMPILER_ID}\", \"version\": \"${INFO_COMPILER_VERSION}\"},
  \"cxxStandard\": 23,
  \"abi\": {\"tag\": \"${INFO_ABI_TAG}\", \"compatibility\": \"same MAJOR.MINOR (0.x)\", \"msvcRuntime\": \"${runtime}\"},
  \"configurations\": [\"Debug\", \"Release\"],
  \"debugPostfix\": \"d\",
  \"libraryType\": \"static\",
  \"modules\": [${modules_json}],
  \"dependencies\": [{\"name\": \"Axiontela\", \"version\": \"${INFO_AXIONTELA_VERSION}\", \"match\": \"exact\", \"components\": [${axiontela_components_json}]}],
  \"systemDependencies\": [],
  \"libraries\": [
    ${libs_json}
  ],
  \"checksums\": \"checksums.sha256\"
}
")
file(SHA256 "${stage}/manifest.json" mh)
string(APPEND checksums "${mh}  manifest.json\n")
file(WRITE "${stage}/checksums.sha256" "${checksums}")

# 아카이브
if(INFO_OS STREQUAL "windows")
    set(ext zip)
    set(fmt zip)
else()
    set(ext tar.gz)
    set(fmt gnutar)
endif()
function(make_archive dir out)
    get_filename_component(base "${dir}" NAME)
    file(REMOVE "${out}")
    if(fmt STREQUAL "zip")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${out}" --format=zip "${base}"
            WORKING_DIRECTORY "${OUTPUT_DIR}" RESULT_VARIABLE rc)
    else()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${out}" "${base}"
            WORKING_DIRECTORY "${OUTPUT_DIR}" RESULT_VARIABLE rc)
    endif()
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "archive failed: ${out}")
    endif()
    file(SHA256 "${out}" h)
    get_filename_component(fname "${out}" NAME)
    file(WRITE "${out}.sha256" "${h}  ${fname}\n")
    message(STATUS "package: ${out}")
endfunction()
make_archive("${stage}" "${OUTPUT_DIR}/${name}.${ext}")
if(INFO_MSVC AND EXISTS "${symstage}")
    make_archive("${symstage}" "${OUTPUT_DIR}/${name}-symbols.${ext}")
endif()
