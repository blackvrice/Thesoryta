# Thesoryta 설계

## 1. 목표와 경계

Thesoryta 는 "파일이 어디에 있든 (폴더 · 패키지 · 메모리) 같은 가상 경로로 찾고, 같은 id 로 등록하고, 같은 방식으로
읽어 실행용 객체로 만들고, 바뀌면 다시 읽는" 일을 맡는다. 다음은 맡지 않는다.

- 형식 디코딩 (이미지 · 오디오 · 모델 · 폰트) — 로더 인터페이스로 사용자 · 어댑터에 맡긴다.
- GPU 업로드 · 오디오 장치 · ECS · 네트워크 — Core 는 이것 없이 동작해야 한다 (요구사항). 연결은 어댑터 (8장).
- 암호 알고리즘 — 직접 만들지 않는다. SHA-256 은 Axiontela `utility/Sha256` 를 쓴다.

## 2. 모듈 그래프

```
            ┌──────────── Manager ────────────┐
            │      │       │      │     │     │
         Package  Dependency Cache Watcher    │
            │      │                          │
         Registry ─┘                          │
            │                                 │
           VFS                                │
            │                                 │
           Core ──────────────────────────────┘
            │
        Axiontela (Base · Utility · IO · Text · Serialization · Task · Threading · Diagnostics)
```

정확한 표: `cmake/ThesorytaModuleGraph.cmake` (모듈 · Axiontela 구성 요소). 순환은 없다 — CMake 가 위상 순서를
강제하고, `tools/check_module_deps.cmake` (ctest `ModuleDependencies`) 가 `#include` 가 그래프를 지키는지 검사한다.
모듈마다 따로 링크할 수 있다 (`Thesoryta::VFS` 만 쓰는 도구는 Registry · Package 를 끌어오지 않는다).

## 3. 공통 규칙

- **오류**: 실패할 수 있는 공개 함수는 `Result<T> = std::expected<T, axiontela::Error>`. 예외를 밖으로 내보내지 않는다
  (사용자 로더가 던진 예외도 관리자가 잡아 `Failed` 로 바꾼다).
- **ABI**: 모든 공개 이름은 `thesoryta::inline abi_v0_1` 안에 있다 — 0.x 의 MINOR 가 다른 빌드를 섞으면 링크 오류가 난다.
- **한계**: 신뢰할 수 없는 입력을 읽는 곳은 모두 `SecurityLimits` (파일 · 패키지 · 압축 해제 · 목차 · 경로 · 의존 깊이 …)
  를 받는다 (docs/SECURITY.md).
- **스레드**: 헤더마다 "스레드 안전" 절이 있다. 요약은 docs/API.md.
- **결정성**: 패키지 빌드 · 색인 · 훑기 결과는 같은 입력이면 같은 바이트다 (시각 · 해시 표 순서를 넣지 않는다).

## 4. 식별자

| 이름 | 크기 | 만드는 법 | 용도 |
|---|---|---|---|
| `AssetId` | 128 비트 | 사이드카의 무작위 id, 없으면 `SHA-256("thesoryta.asset.path\0" + 가상 경로)` 앞 128 비트 | 에셋의 안정 이름. 경로가 바뀌어도 사이드카 id 는 유지 |
| `ContentHash` | SHA-256 | 바이트 | 무결성 · 중복 제거 · 캐시 키 |
| `AssetTypeId` | 64 비트 | `typeName` 의 FNV-1a (constexpr) | 빠른 종류 비교 |
| `PackageId` | 128 비트 | 패키지 이름의 해시 (또는 지정) | 패키지 의존 |

128 비트 id 의 16 진 표기 (32 글자) 는 Sandbox `.meta` 의 `"id"` 와 같은 모양이다 — 옮겨 올 때 id 를 그대로 쓴다
(docs/MIGRATION.md).

## 5. VFS

### 5.1 가상 경로

