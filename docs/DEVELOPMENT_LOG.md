# 개발 기록

버전마다 실제로 한 일과 확인한 결과만 적는다. 하지 않은 것은 "하지 않음" 으로 적는다.

## v0.1.0 — 2026-12-10

### 구현

Core · VFS · Registry · Dependency · Cache · Package · Watcher · Manager 모듈, `thesoryta` CLI, 예제 3 개, 벤치마크,
바이너리 패키지 · 소비자 시험 스크립트. 세부는 CHANGELOG.md.

### 다른 저장소에서 가져온 것 (분석: docs/ARCHITECTURE.md 9장)

- Sandbox (Genesyra) — **코드는 복사하지 않았다.** 개념만: 128 비트 hex 에셋 id 표기 (`.meta` 와 호환), 사이드카 옆 두기,
  훑기 진단 (A1–A5 → S1–S6 으로 넓힘), 핫 리로드 실패 시 옛 데이터 유지, 원자적 쓰기.
- Axiontela — 의존으로 사용 (오류 · SHA-256 · 직렬화 · 작업 시스템 · IO). 다시 만들지 않음.
- Serivexa · Nexoryta · Cytoryta · Dynamoryta · Sonoryta · GraphicsSDK — 의존하지 않음. 어댑터 위치만 정함.

### 새로 만든 것

`.tpack` 형식 1.0, `.tmeta` 사이드카 v1, 색인 파일, 가상 경로 정규화 규칙, 확인한 청크 캐시, 폴링 감시기, 타입 있는 핸들
관리자, 결정적 패키지 퍼저, 패키지 위조 시험 도구 (`tests/support/PackageForge.hpp`).

### API 변경

첫 버전.

### 시험 (Windows x64, MSVC)

| 구성 | 결과 |
|---|---|
| Debug (`windows-msvc`) | ctest 18/18 통과 (모듈 단위 8 · 모듈 의존 검사 · 통합 · 보안 · 스트레스 · 퍼즈 3000 회 · 예제 3 · CLI · 벤치 스모크) |
| Release | 18/18 통과 |
| AddressSanitizer (`windows-msvc-asan`, Debug) | 17/17 통과 (벤치 제외). 퍼저 30,000 회 (seed 4242) 충돌 없음 |
| 반복 | Manager · Stress · Watcher 5 회 반복 모두 통과 (경쟁 · 시간 의존 확인) |
| 바이너리 패키지 | `tools/package.cmake` → zip + 심볼 zip, checksums 58 파일 |
| 소비자 시험 | `tools/test_consumer.cmake`: find_package 모드 · 잠금 파일 모드 (빈 캐시에서 받기 + SHA-256 확인), 각각 Debug · Release, `Thesoryta::VFS` 만 / `Thesoryta::Asset` 전체 — 모두 통과 |

하지 않음: Linux · macOS · ARM64 빌드와 실행 (이 환경에 없음), ThreadSanitizer · UBSan (Linux 프리셋만 있음), 공유
라이브러리 빌드 패키지 (패키지 스크립트는 정적만 만든다).

### 개발 중 찾아 고친 문제

- 감시기: 보고 전에 사라진 새 파일이 그래도 `Added` 로 보고되던 것.
- 패키지 읽기: 무압축 청크에서 내용 해시를 두 번 재던 것 (197 → 384 MiB/s).
- 부분 읽기: 4 KiB 순차 읽기마다 256 KiB 청크 전체를 다시 확인하던 것 → 확인한 청크 캐시.
- MSVC ASan + 미리 빌드한 Axiontela: STL 주석 불일치 링크 오류 → 패키지 모드에서는 컨테이너 주석을 끈다.

### 보안

docs/SECURITY.md. 악의적 패키지 시험 30 여 가지, 경로 탈출 시험, 퍼저. 서명 없음 (형식에 자리만).

### 벤치마크

docs/BENCHMARKS.md (i7-14700K, Windows, Release).

### 플랫폼 상태

| 플랫폼 | 상태 |
|---|---|
| Windows x64 MSVC | 빌드 · 시험 · 패키지 · 소비자 시험 완료 |
| Windows ARM64, Linux x64/ARM64 (GCC · Clang), macOS (Apple Clang) | 프리셋 · 코드 경로 (POSIX `pread`, 링크 검사) 는 있으나 **빌드 · 실행 확인 안 함** |

### 미구현 · 기술 부채

docs/ROADMAP.md: LZ4/Zstd, 서명, 디코딩 로더 (어댑터), 레지스트리 색인, 병렬 빌드 파이프라인, 패치 삭제 표시의 VFS 적용,
OS 감시 백엔드, CDC 청크, fsync, NFC 정규화, libFuzzer 대상. Axiontela 확장 후보: docs/DEPENDENCIES.md 1.2.

### 다음

v0.2 첫 항목: Linux CI 실행 (TSan 포함) → 코덱 → Serivexa `.meta` 어댑터.

---

## v0.2.0 — 2026-12-16

### 요약
- **Axiontela v0.3.0** 업그레이드 및 `Memory` · `Collections` · `Task` · `Threading` 연동 완료.
- **VFS Patch Overlay** (삭제 표시 tombstone 가림 · `hiddenChildren` 목록 필터링 · `SmallVector` 후보 탐색 · `mountRevision`) 구현.
- **AssetRegistry** 슬롯 기반 다중 색인(`findByType`, `findByTag`, `findByPrefix`, `findDependencies`, `findDependents`, `updateBatch`) 구현 (`findByPrefix` 22.8 µs).
- **DependencyGraph** 증분 역의존 캐시 무효화 · `affectedAssets()` · `hasCycle()` · `revision()` 구현.
- **MemoryCache** `std::pmr::unsynchronized_pool_resource` 노드 풀 · `invalidateByPrefix()` · `hitRate()` 구현.
- **PackageBuilder** 병렬 에셋 배치 파이프라인(0/4/8 워커 바이트 단위 100% 결정론 검증, 취소 토큰, 진행률, 1 MiB 출력 버퍼, 8 워커 3.19× / 16 워커 3.81× 스케일링) 및 `PackageReader::readParallel()` 구현.
- **Native FileWatcher**: Windows `ReadDirectoryChangesW` 네이티브 백엔드 + 오버플로 안전 재검색 + Polling 폴백 구현 및 검증.
- **Async AssetManager**: `AssetState::Cancelled`, `LoadPriority::Background`, `cancelIfUnused()`, `loadBatch()`, `progress()`, 큐 상한, 기아 방지, Axiontela `TaskPriority` 연동.
- **선택적 `Thesoryta::SerivexaAdapter`** (Serivexa v0.2.0 기반 JSON 메타데이터 Import/Export, Sandbox `.meta` 마이그레이션, 결정론적 해시) 구현 및 테스트 통과.
- **CLI**: `query`, `dependencies` 명령 및 `pack` 옵션 확장.
- **검증**: Windows x64 MSVC Release (18/18 + SerivexaAdapter 2/2), Debug (16/16), MSVC ASan (16/16) 전체 통과, v0.1.0 `.tpack`/`.tmeta` 호환성 픽스처 통과.

### 조건부 연기 및 사유
- LZ4/Zstd 코덱: 로컬 환경에 외부 라이브러리 미설치 및 외부 코드 다운로드 승인 정책 준수.
- GraphicsSDK/Sonoryta 어댑터: 해당 SDK 의 Axiontela v0.3.0 호환 패키지 미확보.
- Linux/macOS 빌드·테스트·TSan: Windows 단일 환경 제약.
