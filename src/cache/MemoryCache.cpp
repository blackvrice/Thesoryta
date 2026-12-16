#include <thesoryta/cache/MemoryCache.hpp>

#include <algorithm>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

bool MemoryCache::expiredLocked(const Entry& e, Clock::time_point now) const {
    return m_options.ttl.count() > 0 && e.pins == 0 && now - e.inserted > m_options.ttl;
}

void MemoryCache::putErased(std::string key, std::shared_ptr<const void> value, u64 bytes) {
    std::vector<std::pair<std::string, u64>> evicted;
    {
        std::lock_guard lock(m_mutex);
        u32 pins = 0;
        if (auto it = m_index.find(key); it != m_index.end()) {
            const auto node = it->second;
            pins = node->pins;
            m_bytes -= node->bytes;
            m_index.erase(it); // 키 (string_view) 가 노드를 가리키므로 노드보다 먼저
            m_lru.erase(node);
        }
        m_lru.push_front(Entry{std::move(key), std::move(value), bytes, pins, 1, Clock::now()});
        m_index.emplace(m_lru.front().key, m_lru.begin());
        m_bytes += bytes;
        evictLocked(m_options.budgetBytes, evicted);
    }
    notify(evicted);
}

std::shared_ptr<const void> MemoryCache::getErased(std::string_view key) {
    std::vector<std::pair<std::string, u64>> evicted;
    std::shared_ptr<const void> out;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_index.find(key);
        if (it == m_index.end()) {
            ++m_stats.misses;
            return nullptr;
        }
        const auto node = it->second;
        if (expiredLocked(*node, Clock::now())) {
            ++m_stats.misses;
            ++m_stats.expirations;
            m_bytes -= node->bytes;
            evicted.emplace_back(node->key, node->bytes);
            m_index.erase(it);
            m_lru.erase(node);
        } else {
            ++m_stats.hits;
            ++node->uses;
            m_lru.splice(m_lru.begin(), m_lru, node);
            out = node->value;
        }
    }
    notify(evicted);
    return out;
}

bool MemoryCache::contains(std::string_view key) const {
    std::lock_guard lock(m_mutex);
    return m_index.contains(key);
}

bool MemoryCache::erase(std::string_view key) {
    std::lock_guard lock(m_mutex);
    const auto it = m_index.find(key);
    if (it == m_index.end()) {
        return false;
    }
    const auto node = it->second;
    m_bytes -= node->bytes;
    m_index.erase(it);
    m_lru.erase(node);
    return true;
}