`scheme://a/b/c`. 정규화 규칙 (모든 OS 에서 같은 결과): `\` → `/`, 빈 단계 · `.` 제거, `..` 는 앞 단계를 지우고
루트 위로 가면 오류, 제어 문자 · `: * ? " < > |` 거절, 단계 끝 `.` · 공백 거절, Windows 예약 장치 이름 (CON · NUL ·
COM1 …, 확장자가 붙어도) 거절, 엄격한 UTF-8, 길이 · 깊이 한계. 대소문자를 구분한다.

### 5.2 마운트

`mount(mountPoint, provider, {priority, readOnly})`. 읽기 충돌 규칙: priority 큰 것 → 마운트 지점이 긴 것 → 나중에
마운트한 것. `NotFound` 만 다음 마운트로 넘어간다 — 권한 · 입출력 오류가 아래 층의 다른 파일로 조용히 바뀌지 않게.
별칭 (`tex://` → `assets://textures`) 은 최대 8 단계. 목록 (`list`) 은 겹친 마운트를 합친다.

### 5.3 저장소

- `LocalFileProvider`: 기본 읽기 전용. **대소문자 강제** — 대소문자를 구분하지 않는 파일 시스템 (Windows · macOS 기본)
  에서도 `Hero.png` 와 `hero.png` 를 다르게 본다 (Linux 배포에서야 드러나는 버그 방지). **링크 탈출 차단** — 연 핸들의
  실제 경로 (`GetFinalPathNameByHandleW` · `F_GETPATH` · `/proc/self/fd`) 가 루트 안인지 확인한다 (경로 문자열 검사만으로는
  심볼릭 링크 · 정션을 막을 수 없다). 쓰기는 원자적 (임시 파일 + 이름 바꾸기).
- `MemoryFileProvider`: 테스트 · 생성 데이터 · 임베디드 리소스. 열린 파일은 스냅숏.
- `PackageFileProvider` (Package 모듈): `.tpack` 을 마운트. `readAt` 은 그 범위의 청크만 읽고 확인한다.

### 5.4 한계

유니코드 정규화 (NFC/NFD) 를 하지 않는다 — macOS 에서 만든 NFD 이름은 다른 OS 의 NFC 이름과 다른 경로다. 훑기 경고로
알리는 것은 [계획].

## 6. 레지스트리 · 메타데이터

`AssetMetadata`: id · 이름 · 종류 · 원본 · 가상 경로 · 내용 해시 · 크기 · 시각 · 버전 · 가져오기 (importer · 버전 · 설정)
· 의존 (`Required` / `Optional` / `Soft`, 기대 해시) · 태그 · 작성자 · 라이선스 · 압축 · 플랫폼 · 사용자 속성
(bool · i64 · f64 · string · bytes). 종류별 보기 (`ImageMetadata` · `AudioMetadata` · `ModelMetadata`) 는 약속된 속성 키
(`image.width` …) 를 읽고 쓴다 — 구조체를 늘리지 않고 확장한다.

`AssetRegistry`: 읽기-쓰기 잠금 (`shared_mutex`). id · 경로 · 이름 · 해시 색인. 일괄 추가 · 삭제는 트랜잭션 (하나라도
실패하면 아무것도 바뀌지 않음). 이벤트는 잠금 밖에서 보낸다 (구독자가 레지스트리를 다시 불러도 교착 없음).

`scanDirectory`: 폴더 → 메타데이터. 사이드카 (`<원본>.tmeta`) 가 있으면 그 id, 없으면 경로 id + `unidentified` 목록.
`assignSidecarIds` 가 새 id 사이드카를 쓴다. 문제는 코드로 보고한다: S1 깨진 사이드카 (경고), S2 사이드카 없음 — 경로 id
사용 (경고), S3 같은 id 를 내용이 다른 파일들이 씀 (오류), S4 원본 없는 사이드카 (경고), S5 건너뛴 항목 — 링크 · 너무 깊은
폴더 · 이식할 수 없는 이름 · 읽기 실패 (경고), S6 같은 id · 같은 내용의 복사본 (정보). `externalSidecar` 훅으로 다른 형식
(Sandbox `.meta`) 을 읽는다.

## 7. 패키지

