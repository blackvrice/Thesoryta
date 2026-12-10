#pragma once
// 가상 경로 (VFS). docs/ARCHITECTURE.md 5장.
//
//   "<scheme>://<relative path>"   예) assets://textures/player.png · engine://shaders/default.shader
//
// 정규화 규칙 (모든 운영체제에서 같은 결과 — 어느 OS 에서 만든 프로젝트도 같은 경로로 읽힌다):
//   - scheme 은 [a-z][a-z0-9+.-]* (소문자). 경로는 유효한 UTF-8.
//   - '\' 는 '/' 로 바꾼다. 빈 단계 · "." 를 없앤다. ".." 는 앞 단계를 지운다 — 루트 위로 올라가면 오류 (경로 탈출).
//   - 제어 문자 (U+0000..U+001F, U+007F) · ':' · '*' '?' '"' '<' '>' '|' 를 거절한다 (드라이브 문자 · NTFS 스트림 · 와일드카드).
//   - 단계 끝의 '.' · ' ' 를 거절한다 (Windows 가 조용히 지워 다른 파일과 겹친다).
//   - Windows 예약 장치 이름 (CON PRN AUX NUL COM1-9 LPT1-9, 확장자가 붙어도) 을 거절한다.
//   - 대소문자를 보존하고 구분한다. 대소문자를 구분하지 않는 파일 시스템에서의 처리는 LocalFileProvider (enforceCase).
//   - 유니코드 정규화 (NFC/NFD) 는 하지 않는다 — 바이트 그대로 비교한다 (docs/ARCHITECTURE.md 5.4 의 한계).
//
//   auto p = thesoryta::VirtualPath::parse("assets://textures\\..\\audio//bgm.ogg"); // assets://audio/bgm.ogg
//   p->scheme() == "assets", p->path() == "audio/bgm.ogg"
//
// 스레드 안전: 값 타입.

#include <compare>
#include <string>
#include <string_view>

#include <thesoryta/core/Limits.hpp>
#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class VirtualPath {
public:
    VirtualPath() = default;

    // 전체 가상 경로 ("scheme://path") 를 정규화한다
    [[nodiscard]] static Result<VirtualPath> parse(std::string_view text, const SecurityLimits& limits = defaultLimits());
    // scheme 과 상대 경로를 따로
    [[nodiscard]] static Result<VirtualPath> make(std::string_view scheme, std::string_view relative,
                                                  const SecurityLimits& limits = defaultLimits());

    [[nodiscard]] const std::string& scheme() const noexcept { return m_scheme; }
    [[nodiscard]] const std::string& path() const noexcept { return m_path; } // 빈 문자열 = scheme 의 루트
    [[nodiscard]] std::string toString() const { return m_scheme + "://" + m_path; }
    [[nodiscard]] bool isRoot() const noexcept { return m_path.empty(); }
    [[nodiscard]] bool empty() const noexcept { return m_scheme.empty(); }

    // 마지막 단계 ("player.png"), 확장자 (소문자, 점 없이 — "png"), 부모 경로
    [[nodiscard]] std::string_view filename() const noexcept;
    [[nodiscard]] std::string extension() const;
    [[nodiscard]] VirtualPath parent() const;
    // 상대 경로를 붙인다 (정규화 포함)
    [[nodiscard]] Result<VirtualPath> join(std::string_view relative, const SecurityLimits& limits = defaultLimits()) const;
    // prefix 가 이 경로의 단계 단위 접두사인가 ("a/b" 는 "a/bc" 의 접두사가 아니다)
    [[nodiscard]] bool startsWith(const VirtualPath& prefix) const noexcept;

    friend bool operator==(const VirtualPath&, const VirtualPath&) = default;
    friend auto operator<=>(const VirtualPath&, const VirtualPath&) = default;

private:
    std::string m_scheme;
    std::string m_path;
};

// 상대 경로만 정규화한다 ("a\\b/./c" → "a/b/c"). 위 규칙과 같다
[[nodiscard]] Result<std::string> normalizeRelativePath(std::string_view relative,
                                                        const SecurityLimits& limits = defaultLimits());
// 경로 단계 하나가 이식 가능한가 (위 규칙). 아니면 이유
[[nodiscard]] Result<void> checkPathSegment(std::string_view segment);
// 엄격한 UTF-8 검사 (overlong · 서로게이트 · 0x10FFFF 초과 거절)
[[nodiscard]] bool isValidUtf8(std::string_view text) noexcept;

} // namespace thesoryta
