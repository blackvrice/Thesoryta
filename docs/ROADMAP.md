# 로드맵

세부 버전별 로드맵은 [docs/roadmap/VERSION_ROADMAP.md](roadmap/VERSION_ROADMAP.md) 를 단일 기준으로 관리한다.

## 완료
- **v0.1.0**: Core · VFS · Registry · Dependency · Cache · Package(`.tpack` 1.0) · Watcher(폴링) · Manager · CLI · 테스트/퍼저/패키징.
- **v0.2.0**: Axiontela v0.3.0 업그레이드 · VFS Patch Overlay · AssetRegistry 다중 색인 · DependencyGraph 증분 캐시 · 병렬 PackageBuilder 파이프라인 · `PackageReader::readParallel` · MemoryCache 풀 할당기 · Async AssetManager 개선(`Cancelled`, `Background`, 기아 방지, 큐 상한, `loadBatch`, `progress`) · Windows `ReadDirectoryChangesW` 네이티브 감시 · 선택적 `Thesoryta::SerivexaAdapter` · CLI `query`/`dependencies` 및 `pack` 확장.
  - 조건부 연기: LZ4/Zstd 코덱(외부 라이브러리 도입 승인 필요), GraphicsSDK/Sonoryta 어댑터(Axiontela v0.3.0 호환 패키지 필요), Linux/macOS 네이티브 감시(플랫폼 실행 검증 필요).

## 예정
- **v0.3.0**: Ed25519 패키지 서명 · Content-defined Chunking(CDC) · 증분/델타 패치 · Import Pipeline
- **v0.4.0**: 청크 스트리밍 · Progressive Loading · Memory-mapped File · Zero-copy `FileView`
- **v0.5.0**: 원격 에셋 (선택적 Nexoryta 어댑터)
- **v0.6.0–v0.10.0**: Asset Bundle · 다계층 캐시 · Asset Processing · SIMD 최적화 · C/FFI Interop
- **v1.0.0**: API/ABI 안정화 및 정식 릴리스
