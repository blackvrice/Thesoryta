# API 요약 (v0.1)

정확한 선언과 주석은 헤더 (`include/thesoryta/...`) 가 기준이다. 여기서는 무엇을 어디서 찾는지와 공통 규칙만.

## 공통 규칙

- 실패 = `thesoryta::Result<T>` (`std::expected<T, axiontela::Error>`). `error().code` 는 `axiontela::ErrorCode`
  (`NotFound` · `InvalidArgument` · `ValidationFailed` · `ParseError` · `VersionMismatch` · `Unsupported` · `OutOfRange` ·
  `IoError` · `AlreadyExists` · `Cancelled` · `Timeout` …), `message` 는 사람용, `context` 는 경로 등.
- 예외를 던지지 않는다 (메모리 부족 `std::bad_alloc` 제외).
- 경로 인자: 가상 경로는 `scheme://상대`, 저장소 인자는 정규화한 상대 경로, OS 경로는 `std::filesystem::path`.
- 한계: 신뢰하지 않는 입력을 읽는 함수는 `SecurityLimits` 를 받는다 (기본 `defaultLimits()`).

## Core — `thesoryta/core/`

| 이름 | |
|---|---|
| `AssetId` | `fromPath(vpath)` · `fromName(ns, name)` · `generate()` · `parse(hex)` · `toString()` · `valid()` |
| `PackageId` · `AssetTypeId::of(name)` · `AssetVersion` | |
| `ContentHash` | `of(bytes)` · `parse` · `toString` · `prefix64`; `ContentHasher` (흘려 넣기, `updateField` 는 길이 접두) |
| `SecurityLimits` · `defaultLimits()` | docs/SECURITY.md 2장 |
| `checkedAdd` · `checkedMul` · `rangeWithin` | 넘침 검사 |

## VFS — `thesoryta/vfs/`

| 이름 | |
|---|---|
| `VirtualPath::parse` · `make` · `normalizeRelativePath` · `isValidUtf8` | docs/ARCHITECTURE.md 5.1 |
| `VirtualFileSystem` | `mount` · `unmount` · `addAlias` · `canonical` · `resolve` · `stat` · `exists` · `open` · `readAll` · `readText` · `readRange` · `list(recursive)` · `write` · `remove` |
| `IFileProvider` · `IFile` | 사용자 저장소 구현용. `readExact` · `readWhole` 도우미 |
| `LocalFileProvider::create(root, {readOnly, enforceCase, allowLinksInsideRoot, createRoot})` | OS 폴더 |
| `MemoryFileProvider` | `add` · `addShared` |
| `RandomAccessFile` | 스레드 안전 위치 지정 읽기, `finalPath()` |

스레드: VFS · 저장소의 모든 메서드는 동시에 불러도 된다. 마운트를 바꾸는 중에 진행 중인 읽기는 끝까지 안전하다.

## Registry — `thesoryta/registry/`

| 이름 | |
|---|---|
| `AssetMetadata` · `AssetDependency` · `PropertyValue` | docs/ASSET-FORMAT.md |
| `validateMetadata` · `encodeMetadata` · `decodeMetadata` · `writeSidecar` · `parseSidecar` | |
| `ImageMetadata` · `AudioMetadata` · `ModelMetadata` (`readFrom` · `writeTo`) | |
| `AssetRegistry` | `add` · `update` · `upsert` · `remove` · `addBatch` · `removeBatch` (원자적) · `find` · `findByPath` · `idForPath` · `findByName` · `findByHash` · `query(AssetQuery)` · `duplicateGroups` · `setStatus` · `subscribe` |
| `scanDirectory(root, ScanOptions)` · `assignSidecarIds` · `saveIndex` · `loadIndex` | |
| `detectFormat(ext, header)` · `typeForExtension` · `isPrecompressedFormat` | 판별만 (디코딩 아님) |

스레드: `AssetRegistry` 는 모든 메서드가 스레드 안전. 이벤트 콜백은 잠금 밖, 변경한 스레드에서 불린다.

## Dependency — `thesoryta/dependency/`

`DependencyGraph`: `setDependencies` · `removeAsset` · `direct` · `dependents` · `transitive` · `transitiveDependents` ·
`loadOrder(roots)` (의존이 먼저, 순환이면 경로가 담긴 오류) · `findCycles` · `findMissing` · `findVersionMismatches`.
스레드: 한 스레드 (또는 바깥 잠금). 반복 알고리즘이라 깊은 그래프에서도 스택을 넘지 않는다.

## Cache — `thesoryta/cache/`

