# Thesoryta Version Roadmap (v0.1.0 → v1.0.0)

> 기준: `docs/ROADMAP.md` 와 동일한 상태를 유지한다.

## 완료된 버전

### v0.1.0 — 기반 구축 (2026-12-10)
- Core · VFS · Registry · Dependency · Cache · Package(`.tpack` 1.0) · Watcher(폴링) · Manager · CLI · 테스트/퍼저/패키징

### v0.2.0 — Asset Performance & Pipeline Enhancement (2026-12-16)
- **Axiontela v0.3.0** 의존성 업그레이드 (`Memory`, `Collections`, `Task`, `Threading` 연동)
- **Core**: `AssetLimits`, `MemoryBudget`, `LoadingBudget`
- **VFS**: `SmallVector` 후보 탐색, `mountRevision()`, **VFS Patch Overlay** (`hides` / `hiddenChildren` 삭제 표시 적용)
- **Registry**: 슬롯 기반 다중 색인 (`findByType`, `findByTag`, `findByPrefix`, `findDependencies`, `findDependents`, `updateBatch`)
- **Dependency**: 증분 역의존 캐시 무효화, `affectedAssets()`, `hasCycle()`, `revision()`
- **Cache**: `std::pmr::unsynchronized_pool_resource` 노드 풀, `invalidateByPrefix()`, `CacheStats::hitRate()`
- **Package**: 병렬 에셋 배치 빌더(결정론 100% 유지, 취소 토큰, 진행률, 메모리 예산, 1 MiB 출력 버퍼), `PackageReader::readParallel()`, v0.1.0 `.tpack`/`.tmeta` 회귀 픽스처
- **Watcher**: Windows `ReadDirectoryChangesW` 네이티브 백엔드 + 오버플로 안전 재검색 + Polling 폴백
- **Manager**: `AssetState::Cancelled`, `LoadPriority::Background`, `cancelIfUnused()`, `loadBatch()`, `progress()`, 큐 상한, 기아 방지, Axiontela `TaskPriority` 연동
- **선택적 어댑터**: `Thesoryta::SerivexaAdapter` (Serivexa v0.2.0 — JSON 메타데이터 Import/Export, Sandbox `.meta` 마이그레이션, 결정론적 해시)
- **CLI**: `query`, `dependencies` 명령 및 `pack` 옵션 (`--compression`, `--compression-level`, `--workers`, `--memory-budget`, `--progress`, `--verbose`, `--dry-run`)
- **조건부 연기 항목**:
  - `Thesoryta::CodecLz4` / `Thesoryta::CodecZstd`: 외부 LZ4/Zstd 라이브러리 미설치 및 외부 코드 다운로드 승인 정책에 따라 미포함 (코덱 ID 1/2 예약 및 Unsupported 처리 완비)
  - `Thesoryta::GraphicsAdapter` / `Thesoryta::AudioAdapter`: GraphicsSDK · Sonoryta 의 Axiontela v0.3.0 호환 릴리스 패키지 확보 후 구현
  - Linux `inotify` / macOS `FSEvents`: Windows 단일 개발 환경에서 실행 검증 불가로 POSIX Polling 폴백 유지

## 향후 계획

- **v0.3.0 — Asset Distribution**: Ed25519 패키지 서명 · 공개키 관리 · Content-defined Chunking(CDC) · 증분/델타 패치 · Asset Import Pipeline
- **v0.4.0 — Advanced Streaming**: 청크 스트리밍 · Progressive Loading · Memory-mapped File · Zero-copy `FileView` · Read-ahead · Prefetch
- **v0.5.0 — Remote Asset**: 선택적 Nexoryta 어댑터 기반 HTTP/HTTPS 원격 에셋 · Range Request · 이어받기 · 오프라인 캐시
- **v0.6.0 — Asset Lifecycle**: Asset Bundle/Group/Collection · 번들 단위 로드/언로드 · 의존 인식 언로드
- **v0.7.0 — Advanced Cache**: 다계층 캐시(Memory/Disk/Remote) · 적응형 정책 · 승격/강등 · 캐시 압축
- **v0.8.0 — Asset Processing**: Asset Processor/Importer/Exporter · 병렬 빌드 그래프 · 플랫폼별 에셋 빌드 · 아티팩트 캐시
- **v0.9.0 — Advanced Performance**: SIMD 해싱(Axiontela SHA-NI 연계) · 배치 I/O · 캐시 지역성 · 락 경합 최적화
- **v0.10.0 — Native Interoperability**: C 호환 Opaque API · ABI 버전 조회 · Nova/C#/Python/Rust FFI 바인딩 예제
- **v0.11.0+ — Stabilization & v1.0.0 — Stable Release**: API/ABI 동결 · 크로스 플랫폼 매트릭스 검증 · 장기 안정성 · 보안 감사
