# AGENTS.md — Thesoryta AI 에이전트 작업 가이드

이 저장소는 C++23 크로스 플랫폼 에셋 · 리소스 관리 SDK **Thesoryta** (현재 `v0.2.0`, 네임스페이스 `thesoryta`, 메인 CMake 타깃 `Thesoryta::Asset`) 이다.

## 1. 핵심 원칙

- **필수 의존성**: `Axiontela v0.3.0` 만 필수로 의존한다 (`axiontela.lock.json`).
  - Nexoryta · Cytoryta · Dynamoryta · GraphicsSDK · Genesyra UI · Sonoryta · Semantoryta · Kinetoryta · Navoryta · Cognoryta · Mathoryta 에 필수 의존성을 추가하지 않는다.
  - 선택적 SDK 어댑터(`adapters/serivexa` → `Thesoryta::SerivexaAdapter`)는 기본 `OFF` 이며 코어에 역방향 의존하지 않는다.
- **모듈 의존 단일 진실원**: `cmake/ThesorytaModuleGraph.cmake`.
  - 새 `#include` 추가 시 `tools/check_module_deps.cmake` (`ModuleDependencies` 테스트) 를 반드시 통과해야 한다.
  - 공개 헤더(`include/thesoryta/**`)에 OS 헤더(`windows.h`, `unistd.h` 등)나 서드파티 헤더를 포함하지 않는다.
- **포맷 호환성**: `.tpack` 1.0 · `.tmeta` v1 · 128비트 `AssetId` · SHA-256 `ContentHash` 호환성을 유지한다 (`tests/fixtures/v0.1.0/`).
- **오류 처리**: 공개 API 는 `thesoryta::Result<T>` (`std::expected<T, axiontela::Error>`) 를 반환한다. 예외를 SDK 경계 밖으로 내보내지 않는다.
- **언어**: 대화 · 주석 · 문서는 한국어로 작성한다.

## 2. 빠른 탐색 (전체 저장소 반복 탐색 금지)

- 파일 위치 지도: [docs/SOURCE_MAP.md](docs/SOURCE_MAP.md)
- 아키텍처 · 설계: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- 공개 API · 스레드 안전성: [docs/API.md](docs/API.md), [docs/THREADING.md](docs/THREADING.md)
- 포맷 명세: [docs/ASSET-FORMAT.md](docs/ASSET-FORMAT.md), [docs/PACKAGE-FORMAT.md](docs/PACKAGE-FORMAT.md)
- 호환성 · 마이그레이션: [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md), [docs/MIGRATION.md](docs/MIGRATION.md)
- 로드맵 · 성능: [docs/roadmap/VERSION_ROADMAP.md](docs/roadmap/VERSION_ROADMAP.md), [docs/performance/BENCHMARK_RESULTS.md](docs/performance/BENCHMARK_RESULTS.md)

## 3. 빌드 · 테스트 · 패키징 명령 (Windows MSVC)

```powershell
# 구성 (로컬 Axiontela 0.3.0 패키지 SYSTEM 모드)
.\build.cmd --preset windows-msvc -DTHESORYTA_AXIONTELA_MODE=SYSTEM `
  -DAxiontela_DIR=E:/source/Axiontela/out/packages/Axiontela-0.3.0-windows-x64-msvc/lib/cmake/Axiontela

# Release / Debug 빌드 및 테스트
.\build.cmd --build --preset windows-msvc-release
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-release --output-on-failure

# 선택적 SerivexaAdapter 활성화 테스트
.\build.cmd --preset windows-msvc -DTHESORYTA_AXIONTELA_MODE=SYSTEM `
  -DAxiontela_DIR=E:/source/Axiontela/out/packages/Axiontela-0.3.0-windows-x64-msvc/lib/cmake/Axiontela `
  -DTHESORYTA_BUILD_SERIVEXA_ADAPTER=ON `
  -DSerivexa_DIR=E:/source/Serivexa/out/packages/Serivexa-0.2.0-windows-x64-msvc/lib/cmake/Serivexa

# 바이너리 패키징 및 소비자 검증 (THESORYTA_BUILD_SERIVEXA_ADAPTER=OFF 기본 코어)
cmake -DPRESET=windows-msvc -P tools/package.cmake
cmake -DPACKAGE_DIR=out/packages/Thesoryta-0.2.0-windows-x64-msvc `
  -DAXIONTELA_DIR=E:/source/Axiontela/out/packages/Axiontela-0.3.0-windows-x64-msvc `
  -DAXIONTELA_ARCHIVE=E:/source/Axiontela/out/packages/Axiontela-0.3.0-windows-x64-msvc.zip `
  -P tools/test_consumer.cmake
```

> **주의 (한글 MSVC + Ninja)**: 공개 헤더(특히 가상 함수) 수정 후에는 `--clean-first` 로 빌드해 오브젝트 vtable 불일치를 방지한다.