docs/PACKAGE-FORMAT.md. 요점: 머리 128 B · 데이터 (청크) · 목차. 에셋 = 청크 목록, 청크마다 따로 압축 · SHA-256.
열기는 머리 + 목차만 읽고 모든 오프셋 · 크기 · 개수를 검증한다. 같은 청크는 한 번만 저장한다 (중복 제거). 패치 크기 =
새 패키지에서 옛 패키지에 없는 청크의 합 (`diffPackages`). 부분 읽기는 그 범위의 청크만 확인한다 + 확인한 청크의 작은 캐시.

## 8. 관리자

```
load<T>(path|id) ─► 슬롯 (id, T) 찾기/만들기 ─► 대기열 (우선순위, 순번)
update():  완료 반영 ─► Hot Reload 변경 ─► 의존 확인 · 로드 시작 (≤ maxConcurrentLoads) ─► 예산 정리 ─► 이벤트
Worker:    VFS readAll ─► loader.load(context) ─► 완료 큐
```

- 슬롯 상태: `Unloaded → Queued → Loading → Ready | Failed`, `Ready → Reloading → Ready`.
- 같은 (id, 타입) 요청은 한 슬롯 (중복 제거). 대기 중에 더 높은 우선순위가 오면 순서를 올린다.
- 취소: 대기 중이면 빼고, 진행 중이면 세대 (generation) 를 올려 결과를 버린다.
- 의존: 레지스트리 메타데이터의 `Required` 의존을 그 종류의 기본 로더로 먼저 로드하고, 의존하는 쪽이 강한 참조로 잡는다.
  순환 · 빠진 의존은 `Failed`.
- 핸들: `AssetHandle<T>` 는 슬롯의 강한 참조 수를 올린다. `get()` 은 `shared_ptr` — 이미 받은 객체는 Hot Reload 로
  바뀌어도 살아 있다 (다른 스레드가 쓰는 중에 바꿔도 안전).
- 메모리: 로더가 알려 준 크기의 합. 예산을 넘으면 잡지 않은 · 고정 (pin) 하지 않은 것을 오래 안 쓴 순서로 내린다.
- 이벤트: `update()` 안에서만 보낸다 — 게임 루프 스레드에서 처리할 수 있다.
- Hot Reload: `FileWatcher` 변경 → 경로가 같은 슬롯을 다시 읽는다. 실패하면 옛 객체 유지 + `ReloadFailed`. 다시 읽은
  에셋을 `Required` 로 쓰는 로드된 에셋도 다시 읽는다.

### 8.1 어댑터 (선택 SDK)

Core 는 GPU · 오디오 · ECS · 네트워크를 모른다. 연결은 `IAssetLoader` · `IFileProvider` · `SidecarReader` 를 구현한
별도 대상으로 한다 (이 저장소 v0.1 에는 아직 없다 — docs/ROADMAP.md, docs/DEPENDENCIES.md).

| SDK | 연결 지점 |
|---|---|
| GraphicsSDK (`gfx`) | 텍스처 · 셰이더 로더 (`IAssetLoader` → GPU 리소스), 업로드 예산은 로더 쪽 |
| Sonoryta | 오디오 클립 로더 (WAV 디코딩은 Sonoryta 가 가진다) |
| Cytoryta | 에셋 핸들 컴포넌트 · 프리팹 (ECS 쪽 어댑터) |
| Serivexa | Sandbox `.meta` JSON 사이드카 읽기 (`SidecarReader`), JSON 메타데이터 내보내기 |
| Nexoryta | 원격 저장소 (`IFileProvider`) · 패치 내려받기 |
| Dynamoryta | 충돌 모양 데이터 로더 (Dynamoryta 가 빌드되는 상태가 된 뒤) |

## 9. 저장소 분석 (v0.1 시작 시점)

분석 기준: 각 저장소의 `origin/master` (Sandbox 는 `93462a8`). Sandbox 저장소는 읽기만 했고 바꾸지 않았다.

### 9.1 Sandbox (Genesyra) 에 실제로 있는 에셋 코드

