# Source Map — Thesoryta v0.2.0

AI 에이전트와 개발자가 저장소 전체를 탐색하지 않고 필요한 파일을 즉시 찾을 수 있는 지도이다.

## 1. 모듈별 공개 헤더 및 구현

| 모듈 | CMake 타깃 | 공개 헤더 (`include/thesoryta/`) | 구현 (`src/`) | 단위 테스트 (`tests/unit/`) |
|---|---|---|---|---|
| Core | `Thesoryta::Core` | `core/Types.hpp`, `Ids.hpp`, `ContentHash.hpp`, `Limits.hpp`, `Checked.hpp` (+ 생성 `Version.hpp`) | `core/Ids.cpp`, `ContentHash.cpp` | `test_ids.cpp`, `test_content_hash.cpp` |
| VFS | `Thesoryta::VFS` | `vfs/VirtualPath.hpp`, `FileProvider.hpp`, `LocalFileProvider.hpp`, `MemoryFileProvider.hpp`, `RandomAccessFile.hpp`, `VirtualFileSystem.hpp` | `vfs/*.cpp`, `vfs/windows/RandomAccessFile.cpp`, `vfs/posix/RandomAccessFile.cpp` | `test_virtual_path.cpp`, `test_vfs.cpp`, `test_local_provider.cpp` |
| Registry | `Thesoryta::Registry` | `registry/Metadata.hpp`, `AssetRegistry.hpp`, `AssetIndex.hpp`, `FormatDetection.hpp` | `registry/*.cpp` | `test_metadata.cpp`, `test_registry.cpp`, `test_asset_index.cpp` |
| Dependency | `Thesoryta::Dependency` | `dependency/DependencyGraph.hpp` | `dependency/DependencyGraph.cpp` | `test_dependency.cpp` |
| Cache | `Thesoryta::Cache` | `cache/CacheKey.hpp`, `MemoryCache.hpp`, `DiskCache.hpp` | `cache/*.cpp` | `test_memory_cache.cpp`, `test_disk_cache.cpp` |
| Package | `Thesoryta::Package` | `package/Compression.hpp`, `Package.hpp`, `PackageFileProvider.hpp` | `package/Compression.cpp`, `PackageBuilder.cpp`, `PackageReader.cpp`, `PackageFileProvider.cpp`, `PackageFormat.hpp` | `test_package.cpp` (+ `tests/fixtures/v0.1.0/`) |
| Watcher | `Thesoryta::Watcher` | `watcher/FileWatcher.hpp` | `watcher/FileWatcher.cpp`, `NativeWatchBackend.hpp`, `watcher/windows/NativeWatchBackend.cpp`, `watcher/posix/NativeWatchBackend.cpp` | `test_watcher.cpp` |
| Manager | `Thesoryta::Manager` | `manager/AssetLoader.hpp`, `AssetManager.hpp` | `manager/AssetLoader.cpp`, `AssetManager.cpp` | `test_manager.cpp`, `test_hot_reload.cpp` |
| Umbrella | `Thesoryta::Asset` | `asset.hpp` (전체 모듈 묶음) | (INTERFACE) | `integration/`, `security/`, `stress/`, `fuzz/` |

## 2. 선택적 어댑터 (`adapters/`)

| 어댑터 | CMake 타깃 | 활성화 옵션 | 파일 | 테스트 |
|---|---|---|---|---|
| Serivexa | `Thesoryta::SerivexaAdapter` | `THESORYTA_BUILD_SERIVEXA_ADAPTER=ON` | `adapters/serivexa/include/thesoryta/serivexa/MetadataJson.hpp`, `adapters/serivexa/src/MetadataJson.cpp` | `tests/adapters/test_serivexa_adapter.cpp` |

## 3. 도구 · 빌드 · 패키징

- `cmake/ThesorytaModuleGraph.cmake` — 모듈 의존성 단일 진실원
- `cmake/ThesorytaModules.cmake`, `ThesorytaCompilerSettings.cmake`, `ThesorytaInstall.cmake`
- `cmake/AxiontelaDependency.cmake`, `packaging/consumer/ThesorytaDependency.cmake`
- `tools/cli/main.cpp` — `thesoryta` CLI (scan · pack · unpack · inspect · verify · duplicates · diff · cache · query · dependencies · version)
- `tools/check_module_deps.cmake` — 모듈 의존성 · 공개 헤더 린트
- `tools/package.cmake` — Debug+Release 통합 바이너리 SDK 패키징
- `tools/test_consumer.cmake` — 패키지 체크섬 · 소스 누출 · `find_package` · `LOCKFILE` 소비자 검증
- `benchmarks/bench_main.cpp` — 성능 벤치마크 (`thesoryta_bench`)
