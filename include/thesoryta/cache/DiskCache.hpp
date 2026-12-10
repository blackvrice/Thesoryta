#pragma once
// 디스크 캐시 (Cache) — 내용 주소 (키 = ContentHash) 파생 데이터 저장소. docs/ARCHITECTURE.md 8.2.
//
//   auto cache = DiskCache::open("./.thesoryta/cache/derived");
//   cache->put(key, bytes);                    // 원자적 쓰기 (임시 파일 → 이름 바꾸기)
//   if (auto hit = cache->get(key)) use(*hit); // 머리 · 크기 · SHA-256 을 확인한다 — 손상 · 반쯤 쓴 항목은 지우고 miss
//
// 파일: <root>/<키 앞 2 글자>/<키 64 글자>.tcache
//   magic "TCACHE\0\n" (8) · format u32 (1) · payload bytes u64 · payload SHA-256 (32) · payload
// 캐시 버전: 형식이 바뀌면 format 이 오르고 옛 항목은 miss 로 지운다. cleanup(maxBytes) 는 오래된 (수정 시각) 것부터 지운다.
//
// 스레드 안전 · 프로세스 안전: 같은 키를 여러 스레드 · 프로세스가 동시에 써도 된다 — 각자 임시 파일에 쓰고 이름 바꾸기
// 하나로 바꾸며, 읽는 쪽은 언제나 완전한 파일 하나를 본다 (내용은 키가 같으면 같다).

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <thesoryta/core/ContentHash.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct DiskCacheStats {
    u64 entries = 0;
    u64 bytes = 0;
};

class DiskCache {
public:
    [[nodiscard]] static Result<std::unique_ptr<DiskCache>> open(const std::filesystem::path& root, u64 maxEntryBytes = u64{1} << 32);

    Result<void> put(const ContentHash& key, std::span<const u8> bytes);
    // 없거나 손상이면 nullopt (손상 항목은 지운다). I/O 오류만 Error
    [[nodiscard]] Result<std::optional<std::vector<u8>>> get(const ContentHash& key);
    [[nodiscard]] bool contains(const ContentHash& key) const;
    Result<void> remove(const ContentHash& key);
    // 전체를 훑어 손상 항목을 지운다. 지운 개수
    [[nodiscard]] Result<u64> verifyAll();
    // 전체 크기가 maxBytes 이하가 되도록 오래된 것부터 지운다. 지운 바이트
    [[nodiscard]] Result<u64> cleanup(u64 maxBytes);
    [[nodiscard]] Result<DiskCacheStats> stats() const;
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return m_root; }

    DiskCache(std::filesystem::path root, u64 maxEntryBytes) : m_root(std::move(root)), m_maxEntryBytes(maxEntryBytes) {}

private:
    [[nodiscard]] std::filesystem::path pathFor(const ContentHash& key) const;
    std::filesystem::path m_root;
    u64 m_maxEntryBytes;
};

} // namespace thesoryta