| 이름 | |
|---|---|
| `MemoryCache` | `put<T>` · `get<T>` · `pin` · `unpin` · `setBudget` · `trim` · `stats` · `setEvictCallback`; LRU/LFU · TTL; 밖에서 잡고 있는 값은 쫓아내지 않는다 |
| `CacheKeyBuilder(kind)` | `source` · `settings` · `importer` · `processor` · `platform` · `format` · `dependency` · `field` → `build()` |
| `DiskCache::open(root)` | `put` (원자적) · `get` (검증, 깨지면 지우고 miss) · `verifyAll` · `cleanup(maxBytes)` · `stats` |

## Package — `thesoryta/package/`

| 이름 | |
|---|---|
| `PackageBuilder` | `addBytes` · `addFile` · `addDirectory(dir, prefix)` · `addRemoval` · `build(PackageBuildOptions)` |
| `PackageReader::open(file, {limits, codecs, chunkCacheBytes})` | `info` · `entries` · `find(path\|id)` · `listDirectory` · `read` · `readRange` · `metadata` · `verify(jobs)` · `extractAll` |
| `PackageFileProvider(reader)` | VFS 저장소, `hides(path)` = 패치 삭제 표시 |
| `diffPackages(base, next)` | |
| `ICompressionCodec` · `CompressionRegistry::withBuiltins()` · `add` | 코덱 플러그인 |

스레드: `PackageReader` 는 열린 뒤 모든 읽기가 동시에 안전. `PackageBuilder` 는 한 스레드 (build 안은 `jobs` 로 병렬).

## Watcher — `thesoryta/watcher/`

`FileWatcher::create(root, FileWatcherOptions)` · `poll()` / `pollAt(t)` (수동) · `start()` / `stop()` (백그라운드) ·
`takeChanges()` · `FileChange{kind, path, oldPath}` (`Added` · `Modified` · `Removed` · `Renamed` · `Overflow`).

## Manager — `thesoryta/manager/`

| 이름 | |
|---|---|
| `AssetManager::create(AssetManagerOptions{vfs, registry, jobs, maxConcurrentLoads, memoryBudget, loadDependencies, limits})` | |
| `load<T>(path\|id, priority)` → `AssetHandle<T>` | 비동기, 즉시 돌아온다 |
| `loadNow<T>(path\|id)` → `Result<AssetHandle<T>>` | 끝날 때까지 `update` 를 돌린다 |
| `update()` · `waitIdle(timeout)` · `idle()` | 소유자 스레드 |
| `cancel(id)` · `pin(id)` · `unpin(id)` · `purge()` · `reload(id)` · `reloadPath(path)` | |
| `setHotReloadSource(watcher*, mountPoint)` · `subscribe(cb)` · `unsubscribe` · `stats()` · `state(id)` | |
| `AssetHandle<T>` | `state` · `ready` · `pending` · `failed` · `error` · `get()` (shared_ptr) · `version` · `weak()` |
| `WeakAssetHandle<T>` | `lock()` · `expired()` |
| `IAssetLoader` · `LoadContext` (`bytes` · `metadata` · `dependency<T>(id)`) · `makeLoadResult<T>` | 사용자 로더 |
| `BinaryLoader` → `BinaryAsset` · `TextLoader` → `TextAsset` | 기본 로더 |

스레드: `load` · `cancel` · `pin` · `unpin` · `stats` · `state` 는 아무 스레드. `update` · `waitIdle` · `purge` · `reload` ·
`subscribe` 와 이벤트 콜백은 소유자 스레드 하나. 핸들 읽기는 아무 스레드. 로더의 `load` 는 Worker 스레드에서 동시에 불린다.

### 최소 사용자 로더

```cpp
struct Dialogue { std::vector<std::string> lines; };

class DialogueLoader final : public thesoryta::IAssetLoader {
public:
    std::string_view name() const noexcept override { return "dialogue"; }
    std::type_index resultType() const noexcept override { return typeid(Dialogue); }
    std::vector<std::string> typeNames() const override { return {"mygame.dialogue"}; }
    thesoryta::Result<thesoryta::LoadResult> load(const thesoryta::LoadContext& ctx) const override {
        auto d = std::make_shared<Dialogue>();
        // ctx.bytes 를 해석한다. 실패는 makeError(...) 로
        return thesoryta::makeLoadResult<Dialogue>(std::move(d), /*memoryBytes*/ ctx.bytes.size());
    }
};
manager->addLoader(std::make_shared<DialogueLoader>());
auto h = manager->load<Dialogue>("assets://npc/merchant.dlg");
```
