# `.tpack` 패키지 형식 1.0

구현: `src/package/PackageFormat.hpp` · `PackageReader.cpp` · `PackageBuilder.cpp`. 이 문서와 코드가 다르면 코드가 버그다.

## 1. 전체

```
0                128                    128 + dataBytes             파일 끝
┌───── 머리 ─────┬────── 데이터 영역 ──────┬────── 목차 (TOC) ──────┐
│ 고정 128 바이트 │ 청크를 이어 붙인 것      │ ByteWriter 인코딩       │
└────────────────┴─────────────────────────┴────────────────────────┘
```

정수는 모두 **리틀 엔디언**. 목차의 가변 정수는 LEB128 (Axiontela `ByteWriter::varU`), 문자열은 `varU 길이 + UTF-8 바이트`.

## 2. 머리 (128 바이트)

| 오프셋 | 크기 | 필드 | 규칙 |
|---|---|---|---|
| 0 | 8 | magic | `54 50 41 43 4B 00 0D 0A` ("TPACK\0\r\n" — 텍스트 모드 전송 손상 검출) |
| 8 | 2 | formatMajor | 1. 다르면 `VersionMismatch` |
| 10 | 2 | formatMinor | 0. 리더가 아는 것보다 크면 `VersionMismatch` |
| 12 | 4 | headerBytes | 128 |
| 16 | 8 | tocOffset | = dataOffset + dataBytes |
| 24 | 8 | tocBytes | tocOffset + tocBytes = 파일 크기, ≤ `maxTocBytes` |
| 32 | 32 | tocSha256 | 목차 바이트의 SHA-256 |
| 64 | 16 | packageId | hi (u64), lo (u64) |
| 80 | 4 | flags | v1 은 0. bit 0 = 서명 (예약 — 있으면 `Unsupported`), 그 밖의 비트는 `ValidationFailed` |
| 84 | 4 | kind | 0 base · 1 patch · 2 dlc |
| 88 | 8 | dataOffset | 128 |
| 96 | 8 | dataBytes | 데이터 영역 크기 |
| 104 | 24 | reserved | 모두 0 |

## 3. 목차

```
string   name            (≤ 256 바이트)
string   version         (≤ 64 바이트)
varU     chunkBytes      청크의 원래 크기 상한 (1024 ≤ chunkBytes ≤ maxChunkBytes)
varU     dependencyCount (≤ 4096)
  반복:  fixed64 idHi, fixed64 idLo, string name, string version
varU     chunkCount
  반복:  varU offset (데이터 영역 시작 기준), varU storedBytes, varU rawBytes, u8 codec, 32 바이트 storedSha256
varU     entryCount      (≤ maxEntries)
  반복:  fixed64 idHi, fixed64 idLo, string path, string typeName (≤ 128), varU size, 32 바이트 contentSha256,
         u8 flags (bit 0 = 삭제 표시), varU chunkIndexCount, varU chunkIndex × n, varU metadataBytes, 메타데이터
```

목차는 정확히 끝나야 한다 (남는 바이트 · 모자란 바이트 = 오류).

### 3.1 검증 (리더가 데이터를 읽기 전에 모두 확인)

- 머리: 위 표의 모든 규칙, 오프셋 덧셈 넘침 검사.
- 개수 필드는 남은 목차 바이트로 만들 수 있는 최대 레코드 수 이하 (청크 레코드 ≥ 36 B, 엔트리 레코드 ≥ 54 B) —
  거짓 개수로 거대한 메모리를 잡게 하는 공격을 막는다.
- 청크: `0 < rawBytes ≤ chunkBytes`, `0 < storedBytes ≤ raw + raw/16 + 1024`, 무압축이면 `stored == raw`,
  `[offset, offset + stored)` 가 데이터 영역 안. 모든 청크는 어떤 엔트리가 쓴다 (주인 없는 데이터 금지).
- 엔트리: id 가 nil 이 아님 · 겹치지 않음, 경로가 정규화된 상대 경로 (`normalizeRelativePath(path) == path`, 빈 것 금지)
  · 엄격히 오름차순 (겹침 금지), `size ≤ maxDecompressedBytes`, 청크 수 = `ceil(size / chunkBytes)`, 마지막을 뺀 청크의
  raw = chunkBytes, 합 = size. 삭제 표시는 size 0 · 청크 0. 알 수 없는 flags 거절.
