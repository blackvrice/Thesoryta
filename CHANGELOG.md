# Changelog

형식: [Keep a Changelog](https://keepachangelog.com/), 버전: [SemVer](https://semver.org/) (0.x 동안 MINOR 는 호환을 깰 수 있다).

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
