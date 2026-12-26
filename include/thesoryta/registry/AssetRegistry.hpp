#pragma once
// 에셋 등록 · 검색 (Registry). 메모리 색인 — 영구 저장은 AssetIndex (파일) 가 한다. docs/ARCHITECTURE.md 6장.
//
//   AssetRegistry reg;
//   reg.add(meta);                                       // id · 가상 경로가 겹치면 AlreadyExists
//   auto m = reg.findByPath("assets://textures/player.png");
//   auto hits = reg.query({.type = AssetTypeId::of("texture"), .tags = {"character"}});
//
// 색인: id → 레코드, 가상 경로 → id, 이름 → id 들, 종류 → id 들, 태그 → id 들, 내용 해시 → id 들 (중복 검출).
// 일괄 (addBatch · removeBatch) 은 원자적이다 — 하나라도 실패하면 아무것도 바뀌지 않는다 (트랜잭션).
//
// 스레드 안전: 모든 메서드를 여러 스레드에서 동시에 불러도 된다 (읽기-쓰기 잠금 — 검색은 동시에, 변경은 하나씩).
// 이벤트: subscribe 한 콜백은 변경을 만든 스레드에서, 내부 잠금을 놓은 뒤 불린다 — 콜백 안에서 레지스트리를 읽고
// 바꿔도 교착하지 않는다 (콜백 안의 변경은 그 자리에서 다시 콜백을 부른다 — 무한 재귀를 만들지 않는다).

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <axiontela/collections/SmallVector.hpp>

#include <thesoryta/registry/Metadata.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

enum class AssetStatus : u8 {
    Available = 0, // 원본 · 패키지에 있다
    Missing = 1,   // 등록돼 있지만 원본이 없어졌다 (다음 훑기에서 사라짐 확인)
    Invalid = 2,   // 검증 실패 (형식 오류 · 해시 불일치)
};
[[nodiscard]] std::string_view assetStatusName(AssetStatus s) noexcept;

struct AssetQuery {
    std::optional<AssetTypeId> type{};
    std::vector<std::string> tags{};    // 모두 가진 에셋 (AND)
    std::string nameContains{};         // 이름 부분 문자열 (대소문자 구분)
    std::string pathPrefix{};           // 가상 경로 접두사 ("assets://textures") — 단계 단위
    std::vector<std::pair<std::string, PropertyValue>> properties{}; // 값이 같은 것 (AND)
    std::optional<AssetStatus> status{};
    usize limit = 0; // 0 = 제한 없음
};

enum class RegistryEventKind : u8 { Registered, Updated, Removed, StatusChanged };

struct RegistryEvent {
    RegistryEventKind kind;
    AssetId id;
};

class AssetRegistry {
public:
    using Listener = std::function<void(const RegistryEvent&)>;

    explicit AssetRegistry(SecurityLimits limits = {}) : m_limits(limits) {}
    AssetRegistry(const AssetRegistry&) = delete;
    AssetRegistry& operator=(const AssetRegistry&) = delete;

    // 새 에셋. 메타데이터를 검증하고 (validateMetadata) 가상 경로를 정규화한다
    Result<void> add(AssetMetadata meta);
    // 있는 에셋을 바꾼다 (색인을 다시 만든다)
    Result<void> update(AssetMetadata meta);
    // 있으면 update, 없으면 add
    Result<void> upsert(AssetMetadata meta);
    Result<void> remove(AssetId id);
    // 원자적 일괄 — 모두 성공하거나 아무것도 바뀌지 않는다
    Result<void> addBatch(std::vector<AssetMetadata> metas);
    Result<void> updateBatch(std::vector<AssetMetadata> metas);
    Result<void> removeBatch(std::span<const AssetId> ids);
    void clear();

    [[nodiscard]] std::optional<AssetMetadata> find(AssetId id) const;
    [[nodiscard]] std::optional<AssetMetadata> findByPath(std::string_view virtualPath) const;
    [[nodiscard]] std::optional<AssetId> idForPath(std::string_view virtualPath) const;
    [[nodiscard]] std::vector<AssetId> findByName(std::string_view name) const;
    [[nodiscard]] std::vector<AssetId> findByType(AssetTypeId type) const;
    [[nodiscard]] std::vector<AssetId> findByTag(std::string_view tag) const;
    [[nodiscard]] std::vector<AssetId> findByPrefix(std::string_view pathPrefix) const;
    [[nodiscard]] std::vector<AssetId> findByHash(const ContentHash& hash) const;
    [[nodiscard]] std::vector<AssetId> findDependencies(AssetId id) const;
    [[nodiscard]] std::vector<AssetId> findDependents(AssetId id) const;
    [[nodiscard]] bool contains(AssetId id) const;
    // 가상 경로 순 (경로가 없으면 id 순으로 뒤에)
    [[nodiscard]] std::vector<AssetMetadata> query(const AssetQuery& q) const;
    [[nodiscard]] std::vector<AssetId> list() const;
    [[nodiscard]] usize size() const;
    // 같은 내용 해시를 가진 에셋 묶음 (2 개 이상만)
    [[nodiscard]] std::vector<std::vector<AssetId>> duplicateGroups() const;

    Result<void> setStatus(AssetId id, AssetStatus status);
    [[nodiscard]] std::optional<AssetStatus> status(AssetId id) const;

    // 변경마다 오르는 번호 (색인 파일 · UI 갱신 판단)
    [[nodiscard]] u64 revision() const;

    [[nodiscard]] u64 subscribe(Listener listener);
    void unsubscribe(u64 token);

    [[nodiscard]] const SecurityLimits& limits() const noexcept { return m_limits; }

private:
    struct Record {
        AssetMetadata meta;
        AssetStatus status = AssetStatus::Available;
    };
    Result<void> prepare(AssetMetadata& meta) const; // 검증 + 정규화 (잠금 밖)
    Result<void> checkAddLocked(const AssetMetadata& meta, const std::unordered_set<std::string>* pendingPaths) const;
    u32 allocateSlotLocked(Record&& r);
    void releaseSlotLocked(u32 slot);
    void indexLocked(u32 slot, const Record& r);
    void unindexLocked(u32 slot, const Record& r);
    void emit(std::span<const RegistryEvent> events) const;

    SecurityLimits m_limits;
    mutable std::shared_mutex m_mutex;
    std::vector<std::optional<Record>> m_slots;
    std::vector<u32> m_freeSlots;
    std::unordered_map<AssetId, u32> m_byId;
    std::unordered_map<std::string, u32> m_byPath;
    std::map<std::string, u32, std::less<>> m_byPathOrdered; // 경로 접두사 색인 (O(log N + K))
    std::unordered_map<std::string, std::vector<u32>> m_byName;
    std::unordered_map<AssetTypeId, std::unordered_set<u32>> m_byType;
    std::unordered_map<std::string, std::unordered_set<u32>> m_byTag;
    std::unordered_map<ContentHash, std::vector<u32>> m_byHash;
    std::unordered_map<AssetId, std::vector<AssetId>> m_byDep;    // 의존성 색인
    std::unordered_map<AssetId, std::vector<AssetId>> m_byRevDep; // 역의존성 색인
    u64 m_revision = 0;

    mutable std::mutex m_listenerMutex;
    std::vector<std::pair<u64, std::shared_ptr<Listener>>> m_listeners;
    u64 m_nextToken = 1;
};

} // namespace thesoryta
