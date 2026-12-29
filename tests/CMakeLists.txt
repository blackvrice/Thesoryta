# 테스트. 모듈별 단위 테스트 실행 파일 ThesorytaTests<Module> 은 그 모듈 (과 의존) 만 링크한다 — 모듈 독립 사용 검증.
# 새 테스트는 tests/<종류>/test_<주제>.cpp 를 만들고 아래 표에 넣는다.

set(THESORYTA_TESTS_Core       unit/test_ids.cpp unit/test_content_hash.cpp)
set(THESORYTA_TESTS_VFS        unit/test_virtual_path.cpp unit/test_vfs.cpp unit/test_local_provider.cpp)
set(THESORYTA_TESTS_Registry   unit/test_metadata.cpp unit/test_registry.cpp unit/test_asset_index.cpp unit/test_v0_3.cpp)
set(THESORYTA_TESTS_Dependency unit/test_dependency.cpp)
set(THESORYTA_TESTS_Cache      unit/test_memory_cache.cpp unit/test_disk_cache.cpp)
set(THESORYTA_TESTS_Package    unit/test_package.cpp)
set(THESORYTA_TESTS_Watcher    unit/test_watcher.cpp)
set(THESORYTA_TESTS_Manager    unit/test_manager.cpp unit/test_hot_reload.cpp)

add_library(thesoryta_doctest_main STATIC main.cpp)
target_include_directories(thesoryta_doctest_main SYSTEM PUBLIC third_party)
target_compile_definitions(thesoryta_doctest_main PUBLIC DOCTEST_CONFIG_USE_STD_HEADERS)
target_compile_features(thesoryta_doctest_main PUBLIC cxx_std_23)
target_compile_options(thesoryta_doctest_main PUBLIC "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(thesoryta_doctest_main PUBLIC thesoryta_sanitizers)

foreach(module IN LISTS THESORYTA_ENABLED_MODULES)
    if(NOT THESORYTA_TESTS_${module})
        message(FATAL_ERROR "Thesoryta: module ${module} has no unit tests (tests/CMakeLists.txt)")
    endif()
    set(exe ThesorytaTests${module})
    add_executable(${exe} ${THESORYTA_TESTS_${module}})
    target_link_libraries(${exe} PRIVATE Thesoryta::${module} thesoryta_doctest_main thesoryta_warnings)
    target_include_directories(${exe} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(${exe} PRIVATE THESORYTA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    set_target_properties(${exe} PROPERTIES FOLDER "Thesoryta/Tests")
    add_test(NAME ${module} COMMAND ${exe} --no-intro=true)
    set_tests_properties(${module} PROPERTIES LABELS "unit;${module}")
endforeach()

# 모듈 의존 검사 (include 가 그래프를 지키는가)
add_test(NAME ModuleDependencies COMMAND "${CMAKE_COMMAND}" -DTHESORYTA_ROOT=${PROJECT_SOURCE_DIR}
    -P "${PROJECT_SOURCE_DIR}/tools/check_module_deps.cmake")
set_tests_properties(ModuleDependencies PROPERTIES LABELS "lint")

# 여러 모듈을 함께 쓰는 테스트
if(TARGET ThesorytaManager)
    add_executable(ThesorytaTestsIntegration integration/test_end_to_end.cpp)
    target_link_libraries(ThesorytaTestsIntegration PRIVATE Thesoryta::Asset thesoryta_doctest_main thesoryta_warnings)
    target_include_directories(ThesorytaTestsIntegration PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME Integration COMMAND ThesorytaTestsIntegration --no-intro=true)
    set_tests_properties(Integration PROPERTIES LABELS "integration")

    add_executable(ThesorytaTestsSecurity security/test_malformed_package.cpp security/test_path_security.cpp)
    target_link_libraries(ThesorytaTestsSecurity PRIVATE Thesoryta::Asset thesoryta_doctest_main thesoryta_warnings)
    target_include_directories(ThesorytaTestsSecurity PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME Security COMMAND ThesorytaTestsSecurity --no-intro=true)
    set_tests_properties(Security PROPERTIES LABELS "security")

    add_executable(ThesorytaTestsStress stress/test_concurrency.cpp)
    target_link_libraries(ThesorytaTestsStress PRIVATE Thesoryta::Asset thesoryta_doctest_main thesoryta_warnings)
    target_include_directories(ThesorytaTestsStress PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME Stress COMMAND ThesorytaTestsStress --no-intro=true)
    set_tests_properties(Stress PROPERTIES LABELS "stress")

    # 결정적 퍼저 (libFuzzer 없이도 도는 무작위 변형 회귀) — tests/fuzz/README.md
    add_executable(ThesorytaFuzzPackage fuzz/fuzz_package.cpp)
    target_link_libraries(ThesorytaFuzzPackage PRIVATE Thesoryta::Asset thesoryta_warnings)
    target_include_directories(ThesorytaFuzzPackage PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME FuzzPackage COMMAND ThesorytaFuzzPackage 3000)
    set_tests_properties(FuzzPackage PROPERTIES LABELS "fuzz")
endif()
