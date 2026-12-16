# 의존성

## 1. 필수: Axiontela 0.3.0

받는 법: `axiontela.lock.json` (버전 · 플랫폼별 아카이브 · SHA-256) + `cmake/AxiontelaDependency.cmake`.

| 모드 | 동작 |
|---|---|
| `PACKAGE` (기본) | 잠금 파일의 바이너리 패키지를 받아 SHA-256 을 확인하고 캐시 (`%LOCALAPPDATA%/axiontela/cache`, `~/.cache/axiontela`) |
| `SYSTEM` | `find_package(Axiontela 0.3.0 EXACT)` — 이미 설치된 것 (공개 릴리스 URL 확정 전 로컬 검증용) |
| `SOURCE` | 옆 폴더의 Axiontela 소스를 하위 프로젝트로 (Axiontela 개발용 — 패키지를 만들 때는 거절) |

Axiontela 의 개발 브랜치나 내부 헤더에 의존하지 않는다 — 공개 헤더와 릴리스 패키지만.

### 1.1 쓰는 기능

| Axiontela 모듈 | 쓰는 것 | Thesoryta 모듈 |
|---|---|---|
| Base | `Error` · `ErrorCode` · `Result` · 정수 타입 | 전부 |
| Utility | `Sha256` · `Fnv1a` · `Uuid` (무작위 id) | Core, Registry, Cache, Package |
| IO | `readFile` · `writeFileAtomic` · `createDirectories` · `displayPath` | VFS, Registry, Cache, Package, Watcher |
| Serialization | `ByteWriter` · `ByteReader` (LEB128 · 리틀 엔디언) | Registry, Package |
| Task | `JobSystem` · `JobGroup` · `parallelFor` | Registry, Package, Manager |
| Text · Threading · Diagnostics | 그래프에 선언돼 링크만 된다 — v0.1 코드는 쓰지 않는다 (v0.2 에서 그래프에서 뺄지 정한다) | VFS · Watcher · Manager |

Thesoryta 가 다시 만들지 않은 것: 오류 타입, SHA-256, 직렬화 스트림, 작업 시스템, 원자적 파일 쓰기.

### 1.2 Axiontela 에 있으면 좋을 확장 (Thesoryta 가 임시로 가진 것)

| 기능 | 지금 | 제안 |
|---|---|---|
| UTF-8 검사 | `thesoryta::isValidUtf8` (VirtualPath.cpp) | `axiontela::text::isValidUtf8` — 여러 SDK 가 필요 |
| 위치 지정 파일 읽기 | `thesoryta::RandomAccessFile` (ReadFile+OVERLAPPED / pread, 실제 경로 조회) | `axiontela::io::RandomAccessFile` |
| 하드웨어 SHA-256 | 소프트웨어 SHA-256 ≈ 400 MiB/s 가 패키지 읽기 · 빌드의 상한 (docs/BENCHMARKS.md) | SHA-NI · ARMv8 Crypto 경로 |
| 흘려 쓰는 원자적 파일 | 빌더가 `ofstream` + 이름 바꾸기를 직접 | `writeFileAtomic` 의 스트림 버전 (fsync 선택 포함) |
| 파일 감시 | 폴링 (`FileWatcher`) | 운영체제 알림 백엔드 (`ReadDirectoryChangesW` · inotify · FSEvents) |

이 확장들은 Axiontela 저장소의 일이다 — Thesoryta 에서 바꾸지 않았다.

## 2. 선택 SDK (코어는 의존하지 않음)

docs/ARCHITECTURE.md 8.1. v0.1 에는 어댑터가 없다. 어댑터는 별도 CMake 대상 (`Thesoryta::<Sdk>Adapter`) 으로, 그 SDK 의
**릴리스 패키지** 에만 의존하게 만든다. 코어 → 어댑터 방향 의존은 없다 (순환 금지).

## 3. 시험 · 도구 전용

| 이름 | 용도 | 라이선스 |
|---|---|---|
| doctest 2.x (`tests/third_party/doctest`) | 단위 시험 | MIT |

THIRD_PARTY_NOTICES.md 참조. 압축 라이브러리 (LZ4 · Zstd) 는 v0.1 에 들어 있지 않다 — 이 개발 환경에 없었고, 외부 코드를
내려받는 것은 사용자 승인 사항이라 넣지 않았다. 코덱 인터페이스로 붙인다 (docs/ROADMAP.md).
