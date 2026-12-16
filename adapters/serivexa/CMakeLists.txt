# 선택적 Serivexa 어댑터 (Thesoryta::SerivexaAdapter).
# Serivexa 0.2.0 이 Axiontela 0.3.0 과 동일한 ABI 로 설치되어 있을 때만 활성화된다.

find_package(Serivexa 0.2.0 EXACT CONFIG REQUIRED COMPONENTS Base DataModel Json Archive)

add_library(ThesorytaSerivexaAdapter STATIC
    src/MetadataJson.cpp
    include/thesoryta/serivexa/MetadataJson.hpp
)
add_library(Thesoryta::SerivexaAdapter ALIAS ThesorytaSerivexaAdapter)
set_target_properties(ThesorytaSerivexaAdapter PROPERTIES EXPORT_NAME SerivexaAdapter FOLDER "Thesoryta/Adapters")
target_compile_features(ThesorytaSerivexaAdapter PUBLIC cxx_std_23)
target_include_directories(ThesorytaSerivexaAdapter PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(ThesorytaSerivexaAdapter
    PUBLIC Thesoryta::Registry
    PRIVATE Serivexa::Json Serivexa::DataModel thesoryta_warnings thesoryta_sanitizers)

if(THESORYTA_BUILD_TESTS)
    add_executable(ThesorytaTestsSerivexaAdapter "${PROJECT_SOURCE_DIR}/tests/adapters/test_serivexa_adapter.cpp")
    target_link_libraries(ThesorytaTestsSerivexaAdapter PRIVATE Thesoryta::SerivexaAdapter thesoryta_doctest_main thesoryta_warnings)
    add_test(NAME SerivexaAdapter COMMAND ThesorytaTestsSerivexaAdapter --no-intro=true)
    set_tests_properties(SerivexaAdapter PROPERTIES LABELS "adapter;unit")
endif()
