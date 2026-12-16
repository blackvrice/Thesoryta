# 옮기기

## 1. Sandbox (Genesyra) 에셋 코드에서

Sandbox 저장소는 이 작업에서 바꾸지 않았다. 아래는 Genesyra 가 Thesoryta 로 옮길 때의 길이다 (통합 PR 은 Sandbox 쪽 일).

| Sandbox | Thesoryta | 할 일 |
|---|---|---|
| `<원본>.meta` JSON (`id` 128 비트 hex) | `<원본>.tmeta` 텍스트, 같은 id 표기 | 옮기는 동안은 `ScanOptions::externalSidecar` 에 Serivexa 로 `.meta` 를 읽는 함수를 넘기고 `extraSidecarSuffixes = {".meta"}`. id 가 그대로라 `"asset:<id>"` 참조가 유지된다. 그다음 `writeSidecar` 로 `.tmeta` 를 쓰고 `.meta` 를 지운다 |
| `render/asset/AssetId` (경로 FNV-1a 64, 소문자) | `AssetId` (128 비트) | 64 비트 경로 id 를 저장한 데이터 (월드 · 세이브) 가 있으면 변환 표가 필요하다: 옛 id → 경로 → 사이드카 id. 경로 소문자 접기는 없다 — 대소문자가 다른 참조는 `LocalFileProvider` 가 `NotFound` 로 알린다 |
| AssetDatabase 훑기 A1–A5 | `scanDirectory` S1–S6 | 의미가 넓어졌다 (docs/ARCHITECTURE.md 6장) |
| `.sbpkg` (`GamePackage`) | `.tpack` | 형식이 다르다 — 원본 폴더에서 `thesoryta pack` 으로 새로 만든다. `.sbpkg` 를 읽는 어댑터는 계획에 없다 |
| `render/asset/AssetManager` 스프라이트 디코딩 · 업로드 | `IAssetLoader` (사용자 · GraphicsSDK 어댑터) | 디코딩 · GPU 업로드 예산은 로더 쪽에 남는다. 관리자는 Worker 에서 `load` 를 부르고 `update()` 에서 결과를 반영한다 |
| `reloadSpriteFile` (앱이 호출) | `FileWatcher` + `setHotReloadSource` | 실패 시 옛 객체 유지, `ReloadFailed` 이벤트 |
| 월드 해시에서 에셋 제외 | 그대로 | Thesoryta 는 시뮬레이션 해시에 관여하지 않는다 |

## 2. 버전 사이

### 0.1.0 → 0.2.0

- **필수 의존성**: `Axiontela 0.1.0` → **`Axiontela 0.3.0`** (ABI `thesoryta::abi_v0_1` → `thesoryta::abi_v0_2`, 전체 재빌드 필요).
- **`AssetState::Cancelled` 추가**: `AssetManager::cancel()` / `cancelIfUnused()` 호출 시 슬롯 상태가 `Unloaded` 대신 `AssetState::Cancelled` 로 전환된다. `h.cancelled()` 로 확인할 수 있으며, 재요청(`load()`) 시 자동으로 `Queued` 로 다시 진입한다.
- **`LoadPriority::Background` 추가**: `Background(0) < Low(1) < Normal(2) < High(3) < Critical(4)` 순으로 우선순위가 확장되었다.
- **`IFileProvider` 가상 메서드 확장**: 패치 오버레이 삭제 표시 지원을 위해 `hides(relative)` / `hiddenChildren(relativeDir)` 기본 구현이 추가되었다. 커스텀 프로바이더는 재컴파일만 하면 된다.
- **`.tpack` 1.0 · `.tmeta` v1**: 완전 하위 호환 (기존 파일 변환 불필요).
- **선택적 Serivexa 어댑터**: `THESORYTA_BUILD_SERIVEXA_ADAPTER=ON` 으로 `Thesoryta::SerivexaAdapter` 를 연결하면 `serivexa_adapter::importMetadataJson()` 으로 Sandbox `.meta` 파일을 자동 마이그레이션할 수 있다.

### 0.1.0

첫 버전 — 옮길 것 없음. 0.x 동안 공개 API 는 MINOR 에서 바뀔 수 있고 (ABI 네임스페이스 `abi_v0_<minor>` 가 바뀌어 섞인
빌드는 링크 오류로 드러난다), 바뀌면 여기에 옛 → 새 대응을 적는다. `.tpack` 형식 1.0 · `.tmeta` v1 · 색인 스키마 1 은 형식
버전으로 따로 관리한다 (docs/PACKAGE-FORMAT.md 9장).