- 메타데이터 blob 은 열 때가 아니라 `metadata()` · `verify()` 때 디코딩 · 검증한다 (≤ 4 MiB).

## 4. 청크와 압축

- 에셋 = 청크 색인 목록. 청크를 차례로 이으면 원래 바이트.
- 청크마다 codec id (u8): 0 none, 1 LZ4, 2 Zstd, 3 Deflate (1–3 은 **id 만 예약** — v0.1 은 내장하지 않는다), 4–127 예약,
  128–255 사용자 코덱 (`CompressionRegistry::add`). 리더에 없는 코덱의 청크는 `Unsupported` (그 청크를 쓰지 않는 에셋은 읽힌다).
- 빌더는 압축 결과가 `raw × (1 − minSavingsRatio)` 보다 작을 때만 압축 청크를 쓴다 (기본 3%) — 이미 압축된 데이터를 다시
  압축해 읽기만 느려지는 일을 막는다. 이미 압축된 형식 (PNG · JPEG · OGG · MP4 …) 은 `addDirectory` 가 압축하지 않는다.
- 압축 해제는 정확히 rawBytes 를 내야 한다 (코덱 계약) — 넘치게 쓰지 않는다.

## 5. 무결성

| 검사 | 언제 |
|---|---|
| 목차 SHA-256 (머리) | 열 때 |
| 청크 저장 바이트 SHA-256 | 그 청크를 읽을 때마다 (전체 · 부분 읽기 모두) |
| 에셋 내용 SHA-256 | `verify()` 항상. `read()` 는 압축 청크가 있는 에셋만 (무압축 청크는 청크 해시가 모든 바이트를 덮는다) |

이것은 **손상 · 변조 검출** 이다. 누가 만들었는지는 보장하지 않는다 — 목차를 고칠 수 있는 공격자는 해시도 다시 쓸 수 있다.
배포자 인증은 디지털 서명이 필요하고 v1 은 자리 (flags bit 0) 만 예약했다 (docs/SECURITY.md).

## 6. 중복 제거 · 패치

- 빌더는 원래 바이트의 SHA-256 (+ 크기) 이 같은 청크를 한 번만 저장한다. 같은 내용의 에셋은 같은 청크를 가리킨다.
- `diffPackages(base, next)`: 경로 기준 추가 · 삭제 · 변경 · 같음, 그리고 `newChunkBytes` (next 의 청크 중 base 에 같은
  저장 해시가 없는 것의 합 = 내려받아야 할 양). 청크 경계가 고정 오프셋이라 파일 앞쪽에 바이트를 끼우면 뒤 청크가 모두
  바뀐다 — 내용 정의 청크 (CDC) 는 [계획].
- 패치 패키지 (kind = patch) 는 삭제 표시 엔트리를 가질 수 있다. `PackageFileProvider::hides(path)` 로 확인한다. VFS 가
  삭제 표시를 자동으로 아래 마운트에 적용하지는 않는다 (v0.1 한계).

## 7. 결정성

같은 입력 (경로 · 바이트 · 메타데이터) 과 같은 옵션이면 같은 파일이 나온다: 엔트리는 경로 순, 청크는 처음 나온 순서,
시각 · 무작위 값을 넣지 않는다 (병렬 빌드여도 같다 — 시험 `package: deterministic output`).

## 8. 쓰기

빌더는 출력 옆 임시 파일 (`<출력>.tmp-<무작위>`) 에 쓰고 끝에 이름을 바꾼다. 실패하면 옛 파일이 그대로 남고 임시 파일은
지운다. fsync 는 하지 않는다 — 이름 바꾸기 직후 전원이 꺼지면 파일 시스템에 따라 빈 파일이 남을 수 있다.

## 9. 버전 정책

- MAJOR 가 다르면 읽지 않는다. 리더보다 높은 MINOR 도 읽지 않는다 (목차가 정확히 끝나야 하므로 새 필드를 건너뛸 수 없다).
- 형식 1.x 의 새 기능은 MINOR 를 올리고, 리더는 자기 MINOR 이하를 모두 읽는다.