usize MemoryCache::invalidateByPrefix(std::string_view prefix) {
    std::lock_guard lock(m_mutex);
    usize removed = 0;
    for (auto it = m_lru.begin(); it != m_lru.end();) {
        if (it->key.starts_with(prefix)) {
            m_bytes -= it->bytes;
            m_index.erase(it->key);
            it = m_lru.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

void MemoryCache::clear() {
    std::lock_guard lock(m_mutex);
    m_index.clear();
    m_lru.clear();
    m_bytes = 0;
}

bool MemoryCache::pin(std::string_view key) {
    std::lock_guard lock(m_mutex);
    const auto it = m_index.find(key);
    if (it == m_index.end()) {
        return false;
    }
    ++it->second->pins;
    return true;
}

bool MemoryCache::unpin(std::string_view key) {
    std::vector<std::pair<std::string, u64>> evicted;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_index.find(key);
        if (it == m_index.end() || it->second->pins == 0) {
            return false;
        }
        --it->second->pins;
        evictLocked(m_options.budgetBytes, evicted);
    }
    notify(evicted);
    return true;
}

void MemoryCache::setBudget(u64 bytes) {
    std::vector<std::pair<std::string, u64>> evicted;
    {
        std::lock_guard lock(m_mutex);
        m_options.budgetBytes = bytes;
        evictLocked(bytes, evicted);
    }
    notify(evicted);
}

u64 MemoryCache::budget() const {
    std::lock_guard lock(m_mutex);
    return m_options.budgetBytes;
}

bool MemoryCache::overBudget() const {
    std::lock_guard lock(m_mutex);
    return m_bytes > m_options.budgetBytes;
}

u64 MemoryCache::trim() {
    std::vector<std::pair<std::string, u64>> evicted;
    {
        std::lock_guard lock(m_mutex);
        evictLocked(m_options.budgetBytes, evicted);
    }
    notify(evicted);
    u64 n = 0;
    for (const auto& e : evicted) {
        n += e.second;
    }
    return n;
}

u64 MemoryCache::trimBy(u64 bytes) {
    std::vector<std::pair<std::string, u64>> evicted;
    {
        std::lock_guard lock(m_mutex);
        const u64 target = m_bytes > bytes ? m_bytes - bytes : 0;
        evictLocked(std::min(target, m_options.budgetBytes), evicted);
    }
    notify(evicted);
    u64 n = 0;
    for (const auto& e : evicted) {
        n += e.second;
    }
    return n;
}

void MemoryCache::evictLocked(u64 target, std::vector<std::pair<std::string, u64>>& evicted) {
    if (m_bytes <= target) {
        return;
    }
    const auto now = Clock::now();
    auto evictable = [&](const Entry& e) {
        // 고정되지 않았고, 캐시 말고는 아무도 값을 쥐고 있지 않다 (참조 인식)
        return e.pins == 0 && e.value.use_count() <= 1;
    };
    auto drop = [&](List::iterator it) {
        m_bytes -= it->bytes;
        if (expiredLocked(*it, now)) {
            ++m_stats.expirations;
        } else {
            ++m_stats.evictions;
        }
        evicted.emplace_back(it->key, it->bytes);
        m_index.erase(it->key);
        m_lru.erase(it);
    };
    // 먼저 만료된 것
    for (auto it = m_lru.begin(); it != m_lru.end() && m_bytes > target;) {
        auto next = std::next(it);
        if (expiredLocked(*it, now) && evictable(*it)) {
            drop(it);
        }
        it = next;
    }
    if (m_options.policy == EvictionPolicy::Lru) {
        for (auto it = m_lru.end(); it != m_lru.begin() && m_bytes > target;) {
            --it;
            if (evictable(*it)) {
                auto victim = it;
                it = std::next(it); // 지운 뒤 같은 자리에서 다시 앞으로
                drop(victim);
            }
        }
        return;
    }
    // Lfu: 사용 수가 적은 순 (같으면 오래된 = 리스트 뒤쪽)
    std::vector<List::iterator> candidates;
    for (auto it = m_lru.begin(); it != m_lru.end(); ++it) {
        if (evictable(*it)) {
            candidates.push_back(it);
        }
    }
    // 방금 넣은 항목 (리스트 맨 앞) 은 마지막 후보 — 새 항목은 사용 수가 1 이라 늘 먼저 쫓겨나는 LFU 의 함정을 피한다
    std::stable_sort(candidates.begin(), candidates.end(), [&](const List::iterator& a, const List::iterator& b) {
        const bool af = a == m_lru.begin();
        const bool bf = b == m_lru.begin();
        if (af != bf) {
            return bf;
        }
        return a->uses < b->uses;
    });
    for (auto it : candidates) {
        if (m_bytes <= target) {
            break;
        }
        drop(it);
    }
}

void MemoryCache::notify(const std::vector<std::pair<std::string, u64>>& evicted) {
    if (evicted.empty()) {
        return;
    }
    EvictCallback cb;
    {
        std::lock_guard lock(m_mutex);
        cb = m_onEvict;
    }
    if (cb) {
        for (const auto& [k, b] : evicted) {
            cb(k, b);
        }
    }
}

CacheStats MemoryCache::stats() const {
    std::lock_guard lock(m_mutex);
    CacheStats s = m_stats;
    s.bytes = m_bytes;
    s.entries = m_lru.size();
    s.pinned = static_cast<u64>(std::count_if(m_lru.begin(), m_lru.end(), [](const Entry& e) { return e.pins > 0; }));
    return s;
}

void MemoryCache::setEvictCallback(EvictCallback cb) {
    std::lock_guard lock(m_mutex);
    m_onEvict = std::move(cb);
}

} // namespace thesoryta
