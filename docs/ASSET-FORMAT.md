# 에셋 식별 · 메타데이터 형식

## 1. 에셋 id

- 128 비트. 표기: 소문자 16 진 32 글자 (`AssetId::toString` / `parse`, 대문자도 읽는다). Sandbox `.meta` 의 `"id"` 와 같은 모양.
- 사이드카가 있으면 사이드카의 id — 파일을 옮기거나 이름을 바꿔도 유지된다 (사이드카도 같이 옮기는 한).
- 없으면 경로 id: `SHA-256("thesoryta.asset.path" + "\0" + 정규화한 가상 경로)` 의 앞 16 바이트 (big-endian 으로 hi, lo).
  같은 가상 경로는 어느 기계 · 실행에서도 같은 id. 경로가 바뀌면 id 도 바뀐다.
- 파생 · 하위 에셋: `AssetId::fromName(이름공간, 이름)` (예: `"model.glb#mesh0"`).

## 2. 메타데이터 필드

| 필드 | 타입 | 설명 |
|---|---|---|
| id | AssetId | 필수, nil 아님 |
| name | string | 표시 이름 |
| typeName | string | `texture` · `audio` · `model` · `text` · `json` · `shader` · 사용자 종류 (`mygame.dialogue`) |
| sourcePath | string | 원본 파일 (프로젝트 상대 또는 OS 경로) |
| virtualPath | string | 정규화한 가상 경로 |
| contentHash | SHA-256 | 원본 바이트 |
| fileSize | u64 | |
| createdNs · modifiedNs · importedNs | i64 | 유닉스 시간 ns (모르면 0). 캐시 유효성에는 쓰지 않는다 (내용 해시를 쓴다) |
| version | AssetVersion | 에셋 자체 버전 |
| importer · importerVersion · importSettings | string · u32 · string | 가져오기 단계 — 캐시 키에 들어간다 |
| dependencies | [{id, kind, expectedHash}] | kind: `required` (먼저 로드) · `optional` · `soft` (참조만). expectedHash 가 0 이 아니면 의존 버전 검사 |
| tags | [string] | `[a-z0-9_.-]` 1–64 글자, 정렬 · 중복 제거 (`normalize`) |
| author · license · compression · platform | string | license 는 SPDX 식 권장. platform "" = 모든 플랫폼 |
| properties | key → bool · i64 · f64 · string · bytes | 종류별 확장 |

검증 (`validateMetadata`): id 유효, typeName 1–128 바이트, 태그 규칙, 태그 수 ≤ `maxTags`, 의존 수 ≤ `maxDependenciesPerAsset`, 자기 자신 의존 금지,
속성 키가 비어 있지 않음, 속성 크기 합 ≤ `maxPropertyBytes`.

### 2.1 약속된 속성 키

| 보기 | 키 |
|---|---|
| ImageMetadata | `image.width` · `image.height` · `image.channels` (i) · `image.pixel_format` · `image.color_space` · `image.alpha_mode` (s) · `image.mip_count` (i) |
| AudioMetadata | `audio.sample_rate` · `audio.channels` · `audio.bitrate` (i) · `audio.duration` (f, 초) · `audio.codec` (s) |
| ModelMetadata | `model.vertex_count` · `model.index_count` · `model.mesh_count` · `model.material_count` · `model.bone_count` (i) · `model.bounds_min_x/y/z` · `model.bounds_max_x/y/z` · `model.unit_scale` (f) · `model.coordinate_system` (s) |
| 그 밖 | `shader.stage` · `document.type` · `video.duration` · `dataset.schema` · `ai.architecture` |

보기 구조체: `include/thesoryta/registry/Metadata.hpp` (`readFrom` · `writeTo`, 기본값인 필드는 쓰지 않는다). 속성은 메타데이터일 뿐 — 그 형식을 디코딩할 수
있다는 뜻이 아니다.

## 3. 사이드카 `.tmeta` (텍스트, v1)

원본 옆 `<원본 파일 이름>.tmeta`. 버전 관리 · 사람이 고치기 좋게 한 줄에 하나.

```
# thesoryta asset metadata v1
id = 6f1c0a0e9b6d4c1f8a2b3c4d5e6f7081
type = texture
name = Hero
importer = image
importer_version = 2
import_settings = srgb=1;mips=1
tag = character
tag = hero
dependency = 0a1b2c3d4e5f60718293a4b5c6d7e8f9 required
dependency = 11111111111111111111111111111111 soft 9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08
author = Studio
license = CC-BY-4.0
property.image.width:i = 512
property.ui.hidden:b = false
property.ui.scale:f = 1.5
property.note:s = first line\nsecond line
```

규칙

- 첫 줄은 정확히 `# thesoryta asset metadata v1`. 빈 줄 · `#` 로 시작하는 줄은 무시.
- `키 = 값` (등호 양옆 공백 하나). 값의 이스케이프: `\\` `\n` `\r` `\t`. 줄 앞뒤 공백은 잘린다 — 값 끝의 공백은 보존되지 않는다.
- `id` · `type` 필수. `tag` · `dependency` 는 여러 번.
- 속성 키 뒤에 타입: `:b` (true/false) · `:i` (정수) · `:f` (실수, 왕복 정확한 표기) · `:s` (문자열). 바이트 속성은 쓰지 않는다
  (색인 · 패키지 전용).
- 크기 ≤ 4 MiB. 모르는 키는 오류 (오타가 조용히 무시되지 않게).
- 쓸 때의 순서는 고정 — 같은 메타데이터 = 같은 텍스트 (diff 가 작다).

## 4. 이진 메타데이터 (색인 · 패키지 안)

`encodeMetadata` / `decodeMetadata`: Axiontela `ByteWriter` (LEB128 · 리틀 엔디언), 첫 바이트 = 형식 버전 1. 모든 필드와
속성 (바이트 포함). 디코딩은 한계를 지키고 끝에 남는 바이트를 거절하며 `validateMetadata` 를 통과해야 한다.

## 5. 색인 파일 (`saveIndex` / `loadIndex`)

```
8   magic   "TSIDX\0\r\n"
4   schema  u32 = 1
8   payload 바이트 수 (u64)
32  payload SHA-256
    payload: varU 개수, 반복 (varU 길이 + 이진 메타데이터)
```

원자적으로 쓴다. 체크섬 · 스키마 · 한계가 맞지 않으면 읽지 않는다 (다시 훑으면 된다 — 색인은 캐시다).

## 6. Sandbox `.meta` 와의 관계

Sandbox 의 `<원본>.meta` (JSON: `id` · `importer` `"image@1"` · `settings` · labels) 는 Thesoryta 가 직접 읽지 않는다 (JSON
파서 = Serivexa 의존이 생기므로). `ScanOptions::externalSidecar` 훅에 Serivexa 로 만든 읽기 함수를 넘기고,
`extraSidecarSuffixes = {".meta"}` 로 `.meta` 를 원본으로 세지 않게 한다. id 는 그대로 쓴다 (docs/MIGRATION.md).
