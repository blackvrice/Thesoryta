# Threading & Concurrency Policy — Thesoryta v0.2.0

Thesoryta 는 전용 범용 스레드 풀을 중복 구현하지 않으며, **Axiontela v0.3.0 `JobSystem` / `JobGroup` / `TaskPriority` / `CancellationToken`** 을 사용한다.

## 1. 모듈별 스레드 안전성 계약

| 모듈 / 클래스 | 동시 읽기 | 동시 쓰기 | 잠금 전략 | 비고 |
|---|---|---|---|---|
| `VirtualFileSystem` | 안전 | 안전 | `std::shared_mutex` | I/O 는 `shared_ptr<IFileProvider>` 획득 후 잠금 밖에서 수행 |
| `LocalFileProvider` / `MemoryFileProvider` / `PackageFileProvider` | 안전 | 안전(지원 시) | 구현별 | `RandomAccessFile` 은 `OVERLAPPED` / `pread` 무잠금 병렬 읽기 |
| `AssetRegistry` | 안전 | 안전 | `std::shared_mutex` | 이벤트 콜백은 내부 잠금 해제 후 호출 (재진입 교착 방지) |
| `DependencyGraph` | 안전 | 안전 | `std::shared_mutex` + 캐시 `std::mutex` | 읽기 중 증분 캐시 갱신 안전 |
| `MemoryCache` | 안전 | 안전 | `std::mutex` | `onEvict` 콜백은 잠금 밖에서 호출 |
| `DiskCache` | 안전 | 안전 | 임시 파일 + 원자적 이름 변경 | 다중 스레드/프로세스 동시 쓰기 안전 |
| `PackageReader` | 안전 | 읽기 전용 | 청크 캐시만 `std::mutex` | `readParallel()` 은 `JobSystem` 으로 멀티 청크 병렬 읽기·검증 |
| `PackageBuilder` | 단일 스레드 | 단일 스레드 | 내부 배치 병렬(`parallelFor`) | 커밋·파일 쓰기는 정렬된 결정론적 순서로 호출 스레드에서 수행 |
| `FileWatcher` | 안전 | 백그라운드 1 스레드 | `m_pollMutex`, `m_queueMutex` | `takeChanges()` / `stop()` 아무 스레드 안전, `onChanges` 는 감시 스레드에서 호출 |
| `AssetManager` | `load`/`cancel`/`pin`/`stats`/`progress` 아무 스레드 | `update`/`waitIdle`/`purge`/`reload` 소유자 스레드 | `m_mutex`, `m_completionMutex` | 이벤트 콜백은 `update()` 안에서 소유자 스레드에서만 실행 |

## 2. 비동기 로딩 · 우선순위 · 기아 방지 · 취소

- **우선순위 매핑 (`LoadPriority` → `axiontela::TaskPriority`)**:
  - `Critical`, `High` → `TaskPriority::High`
  - `Normal` → `TaskPriority::Normal`
  - `Low`, `Background` → `TaskPriority::Low`
- **기아 방지 (Starvation Prevention)**: `High`/`Critical` 요청이 연속 8회 선택되면 대기열에서 가장 오래된 요청(가장 작은 시퀀스 번호) 1건을 우선 실행한다.
- **요청 병합 (Coalescing)**: 동일한 `(AssetId, std::type_index)` 요청은 단일 슬롯으로 병합된다.
- **공유 취소 안전성**:
  - `cancel(id)` 는 슬롯을 즉시 `AssetState::Cancelled` 로 전환하고 진행 중인 작업 결과를 폐기한다.
  - `cancelIfUnused(id)` 는 다른 강한 핸들이 공유 참조 중(`strong > 1`)이면 취소하지 않는다.
- **우아한 종료**: `AssetManager::~AssetManager()` 는 대기열을 비우고 진행 중인 요청에 취소 플래그를 세운 뒤 `JobGroup::wait()` 로 모든 워커가 끝날 때까지 기다린다 (Use-After-Free 방지).

## 3. Hot Reload 스레드 및 수명 규칙

- `FileWatcher` 백그라운드 스레드(Windows `ReadDirectoryChangesW` 또는 폴링)는 변경 이벤트를 내부 큐에만 적재한다.
- `AssetManager::update()` 가 소유자 스레드에서 변경 이벤트를 꺼내 `Reloading` 상태로 전환하고 비동기 재로딩을 시작한다.
- 기존 `AssetHandle<T>::get()` 이 반환한 `std::shared_ptr<const T>` 는 Hot Reload 완료 후에도 호출자가 참조를 놓을 때까지 안전하게 유지된다.
- 재로딩이 실패하면 기존 `object` 를 유지하고 상태를 `Ready` 로 복구하며 `AssetEventKind::ReloadFailed` 이벤트를 발행한다.
