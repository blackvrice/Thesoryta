# Thesoryta 모듈 의존 그래프 — 단일 진실원.
#
# CMakeLists.txt (타깃 생성) 와 tools/check_module_deps.cmake (include 검사) 가 같이 읽는다.
# 규칙
#   - THESORYTA_MODULES 는 위상 순서다: 모듈은 자기보다 앞에 있는 모듈에만 의존할 수 있다 (순환 금지).
#   - THESORYTA_MODULE_DEPS_<M>           : 직접 include 하는 Thesoryta 모듈.
#   - THESORYTA_MODULE_AXIONTELA_DEPS_<M> : 직접 include 하는 Axiontela 모듈 (Axiontela::<Name>).
#   - 모듈 이름은 PascalCase (타깃 Thesoryta::<Name>), 디렉터리는 소문자 (include/thesoryta/<name>, src/<name>).
#   - Thesoryta 는 Axiontela 에만 필수로 의존한다. 그래픽 · 오디오 · ECS · 네트워크 SDK 는 adapters/ (선택) 에서만.
#
# 구현된 모듈만 여기에 있다. 계획된 모듈 (Importer · Compiler · Streaming · Database(SQLite) · Remote) 은
# docs/ROADMAP.md 에 있고, 구현될 때 이 표에 들어온다 — 빈 타깃을 미리 만들지 않는다.
#
#   Core        식별자 (AssetId · ContentHash · AssetTypeId · PackageId · AssetVersion) · 오류 · 한계 (Limits)
#   VFS         가상 경로 · 마운트 · Local / Memory 저장소 · 경로 탈출 방지
#   Registry    메타데이터 · 에셋 등록 · 검색 · 파일 색인 (영구 인덱스)
#   Dependency  의존 그래프 · 위상 순서 · 순환 · 누락 검출
#   Cache       메모리 캐시 (LRU · 예산 · 고정) · 디스크 캐시 (내용 주소 · 원자적 쓰기)
#   Package     .tpack 형식 쓰기 · 읽기 · 검증 · VFS 마운트 · 압축 코덱 레지스트리
#   Watcher     파일 변경 감지 (폴링 — 모든 플랫폼)
#   Manager     AssetManager · 로더 레지스트리 · 핸들 · 비동기 로딩 · 이벤트 · Hot Reload
set(THESORYTA_MODULES
    Core
    VFS
    Registry
    Dependency
    Cache
    Package
    Watcher
    Manager
)

set(THESORYTA_MODULE_DEPS_Core "")
set(THESORYTA_MODULE_DEPS_VFS Core)
set(THESORYTA_MODULE_DEPS_Registry Core VFS)
set(THESORYTA_MODULE_DEPS_Dependency Core Registry)
set(THESORYTA_MODULE_DEPS_Cache Core)
set(THESORYTA_MODULE_DEPS_Package Core VFS Registry)
set(THESORYTA_MODULE_DEPS_Watcher Core)
set(THESORYTA_MODULE_DEPS_Manager Core VFS Registry Dependency Cache Package Watcher)

set(THESORYTA_MODULE_AXIONTELA_DEPS_Core Base Utility Memory)
set(THESORYTA_MODULE_AXIONTELA_DEPS_VFS Base IO Text Collections)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Registry Base IO Serialization Utility Task Collections Memory)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Dependency Base Collections)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Cache Base IO Utility Collections Memory)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Package Base IO Serialization Utility Task Collections Memory)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Watcher Base IO Threading)
set(THESORYTA_MODULE_AXIONTELA_DEPS_Manager Base Task Diagnostics Threading Collections Memory)

# 서로 include 할 수 없는 모듈 묶음 (tools/check_module_deps.cmake 가 검사) — 지금은 없다
set(THESORYTA_FORMAT_MODULES "")

# 모듈이 아닌 공개 헤더 디렉터리: 선택적 헤더 전용 어댑터 (다른 SDK 를 include 한다). 모듈은 이것을 include 할 수 없다
# (tools/check_module_deps.cmake 가 "unknown module" 로 잡는다)
set(THESORYTA_ADAPTER_HEADER_DIRS adapters)

# 이 SDK 가 쓰는 Axiontela 모듈 전체 (find_package COMPONENTS)
set(THESORYTA_AXIONTELA_COMPONENTS Base Utility IO Text Serialization Task Diagnostics Threading Memory Collections)
