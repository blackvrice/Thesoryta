# Thesoryta

크로스 플랫폼 C++23 **에셋 · 리소스 관리 SDK**. 가상 파일 시스템, 에셋 레지스트리 · 메타데이터, 의존 그래프,
메모리 · 디스크 캐시, `.tpack` 패키지 (청크 · 중복 제거 · 무결성 검사), 파일 감시, 비동기 에셋 관리자와 Hot Reload 를
모듈 단위로 제공한다. GPU · 오디오 · ECS · 네트워크 없이 동작한다.

> 상태: **v0.2.0** (Axiontela v0.3.0 기반 — 공개 API 는 0.x 동안 MINOR 마다 바뀔 수 있다. docs/MIGRATION.md)
> 네임스페이스 `thesoryta`, CMake 대상 `Thesoryta::Asset` (전체) · `Thesoryta::<Module>` (개별) · 선택 `Thesoryta::SerivexaAdapter`. 라이선스 MIT.

## 모듈

| 모듈 | 내용 | 의존 |
|---|---|---|
| Core | `AssetId` (128 비트) · `ContentHash` (SHA-256) · `AssetTypeId` · `PackageId` · 보안 한계 (`SecurityLimits`) · 넘침 검사 산술 | Axiontela Base · Utility |
| VFS | 가상 경로 정규화 · 마운트 (우선순위 · 별칭) · Local / Memory 저장소 · 위치 지정 읽기 · 링크 탈출 차단 | Core |
| Registry | 메타데이터 (이진 + `.tmeta` 사이드카) · 스레드 안전 레지스트리 · 질의 · 색인 파일 · 폴더 훑기 · 형식 판별 | Core, VFS |
| Dependency | 의존 그래프 · 로드 순서 (위상 정렬) · 순환 (Tarjan) · 빠진 의존 · 버전 어긋남 | Core, Registry |
| Cache | 메모리 캐시 (LRU/LFU · TTL · 고정 · 참조 인식) · 캐시 키 · 내용 주소 디스크 캐시 | Core |
| Package | `.tpack` 쓰기 · 읽기 · 검증 · 부분 읽기 · VFS 마운트 · 패치 비교 · 압축 코덱 레지스트리 | Core, VFS, Registry |
| Watcher | 폴링 파일 감시 (debounce · 이름 바꾸기 · 원자적 저장 · 넘침) | Core |
| Manager | `AssetManager` · 타입 있는 핸들 · 우선순위 비동기 로딩 · 의존 순서 · 메모리 예산 · 이벤트 · Hot Reload | 위 전부 |

## 빠른 시작

```cpp
#include <thesoryta/asset.hpp>
#include <axiontela/task/JobSystem.hpp>

auto vfs = std::make_shared<thesoryta::VirtualFileSystem>();
vfs->mount("assets://", *thesoryta::LocalFileProvider::create("./assets"));      // 개발: 폴더
// vfs->mount("assets://", std::make_shared<thesoryta::PackageFileProvider>(       // 배포: 패키지
//     *thesoryta::PackageReader::open("game.tpack")));

axiontela::JobSystem jobs(4);
auto manager = thesoryta::AssetManager::create({.vfs = vfs, .jobs = &jobs});

auto config = (*manager)->load<thesoryta::TextAsset>("assets://config/game.json");
while (game.running()) {
    (*manager)->update();                 // 완료 반영 · 새 로드 시작 · 이벤트 (게임 루프 스레드)
    if (config.ready()) use(config.get()->text);
}
```

예제: [examples/](examples) (`basic_loading` · `package_and_mount` · `hot_reload`).
API 요약: [docs/API.md](docs/API.md).

## 명령줄 도구

```
thesoryta scan <dir> [--assign-ids] [--json]          에셋 훑기 · 사이드카 id 부여
thesoryta pack <dir> -o game.tpack --name game --version 1.0.0
thesoryta inspect | verify <pack> [--json]
thesoryta unpack <pack> -o <dir>
thesoryta duplicates <dir>                            같은 내용의 파일
thesoryta diff base.tpack next.tpack                  패치 크기
thesoryta cache stats|verify|cleanup <dir>
```

종료 코드: 0 성공, 1 실패 · 문제 발견, 2 사용법 오류.

## 빌드

C++23 컴파일러 (MSVC 19.40+, GCC 13+, Clang 17+), CMake 3.28+. 의존 SDK **Axiontela** 는 `axiontela.lock.json` 의
정확한 버전 · SHA-256 으로 받는다 (기본 `THESORYTA_AXIONTELA_MODE=PACKAGE`; `SYSTEM` · `SOURCE` 도 된다).

```
cmake --preset windows-msvc            # linux-gcc · linux-clang · macos-appleclang · *-asan · linux-clang-tsan
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
```

Windows 에서는 `build.cmd` 가 Visual Studio 개발자 환경 (vcvars64) 안에서 cmake / ctest 를 실행한다.

## 쓰는 쪽에서

```cmake
find_package(Thesoryta 0.1 REQUIRED COMPONENTS Asset)
target_link_libraries(game PRIVATE Thesoryta::Asset)   # 또는 Thesoryta::VFS 처럼 필요한 모듈만
```

바이너리 패키지 · 소비자 예: [packaging/consumer](packaging/consumer), `tools/package.cmake`.

## 문서

| 문서 | 내용 |
|---|---|
| [ARCHITECTURE](docs/ARCHITECTURE.md) | 설계 · 모듈 그래프 · 저장소 분석 (가져온 것 · 개선한 것 · 새로 만든 것) |
| [API](docs/API.md) | 공개 API 요약 · 스레드 규칙 · 오류 규칙 |
| [ASSET-FORMAT](docs/ASSET-FORMAT.md) | 에셋 id · 메타데이터 · `.tmeta` 사이드카 · 색인 파일 |
| [PACKAGE-FORMAT](docs/PACKAGE-FORMAT.md) | `.tpack` 바이트 규칙 |
| [SECURITY](docs/SECURITY.md) | 위협 모델 · 검증 · 한계 · 무결성 ≠ 인증 |
| [DEPENDENCIES](docs/DEPENDENCIES.md) | Axiontela 사용 · 필요한 Axiontela 확장 · 선택 SDK 어댑터 |
| [BENCHMARKS](docs/BENCHMARKS.md) | 측정 방법 · 결과 |
| [ROADMAP](docs/ROADMAP.md) | 다음 버전 |
| [MIGRATION](docs/MIGRATION.md) | Sandbox (Genesyra) 에셋 코드에서 옮기기 · 버전 간 변경 |
| [CHANGELOG](CHANGELOG.md) · [DEVELOPMENT_LOG](docs/DEVELOPMENT_LOG.md) | 변경 기록 · 개발 기록 |

## 하지 않는 것 (v0.1)

이미지 · 오디오 · 모델 **디코딩** (PNG · OGG · glTF …) 은 이 SDK 에 없다. 형식 판별 (`detectFormat`) 은 머리 바이트로
종류를 알아낼 뿐 그 형식을 지원한다는 뜻이 아니다. 디코딩은 사용자 로더나 선택 어댑터 (GraphicsSDK · Sonoryta) 가 한다.
LZ4 · Zstd 코덱은 형식에 id 만 예약되어 있고 내장되지 않았다 (docs/ROADMAP.md). 패키지 서명은 없다 (docs/SECURITY.md).