| 위치 | 하는 일 | 관찰 |
|---|---|---|
| `render/asset/AssetId.hpp` | 정규화 · 소문자화한 경로의 FNV-1a 64 비트 | 경로가 바뀌면 id 가 바뀐다. 64 비트 · 대소문자 접기 |
| `core/asset/AssetDatabase` | `<원본>.meta` JSON 사이드카 (`id` 128 비트 무작위 hex, `importer` `"image@1"`, `settings`, labels), 훑기 문제 A1–A5, 가져오기, 한계 (64 MiB, 16384 개) | 안정 id 의 출발점. JSON 은 Serivexa 로 다룬다 |
| `core/asset/AssetRefs` · `AssetGroups` | 이동 · 삭제 · 휴지통, `"asset:<id>"` 참조, 묶음 | 편집기 기능 — SDK 범위 밖 (참조 형식만 존중) |
| `render/asset/AssetManager` | 스프라이트 아틀라스, Worker 디코딩, 업로드 예산, `reloadSpriteFile` | 렌더러에 묶여 있다. 파일 감시는 앱이 직접 (네이티브 감시 없음) |
| `core/package/GamePackage` | `.sbpkg`: 매직 `"SBXPKG\0\n"`, JSON 색인, 파일별 SHA-256, 다이제스트, 형식 1–3 | 압축 · 흘려 읽기 · 부분 읽기 · 중복 제거 없음. 파일 전체를 메모리에 |
| `docs/26-ASSET-PIPELINE.md` (ADR-0090) | 위 파이프라인 설명 | 월드 해시는 에셋을 제외한다 (표시 전용) |

### 9.2 가져온 것 (추출)

- 사이드카 안정 id 개념과 그 표기 (32 글자 hex) — `.tmeta` 와 Sandbox `.meta` 가 같은 id 를 쓴다.
- 훑기 문제 보고 방식 (A1–A5 → S1–S6 으로 넓힘), 한계를 두는 습관.
- 파일별 SHA-256 무결성 · 패키지 다이제스트 개념.
- Worker 에서 디코딩하고 소유자 스레드에서 반영하는 흐름 (관리자의 `update()`).

### 9.3 개선한 것

| Sandbox | Thesoryta |
|---|---|
| 64 비트 경로 FNV id, 소문자 접기 | 128 비트, 사이드카 id 우선, 경로 id 는 SHA-256 기반 · 대소문자 보존 + 저장소가 대소문자 강제 |
| `.sbpkg` 전체를 메모리로, JSON 색인 | 청크 · 부분 읽기 · 이진 목차 · 모든 필드 검증 · 청크 중복 제거 · 코덱 레지스트리 · 패치 diff |
| 렌더러에 묶인 AssetManager | 타입 없는 코어 + 로더 인터페이스, 의존 순서, 우선순위, 취소, 예산, 이벤트 |
| 앱이 직접 하는 Hot Reload | 이식 가능한 FileWatcher (debounce · 원자적 저장 · 이름 바꾸기 · 넘침) + 관리자 연결, 실패 시 옛 객체 유지 |
| 경로 문자열 검사 | 연 핸들의 실제 경로로 링크 · 정션 탈출 차단, Windows 예약 이름 · 후행 점 거절 |

### 9.4 새로 만든 것

VFS (마운트 · 우선순위 · 별칭 · 합친 목록), 의존 그래프 (Tarjan · 위상 정렬 · 버전 검사), 메모리 캐시 (LRU/LFU · TTL ·
참조 인식), 내용 주소 디스크 캐시와 캐시 키, 색인 파일, 형식 판별, CLI, 벤치마크, 퍼저.

### 9.5 다른 SDK

- **Axiontela** — 필수 의존. 다시 만들지 않고 쓴다 (docs/DEPENDENCIES.md).
- **Serivexa** (직렬화) · **Nexoryta** (네트워크) · **Cytoryta** (ECS) · **Sonoryta** (오디오) · **GraphicsSDK** ·
  **Graphics UI** · **Dynamoryta** (물리, 분석 시점에 아직 빌드되지 않는 뼈대) — 모두 선택. Thesoryta 코어는 어느 것에도
  의존하지 않으며, 어댑터는 v0.2 이후 (8.1).
