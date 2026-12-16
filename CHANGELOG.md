# Changelog

형식: [Keep a Changelog](https://keepachangelog.com/), 버전: [SemVer](https://semver.org/) (0.x 동안 MINOR 는 호환을 깰 수 있다).

## [0.2.0] — 2026-12-16

### 변경 · 업그레이드

- **의존성**: 필수 의존성을 **Axiontela v0.3.0** 으로 업그레이드 (`Memory`, `Collections`, `Task`, `Threading` 모듈 연동). ABI 태그 `0.2` (`thesoryta::abi_v0_2`).
- **AssetManager 상태**: `cancel()` 시 슬롯 상태가 `AssetState::Cancelled` 로 전환 (`docs/MIGRATION.md`).

### 추가

- **Core**: `AssetLimits` 별칭, `MemoryBudget`, `LoadingBudget`.
- **VFS Patch Overlay**: `IFileProvider::hides()` / `hiddenChildren()`, `VirtualFileSystem` 의 삭제 표시(tombstone) 적용(하위 마운트 가림 및 디렉터리 열거 필터링), `SmallVector` 기반 후보 탐색, `mountRevision()`.
- **AssetRegistry 색인**: 슬롯 기반 저장소, 경로 접두사 색인(`findByPrefix`, O(log N + K)), 종류/태그/의존/역의존 색인(`findByType`, `findByTag`, `findDependencies`, `findDependents`), 원자적 일괄 수정(`updateBatch`).
- **DependencyGraph**: 증분 역의존 캐시 무효화, `affectedAssets()`, `hasCycle()`, `revision()`.
- **Cache**: `MemoryCache` 에 `std::pmr::unsynchronized_pool_resource` 노드 풀 적용, `invalidateByPrefix()`, `CacheStats::hitRate()`.
- **Package**: 병렬 에셋 배치 빌더(결정론 100% 유지, `CancellationToken` 취소, `onProgress`, `memoryBudgetBytes`, 1 MiB 출력 버퍼), `PackageReader::readParallel()`, `listRemovedInDirectory()`, v0.1.0 `.tpack`/`.tmeta` 실제 바이너리 호환성 회귀 테스트.
- **Watcher**: Windows `ReadDirectoryChangesW` 네이티브 백엔드(`FileWatcherBackend::Auto/Native/Polling`, `activeBackend()`, 오버플로 안전 재검색, POSIX Polling 폴백).
- **Manager**: `AssetState::Cancelled`, `LoadPriority::Background`, `cancelIfUnused()`, `loadBatch()`, `progress()`, `maxQueuedRequests` 큐 상한, 우선순위 기아 방지, Axiontela `TaskPriority` 연동.
- **선택적 어댑터**: `Thesoryta::SerivexaAdapter` (Serivexa v0.2.0 — JSON 메타데이터 Import/Export, Sandbox `.meta` 마이그레이션, 필드 검증, 결정론적 메타데이터 해시).
- **CLI**: `query`, `dependencies` 명령 및 `pack` 옵션 (`--compression`, `--compression-level`, `--workers`, `--memory-budget`, `--progress`, `--verbose`, `--dry-run`).
- **문서**: `AGENTS.md`, `docs/SOURCE_MAP.md`, `docs/THREADING.md`, `docs/COMPATIBILITY.md`, `docs/roadmap/VERSION_ROADMAP.md`, `docs/performance/BENCHMARK_RESULTS.md`.

### 수정

- `packaging/consumer/ThesorytaDependency.cmake`: 중복 연결 가드 `TARGET Thesoryta::Base` → `TARGET Thesoryta::Core` 수정.

### 알려진 한계 (조건부 연기)

- LZ4 / Zstd 코덱(`Thesoryta::CodecLz4`, `CodecZstd`): 외부 라이브러리 미설치 및 외부 코드 다운로드 승인 정책에 따라 미포함 (코덱 ID 1/2 예약, 미등록 시 `Unsupported` 반환).
- GraphicsSDK / Sonoryta 어댑터: Axiontela v0.3.0 호환 릴리스 패키지 확보 후 후속 버전에서 구현.
- Linux `inotify` / macOS `FSEvents` 및 Linux/macOS 빌드 검증: Windows 단일 환경으로 미실행.

## [0.1.0] — 2026-12-10

### 추가

- **Core**: 128 비트 `AssetId` (사이드카 · 경로 · 이름 기반), `ContentHash` (SHA-256), `AssetTypeId`, `PackageId`,
  `SecurityLimits`, 넘침 검사 산술.
- **VFS**: 가상 경로 정규화 (탈출 · 예약 이름 · 잘못된 UTF-8 거절), 우선순위 마운트 · 별칭 · 합친 목록, `LocalFileProvider`
  (대소문자 강제 · 링크/정션 탈출 차단 · 원자적 쓰기), `MemoryFileProvider`, 스레드 안전 `RandomAccessFile`.
- **Registry**: 메타데이터 (이진 v1 · `.tmeta` 사이드카 v1 · 종류별 보기), 스레드 안전 `AssetRegistry` (트랜잭션 일괄 · 질의 ·
  중복 · 이벤트), 색인 파일, 병렬 폴더 훑기 (S1–S6), 형식 판별.
- **Dependency**: 의존 그래프, 위상 정렬 로드 순서, Tarjan 순환, 빠진 의존, 버전 어긋남 (모두 반복 알고리즘).
- **Cache**: 참조 인식 LRU/LFU 메모리 캐시 (TTL · 고정 · 예산), 캐시 키, 내용 주소 디스크 캐시 (원자적 · 검증 · 정리).
- **Package**: `.tpack` 1.0 — 청크 · 청크별 코덱 · SHA-256 (목차 · 청크 · 내용) · 중복 제거 · 결정적 빌드 · 원자적 쓰기 ·
  엄격한 리더 검증 · 부분 읽기 + 확인한 청크 캐시 · VFS 저장소 · 패치 (삭제 표시 · 의존) · `diffPackages` · 코덱 레지스트리.
- **Watcher**: 폴링 `FileWatcher` (debounce · 원자적 저장 · 이름 바꾸기 짝짓기 · 넘침 · 백그라운드 스레드).
- **Manager**: `AssetManager` — 타입 있는 강한/약한 핸들, (id, 타입) 중복 제거, 우선순위 · 동시 수 제한 비동기 로딩, 취소,
  `Required` 의존 우선 로딩 · 순환 검출, 메모리 예산 (LRU) · purge · pin, 소유자 스레드 이벤트, Hot Reload (실패 시 옛 객체
  유지 · 의존하는 에셋도 다시 읽기), `BinaryLoader` · `TextLoader`.
- **도구**: `thesoryta` CLI (scan · pack · unpack · inspect · verify · duplicates · diff · cache, `--json`, 종료 코드 0/1/2).
- 예제 3 개, 벤치마크, 시험 (단위 · 통합 · 보안 · 스트레스 · 결정적 퍼저 · CLI · 예제), 바이너리 패키지 · 소비자 시험 스크립트.

### 알려진 한계

docs/ROADMAP.md · docs/BENCHMARKS.md 분석 · docs/SECURITY.md 5장: LZ4/Zstd 없음, 서명 없음, 디코딩 로더 없음, 폴링 감시,
레지스트리 질의 색인 없음, Linux/macOS/ARM64 는 이 환경에서 빌드 · 실행하지 못함.
