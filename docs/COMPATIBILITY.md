# Compatibility Policy — Thesoryta v0.2.0

## 1. 버전 체계 구분

| 구분 | 현재 값 | 호환성 정책 |
|---|---|---|
| SDK API Version | `0.2.0` (`THESORYTA_VERSION_STRING`) | `0.x` 동안 MINOR 변경 시 호환성 변경 가능 (`docs/MIGRATION.md` 기록), PATCH 는 하위 호환 |
| SDK ABI Tag | `0.2` (`thesoryta::abi_v0_2`) | `inline namespace` + MSVC `#pragma detect_mismatch` 로 다른 MINOR 바이너리 혼용 차단 |
| Axiontela Dependency | `0.3.0` (EXACT) | 바이너리 패키지는 빌드된 정확한 Axiontela 버전을 요구 |
| Package Format Version | `.tpack` `1.0` | **완전 하위 호환** — v0.1.0 에서 생성한 `.tpack` 을 v0.2.0 에서 검증·읽기 가능 (`tests/fixtures/v0.1.0/compat_v0_1_0.tpack`) |
| Asset Metadata Format | `.tmeta` v1 / 이진 v1 | **완전 하위 호환** — v0.1.0 사이드카 및 이진 메타데이터 100% 호환 |
| JSON Metadata Schema (SerivexaAdapter) | `schemaVersion = 2` | `schemaVersion = 1` 및 Sandbox 레거시 `.meta` 필드(`guid`, `asset_id`, `asset_type`, `source`, `virtual_path`) 자동 마이그레이션 지원 |

## 2. 결정론적 패키지 빌드 보장 범위

- 동일한 입력 파일 · 메타데이터 · 청크 크기 · 코덱 · 압축 레벨에서 워커 수(`0, 1, 2, 4, 8, 16`)와 무관하게 **바이트 단위로 동일한 `.tpack`** 을 생성한다 (`tests/unit/test_package.cpp` 에서 자동 검증).
- 타임스탬프나 호스트 절대 경로를 `.tpack` 내부에 기록하지 않는다.
- 외부 압축 코덱(LZ4 / Zstd 등)의 라이브러리 버전이나 압축 레벨이 달라지면 압축 바이트열이 달라질 수 있으며, 이 경우에도 내용 해시(`contentHash`)와 복원 바이트열은 동일하다.

## 3. 플랫폼별 검증 상태 (v0.2.0)

| 플랫폼 | 컴파일러 | 구현 | 빌드 (Debug/Release) | 단위/통합/보안/스트레스/퍼즈 | ASan | 패키징 & 소비자 검증 |
|---|---|---|---|---|---|---|
| Windows x64 | MSVC 19.44 (VS 2022) | 완료 (`ReadDirectoryChangesW` 포함) | 검증 완료 | 검증 완료 | 검증 완료 | 검증 완료 |
| Linux x64 | GCC 14+ / Clang 19+ | POSIX 구현 (폴링 감시 폴백) | 미실행 (Windows 단일 환경) | 미실행 | 미실행 | 미실행 |
| macOS ARM64 | Apple Clang | POSIX 구현 (폴링 감시 폴백) | 미실행 (Windows 단일 환경) | 미실행 | 미실행 | 미실행 |
