#pragma once
// 시험용 임시 폴더 — 소멸 때 지운다. 이름은 고유 (프로세스 id 대신 무작위 128 비트).
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

#include <thesoryta/core/Ids.hpp>

namespace thesoryta::test {

class TempDir {
public:
    TempDir() {
        m_path = std::filesystem::temp_directory_path() / ("thesoryta-test-" + AssetId::generate().toString().substr(0, 12));
        std::filesystem::create_directories(m_path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }
    [[nodiscard]] std::filesystem::path operator/(std::string_view rel) const { return m_path / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(rel.data()), rel.size())); }

    void write(std::string_view rel, std::string_view content) const {
        const auto p = *this / rel;
        std::filesystem::create_directories(p.parent_path());
        std::ofstream out(p, std::ios::binary);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

private:
    std::filesystem::path m_path;
};

inline std::span<const u8> bytesOf(std::string_view s) {
    return {reinterpret_cast<const u8*>(s.data()), s.size()};
}
inline std::string textOf(std::span<const u8> b) {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}

} // namespace thesoryta::test
