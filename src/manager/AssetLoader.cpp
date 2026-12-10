#include <thesoryta/manager/AssetLoader.hpp>
#include <thesoryta/manager/AssetManager.hpp>

#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

std::shared_ptr<const void> detail::slotObject(const AssetSlot& slot, std::type_index type) {
    if (slot.type != type) {
        return nullptr;
    }
    std::lock_guard lock(slot.mutex);
    return slot.object;
}

Result<LoadResult> BinaryLoader::load(const LoadContext& context) const {
    auto asset = std::make_shared<BinaryAsset>();
    asset->bytes.assign(context.bytes.begin(), context.bytes.end());
    const u64 bytes = asset->bytes.capacity() + sizeof(BinaryAsset);
    return makeLoadResult<BinaryAsset>(std::move(asset), bytes);
}

Result<LoadResult> TextLoader::load(const LoadContext& context) const {
    std::string_view text(reinterpret_cast<const char*>(context.bytes.data()), context.bytes.size());
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    if (!isValidUtf8(text)) {
        return makeError(ErrorCode::ParseError, "text asset is not valid UTF-8", std::string(context.virtualPath));
    }
    auto asset = std::make_shared<TextAsset>();
    asset->text.assign(text);
    const u64 bytes = asset->text.capacity() + sizeof(TextAsset);
    return makeLoadResult<TextAsset>(std::move(asset), bytes);
}

} // namespace thesoryta
