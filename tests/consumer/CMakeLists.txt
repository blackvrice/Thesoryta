# 설치된 (또는 압축을 푼) Thesoryta 바이너리 패키지만으로 빌드되는 외부 소비자 프로젝트. Thesoryta 소스 트리를 참조하지 않는다.
#
#   FIND_PACKAGE 모드: cmake -S tests/consumer -B <build> "-DCMAKE_PREFIX_PATH=<Thesoryta 패키지>;<Axiontela 패키지>"
#   LOCKFILE 모드:     cmake -S tests/consumer -B <build> -DTHESORYTA_CONSUMER_MODE=LOCKFILE
#                          -DTHESORYTA_DEPENDENCY_SCRIPT=<.../ThesorytaDependency.cmake> -DTHESORYTA_CONSUMER_LOCKFILE=<lock.json>
# tools/test_consumer.cmake 가 두 모드를 모두 돌린다.
cmake_minimum_required(VERSION 3.28)
project(ThesorytaConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(THESORYTA_CONSUMER_MODE "FIND_PACKAGE" CACHE STRING "FIND_PACKAGE | LOCKFILE")
if(THESORYTA_CONSUMER_MODE STREQUAL "LOCKFILE")
    include("${THESORYTA_DEPENDENCY_SCRIPT}")
    thesoryta_dependency(MODE PACKAGE LOCKFILE "${THESORYTA_CONSUMER_LOCKFILE}" COMPONENTS VFS Package Asset)
else()
    find_package(Thesoryta 0.1 CONFIG REQUIRED COMPONENTS VFS Package Asset)
endif()

# 필요한 모듈만: VFS (Core 와 Axiontela 는 자동으로 따라온다)
add_executable(consumer_vfs vfs_only.cpp)
target_link_libraries(consumer_vfs PRIVATE Thesoryta::VFS)

# 전체
add_executable(consumer_asset asset.cpp)
target_link_libraries(consumer_asset PRIVATE Thesoryta::Asset)

enable_testing()
add_test(NAME consumer_vfs COMMAND consumer_vfs)
add_test(NAME consumer_asset COMMAND consumer_asset)
