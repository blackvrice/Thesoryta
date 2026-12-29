#pragma once
// 에셋 번들 매니페스트 (Registry 모듈, v0.3.0).
// 논리 번들 단위로 에셋 목록·태그·의존성을 묶어 관리하고, 누락 의존성 및 총 용량을 검증한다.

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

/// 번들에 포함된 단일 에셋 항목.
struct AssetBundleEntry {
    AssetId id{};
    std::string virtualPath;
    u64 sizeBytes = 0;
    std::vector<std::string> tags;
    std::vector<AssetId> dependencies;
};

/// 에셋 번들 매니페스트.
/// 태그 기반 쿼리, 총 용량 계산, 번들 내부 누락 의존성 검사를 제공한다.
class AssetBundleManifest {
public:
    AssetBundleManifest() = default;
    explicit AssetBundleManifest(std::string bundleName) : m_name(std::move(bundleName)) {}

    [[nodiscard]] std::string_view name() const noexcept { return m_name; }

    /// 에셋 항목을 추가한다. 이미 동일한 AssetId가 존재하면 false를 반환한다.
    bool addEntry(AssetBundleEntry entry) {
        if (!entry.id.valid()) {
            return false;
        }
        const std::string key = entry.id.toString();
        if (m_index.contains(key)) {
            return false;
        }
        m_index.emplace(key, m_entries.size());
        m_entries.push_back(std::move(entry));
        return true;
    }

    /// AssetId로 항목을 조회한다.
    [[nodiscard]] const AssetBundleEntry* find(AssetId id) const {
        auto it = m_index.find(id.toString());
        return it == m_index.end() ? nullptr : &m_entries[it->second];
    }

    /// 지정 태그를 가진 모든 에셋 항목 포인터를 반환한다.
    [[nodiscard]] std::vector<const AssetBundleEntry*> queryByTag(std::string_view tag) const {
        std::vector<const AssetBundleEntry*> result;
        for (const auto& entry : m_entries) {
            if (std::find(entry.tags.begin(), entry.tags.end(), tag) != entry.tags.end()) {
                result.push_back(&entry);
            }
        }
        return result;
    }

    /// 번들 내 모든 에셋의 총 바이트 크기를 반환한다.
    [[nodiscard]] u64 totalBytes() const noexcept {
        u64 sum = 0;
        for (const auto& entry : m_entries) {
            sum += entry.sizeBytes;
        }
        return sum;
    }

    /// 번들 내 에셋들이 참조하지만 현재 번들에 포함되지 않은 누락 의존성 ID 목록을 반환한다.
    [[nodiscard]] std::vector<AssetId> findMissingDependencies() const {
        std::vector<AssetId> missing;
        std::unordered_set<std::string> seen;
        for (const auto& entry : m_entries) {
            for (const auto& dep : entry.dependencies) {
                if (!dep.valid()) {
                    continue;
                }
                const std::string key = dep.toString();
                if (!m_index.contains(key) && seen.insert(key).second) {
                    missing.push_back(dep);
                }
            }
        }
        return missing;
    }

    [[nodiscard]] usize size() const noexcept { return m_entries.size(); }
    [[nodiscard]] const std::vector<AssetBundleEntry>& entries() const noexcept { return m_entries; }

private:
    std::string m_name;
    std::vector<AssetBundleEntry> m_entries;
    std::unordered_map<std::string, usize> m_index;
};

} // namespace thesoryta::inline THESORYTA_ABI_NAMESPACE
