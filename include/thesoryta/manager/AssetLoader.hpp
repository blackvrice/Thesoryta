#pragma once
// 로더 인터페이스와 기본 로더 (Manager).
//
// 로더 = 파일 바이트 → 실행용 객체. 한 로더는 한 결과 타입 (resultType) 을 만들고, 받는 에셋 종류 (typeNames — 메타데이터의
// typeName 또는 확장자에서 정한 종류, "*" = 모두) 를 밝힌다. AssetManager::load<T> 는 T 를 만드는 로더 중 그 에셋 종류를
// 받는 것을 고른다 (종류가 맞는 것 → "*" 순서, 같으면 먼저 등록한 것).
//
// 로더는 Worker 스레드에서 불린다 — load 는 상태 없이 (또는 스스로 잠그며) 여러 스레드에서 동시에 불려도 되어야 한다.
// 이미지 · 오디오 · 모델 디코딩은 이 SDK 에 없다 — 사용자 로더나 선택 어댑터 (GraphicsSDK · Sonoryta) 가 한다
// (docs/ARCHITECTURE.md · docs/DEPENDENCIES.md).

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Limits.hpp>
#include <thesoryta/registry/Metadata.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace detail {
struct AssetSlot;
[[nodiscard]] std::shared_ptr<const void> slotObject(const AssetSlot& slot, std::type_index type);
} // namespace detail

struct LoadResult {
    std::shared_ptr<const void> object;
    std::type_index type = typeid(void);
    u64 memoryBytes = 0; // 메모리 예산 계산용 (로더가 추정)
};

template <class T>
[[nodiscard]] LoadResult makeLoadResult(std::shared_ptr<const T> object, u64 memoryBytes) {
    return LoadResult{std::static_pointer_cast<const void>(std::move(object)), typeid(T), memoryBytes};
}

class LoadContext {
public:
    AssetId id;
    std::string_view virtualPath;
    std::string_view typeName;
    const AssetMetadata* metadata = nullptr; // 레지스트리에 있으면
    std::span<const u8> bytes;               // 파일 전체 (maxFileBytes 이하)
    const SecurityLimits* limits = nullptr;

    // 먼저 로드된 Required 의존 에셋 (타입이 다르거나 없으면 nullptr)
    template <class T>
    [[nodiscard]] std::shared_ptr<const T> dependency(AssetId dep) const {
        for (const auto& [depId, slot] : m_dependencies) {
            if (depId == dep && slot) {
                return std::static_pointer_cast<const T>(detail::slotObject(*slot, typeid(T)));
            }
        }
        return nullptr;
    }

    std::vector<std::pair<AssetId, std::shared_ptr<detail::AssetSlot>>> m_dependencies; // 관리자가 채운다
};

class IAssetLoader {
public:
    virtual ~IAssetLoader() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual std::type_index resultType() const noexcept = 0;
    [[nodiscard]] virtual std::vector<std::string> typeNames() const = 0;
    [[nodiscard]] virtual Result<LoadResult> load(const LoadContext& context) const = 0;
};

// --- 기본 로더 -----------------------------------------------------------------

// 바이트 그대로 (모든 종류)
struct BinaryAsset {
    std::vector<u8> bytes;
};

// UTF-8 텍스트 (BOM 제거 · 엄격한 UTF-8 검사). 종류: text json xml yaml toml csv shader document 와 "*"
struct TextAsset {
    std::string text;
};

class BinaryLoader final : public IAssetLoader {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "binary"; }
    [[nodiscard]] std::type_index resultType() const noexcept override { return typeid(BinaryAsset); }
    [[nodiscard]] std::vector<std::string> typeNames() const override { return {"*"}; }
    [[nodiscard]] Result<LoadResult> load(const LoadContext& context) const override;
};

class TextLoader final : public IAssetLoader {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "text"; }
    [[nodiscard]] std::type_index resultType() const noexcept override { return typeid(TextAsset); }
    [[nodiscard]] std::vector<std::string> typeNames() const override {
        return {"text", "json", "xml", "yaml", "toml", "csv", "shader", "document", "*"};
    }
    [[nodiscard]] Result<LoadResult> load(const LoadContext& context) const override;
};

} // namespace thesoryta
