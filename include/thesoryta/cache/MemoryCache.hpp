#pragma once
// 메모리 캐시 (Cache). 디코드한 에셋 · 원본 바이트 · 파생 데이터를 예산 안에서 들고 있는다. docs/ARCHITECTURE.md 8장.
//
//   MemoryCache cache({.budgetBytes = 256 << 20, .policy = EvictionPolicy::Lru});
//   cache.put("raw:" + id.toString(), std::make_shared<const std::vector<u8>>(bytes), bytes.size());
//   if (auto v = cache.get<std::vector<u8>>("raw:" + id.toString())) use(*v);
//
// 쫓아내기 (예산을 넘으면): 방금 넣은 항목은 마지막 후보다. 고정 (pin) 된 항목, 그리고 캐시 밖에서 아직 쓰는 항목 (shared_ptr 사용 수 > 1 — 참조 인식)
// 은 건너뛴다. 정책: Lru (가장 오래 안 쓴 것) · Lfu (가장 적게 쓴 것, 같으면 오래된 것). ttl 이 지난 항목은 get 이 버린다.
// 모두 쫓아낼 수 없으면 예산을 넘은 채로 둔다 (overBudget() — MemoryBudgetExceeded 이벤트를 낼 근거).
//
// 스레드 안전: 모든 메서드를 동시에 불러도 된다 (내부 잠금 하나). onEvict 콜백은 잠금 밖에서 불린다.

#include <chrono>
#include <functional>
#include <list>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

enum class EvictionPolicy : u8 { Lru, Lfu };

struct MemoryCacheOptions {
    u64 budgetBytes = u64{256} << 20;
    EvictionPolicy policy = EvictionPolicy::Lru;
    std::chrono::milliseconds ttl{0}; // 0 = 만료 없음
};

struct CacheStats {
    u64 hits = 0;
    u64 misses = 0;
    u64 evictions = 0;
    u64 expirations = 0;
    u64 bytes = 0;
    u64 entries = 0;
    u64 pinned = 0;

    [[nodiscard]] double hitRate() const noexcept {
        const u64 total = hits + misses;
        return total == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(total);
    }
};

class MemoryCache {
public:
    using Clock = std::chrono::steady_clock;
    using EvictCallback = std::function<void(std::string_view key, u64 bytes)>;

    explicit MemoryCache(MemoryCacheOptions options = {}) : m_options(options) {}
    MemoryCache(const MemoryCache&) = delete;
    MemoryCache& operator=(const MemoryCache&) = delete;

    // 같은 키가 있으면 바꾼다 (고정 수는 유지). 넣은 뒤 예산을 맞춘다
    void putErased(std::string key, std::shared_ptr<const void> value, u64 bytes);
    template <class T>
    void put(std::string key, std::shared_ptr<const T> value, u64 bytes) {
        putErased(std::move(key), std::shared_ptr<const void>(std::move(value)), bytes);
    }
    [[nodiscard]] std::shared_ptr<const void> getErased(std::string_view key);
    // T 는 put 때의 타입과 같아야 한다 (타입은 검사하지 않는다 — 키 이름 공간으로 구분한다)
    template <class T>
    [[nodiscard]] std::shared_ptr<const T> get(std::string_view key) {
        return std::static_pointer_cast<const T>(getErased(key));
    }
    [[nodiscard]] bool contains(std::string_view key) const;
    bool erase(std::string_view key);
    // 지정한 접두사로 시작하는 항목을 모두 무효화한다 (마운트 변경 · 패치 전환 시 일관성 유지). 지운 항목 수
    usize invalidateByPrefix(std::string_view prefix);
    void clear();

    // 고정 — 쫓겨나지 않는다. 고정 수를 센다 (pin 두 번 = unpin 두 번)
    bool pin(std::string_view key);
    bool unpin(std::string_view key);

    void setBudget(u64 bytes);
    [[nodiscard]] u64 budget() const;
    [[nodiscard]] bool overBudget() const;
    // 예산을 맞춘다 (보통 자동). 쫓아낸 바이트
    u64 trim();
    // 지정한 바이트만큼 더 비운다 (메모리 압박 신호)
    u64 trimBy(u64 bytes);

    [[nodiscard]] CacheStats stats() const;
    void setEvictCallback(EvictCallback cb);

private:
    struct Entry {
        std::string key;
        std::shared_ptr<const void> value;
        u64 bytes = 0;
        u32 pins = 0;
        u64 uses = 0;
        Clock::time_point inserted;
    };
    using List = std::pmr::list<Entry>;
    // 잠금 안에서 target 바이트 이하가 될 때까지 쫓아낸다. 쫓아낸 (키, 바이트) 를 evicted 에
    void evictLocked(u64 target, std::vector<std::pair<std::string, u64>>& evicted);
    [[nodiscard]] bool expiredLocked(const Entry& e, Clock::time_point now) const;
    void notify(const std::vector<std::pair<std::string, u64>>& evicted);

    MemoryCacheOptions m_options;
    mutable std::mutex m_mutex;
    std::pmr::unsynchronized_pool_resource m_nodePool; // m_lru 보다 먼저 선언 (소멸 순서 보장)
    List m_lru{&m_nodePool};                           // 앞 = 가장 최근
    std::unordered_map<std::string_view, List::iterator> m_index;
    u64 m_bytes = 0;
    CacheStats m_stats;
    EvictCallback m_onEvict;
};

} // namespace thesoryta
