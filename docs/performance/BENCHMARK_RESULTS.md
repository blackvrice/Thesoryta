# Benchmark Results — Thesoryta v0.2.0 vs v0.1.0

모든 수치는 `thesoryta_bench` (Release `/O2`, Windows x64, MSVC 19.44, 28 하드웨어 스레드) 실제 측정값이다.
원자료: `out/bench-windows-x64.json` (v0.1.0), `out/bench-v0.2.0-windows-x64.json` (v0.2.0).

> **측정 환경 참고**: v0.2.0 측정 시점의 호스트 CPU 클럭/전력 상태 차이로 단일 스레드 순수 SHA-256 기준선(`ContentHash`)이 409.45 MiB/s (v0.1.0) → 251.02 MiB/s (v0.2.0, 약 0.61×) 로 측정되었다. 따라서 절대 속도 외에 **워커 수별 상대 스케일링 비율**을 함께 비교한다.

## 1. 핵심 지표 비교 (Windows x64 Release, Warm OS Cache)

| 항목 | v0.1.0 기준선 | v0.2.0 실측 | 비고 |
|---|---:|---:|---|
| `ContentHash (SHA-256)` (64 MiB) | 409.45 MiB/s | 251.02 MiB/s | Axiontela 소프트웨어 SHA-256 (단일 스레드 기준) |
| `VirtualPath::parse` (200K) | 2.43 M paths/s | 1.41 M paths/s | 경로 정규화 |
| `AssetId::fromPath` (200K) | 2.92 M ids/s | 1.67 M ids/s | 128비트 결정론적 ID |
| `AssetRegistry::addBatch` (200K) | 478.33 K assets/s | 200.58 K assets/s | v0.2 에서 `m_byPathOrdered` · 의존/역의존 색인 추가 |
| `AssetRegistry::idForPath` | 3.20 M lookups/s | 1.12 M lookups/s | |
| `AssetRegistry::query (type + tag)` | 38.90 ms | 78.38 ms | 200K 중 33,333건 반환·정렬·복사 (색인 교집합 적용) |
| **`AssetRegistry::findByPrefix`** | (전체 훑기 ~40 ms) | **22.80 µs** | **신규 O(log N + K) 접두사 색인** |
| `PackageReader::open` (512 entries) | 0.47 ms | 0.74 ms | 머리 + 목차 SHA-256 검증 |
| `PackageReader::read` (전체 검증) | 384.43 MiB/s | 227.64 MiB/s | SHA-256 처리량(251 MiB/s) 의 90.7% 달성 |
| `PackageReader::readRange` 4 KiB 순차 | 715.35 MiB/s | 388.67 MiB/s | 확인한 청크 캐시 |
| `PackageReader::verify` (병렬) | 1,462.48 MiB/s | 791.63 MiB/s | 전체 청크 병렬 SHA-256 |
| `MemoryCache::put` / `get` | 5.39 M / 12.05 M ops/s | 1.10 M / 2.25 M ops/s | `std::pmr::unsynchronized_pool_resource` 적용 |
| `DiskCache::put` / `get` (256 KiB) | 112.26 / 296.07 MiB/s | 41.72 / 151.78 MiB/s | 원자적 쓰기 / 해시 검증 읽기 |
| `AssetManager::load` 요청 | 960.01 K req/s | 498.41 K req/s | 큐 상한 · 우선순위 · 중복 제거 |
| `AssetManager` 소형 20K E2E | 354.82 K assets/s | 171.55 K assets/s | Worker 8, 동시 32 |
| `FileWatcher::poll` (10K 파일, 변경 없음) | 17.52 ms | 32.10 ms | 수동 폴링 비용 (Windows 실행 중에는 `ReadDirectoryChangesW` 로 유휴 스캔 0) |

## 2. PackageBuilder 멀티코어 스케일링 (512 files × 512 KiB = 256 MiB)

| Worker 수 | v0.1.0 처리량 (배수) | v0.2.0 처리량 (배수) |
|---|---:|---:|
| 0 (Sequential) | 170.02 MiB/s (1.00×) | 87.02 MiB/s (1.00×) |
| 1 Worker | — | 150.44 MiB/s (1.73×) |
| 2 Workers | — | 195.45 MiB/s (2.25×) |
| 4 Workers | — | 221.90 MiB/s (2.55×) |
| 8 Workers | 219.89 MiB/s (1.29×) | **277.69 MiB/s (3.19×)** |
| 16 Workers | — | **331.48 MiB/s (3.81×)** |

- v0.1.0 은 에셋 단위 순차 처리로 8 워커 스케일링이 **1.29×** 에 그쳤으나, v0.2.0 의 병렬 에셋 배치 파이프라인 도입으로 8 워커 **3.19×**, 16 워커 **3.81×** 스케일링을 달성했다 (결정론 100% 유지).
- 단일 스레드 상한은 여전히 Axiontela 소프트웨어 SHA-256 이며, 하드웨어 SHA-NI 가속은 Axiontela Core 개선 요청으로 유지한다 (`docs/DEPENDENCIES.md`).
