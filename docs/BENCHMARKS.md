# 벤치마크

도구: `benchmarks/bench_main.cpp` → `thesoryta_bench [--quick] [--json out.json]`. 모든 숫자는 실제 측정이다.
각 항목은 같은 일을 여러 번 해 중앙값을 쓴다. 디스크 항목은 OS 파일 캐시가 데워진 상태다 (차가운 캐시는 장치마다 너무
달라 재지 않는다). CI 의 `BenchmarkSmoke` (`--quick`) 는 깨지지 않는지만 본다 — 그 숫자는 참고하지 않는다.

## v0.1.0 — Windows x64 (2026-12-10)

환경: Intel Core i7-14700K (28 하드웨어 스레드), 64 GB, Windows 11 Pro, MSVC (Visual Studio 2022) Release `/O2`,
Axiontela 0.1.0 바이너리 패키지. 데이터: 패키지 = 512 파일 × 512 KiB = 256 MiB (절반은 무작위 바이트, 절반은 한 값의
반복 — 중복 청크가 많다), 청크 256 KiB, 무압축.

| 항목 | 결과 | 비고 |
|---|---|---|
| ContentHash (SHA-256) | 401–409 MiB/s | Axiontela 소프트웨어 SHA-256. 아래 패키지 수치의 상한 |
| VirtualPath::parse (정규화) | 2.42 M 경로/s | `..` · `\` 포함 경로 |
| AssetId::fromPath | 2.9 M id/s | |
| AssetRegistry::addBatch | 422–478 K 에셋/s | 200,000 에셋 |
| AssetRegistry::idForPath | 3.2 M 조회/s | |
| AssetRegistry::query (종류 + 태그) | 39–40 ms | 200,000 에셋 전체 훑기 (색인 없음) |
| PackageBuilder::build, Worker 0 | 171–174 MiB/s | 256 MiB |
| PackageBuilder::build, Worker 8 | 210–218 MiB/s | 병렬 이득이 작다 — 아래 분석 |
| PackageReader::open | 0.46–0.54 ms | 512 엔트리 (머리 + 목차 검증) |
| PackageReader::read (전체, 청크 SHA-256 확인) | 384 MiB/s | 최적화 전 197 MiB/s |
| PackageReader::readRange 4 KiB 무작위 | 1.5–2.5 K 읽기/s | 읽기마다 256 KiB 청크 하나를 확인 — 아래 분석 |
| PackageReader::readRange 4 KiB 순차 | 715 MiB/s | 모든 엔트리를 처음부터 끝까지. 확인한 청크 캐시 |
| PackageReader::verify (병렬) | 1.52–1.55 GiB/s | 27 스레드 |
| MemoryCache::put / get | 5.0 M / 11.1–11.7 M ops/s | 한 스레드 |
| DiskCache::put 256 KiB (원자적) | 77–112 MiB/s | 임시 파일 + 이름 바꾸기, 항목마다 |
| DiskCache::get 256 KiB (검증) | 290–298 MiB/s | |
| AssetManager::load 요청 | 970–990 K 요청/s | 큐에 넣기까지 |
| AssetManager 작은 에셋 처음부터 끝까지 | 325–360 K 에셋/s | 20,000 개 메모리 파일, Worker 8, 동시 32 |
| AssetManager::load (이미 로드됨) | 1.44–1.46 M 요청/s | 중복 제거 경로 |
| FileWatcher::poll (변경 없음) | 17.3–17.5 ms | 10,000 파일 |

범위로 적은 값은 같은 날 두 번 이상 돌린 결과다. 원자료: `out/bench-windows-x64.json` (빌드 산출물, 저장소에 넣지 않는다).

### 분석

- **읽기의 상한은 SHA-256 이다.** 무압축 청크는 읽을 때마다 청크 해시를 확인한다. v0.1 개발 중 `read()` 가 청크 해시와
  에셋 전체 해시를 둘 다 재서 197 MiB/s 였다. 무압축 청크는 청크 해시가 모든 바이트를 덮으므로 에셋 해시를 `verify()` 로만
  옮겨 384 MiB/s (≈ SHA-256 속도) 가 되었다. 그 이상은 하드웨어 SHA (SHA-NI) 가 필요하다 → Axiontela 확장 제안
  (docs/DEPENDENCIES.md 1.2).
- **작은 무작위 부분 읽기는 느리다.** 4 KiB 를 읽으려 256 KiB 청크 전체를 읽고 해시한다. 흘려 읽기 (순차) 는 확인한 청크
  캐시 (기본 4 MiB) 덕분에 청크마다 한 번만 확인한다 — 캐시 전에는 4 KiB 순차 읽기도 읽기마다 청크 전체를 확인했다 (무작위와
  같은 비용, 약 6 MiB/s 추정). 순차 715 MiB/s 가 SHA-256 속도보다 높은 것은 시험 데이터의 절반이 같은 청크를 공유해 캐시에
  맞기 때문이다. 무작위 작은 읽기가 많은 데이터 (오디오 뱅크 · 스트리밍 텍스처) 는 청크를 작게 (예: 16–64 KiB) 만들어 쓴다
  (`--chunk-kib`, `PackageBuildOptions::chunkBytes`).
- **빌드의 병렬 이득이 작다.** 에셋 하나 안에서 청크 해시 · 압축은 병렬이지만, 에셋 전체 해시와 파일 쓰기는 차례로
  한다. 여러 에셋을 동시에 처리하는 파이프라인은 [계획].
- **레지스트리 질의는 전체 훑기다.** 종류 · 태그 색인은 [계획] (20 만 에셋에서 40 ms).
- **감시는 파일 수에 비례한다.** 10,000 파일에 17 ms — 기본 주기 250 ms 면 한 코어의 약 7%. 큰 프로젝트는 OS 알림
  백엔드가 필요하다 ([계획]).

## 다른 플랫폼

Linux · macOS · ARM64 측정은 아직 없다 (이 개발 환경은 Windows x64 하나). CI 워크플로가 빌드 · 시험은 하지만 벤치마크
숫자는 공유 러너에서 의미가 없어 기록하지 않는다.
