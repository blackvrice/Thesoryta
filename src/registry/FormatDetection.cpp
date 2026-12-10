#include <thesoryta/registry/FormatDetection.hpp>

#include <array>
#include <cstring>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

struct ExtType {
    std::string_view ext;
    std::string_view type;
};

constexpr std::array kExtensions = {
    ExtType{"png", "image"},      ExtType{"jpg", "image"},      ExtType{"jpeg", "image"},   ExtType{"bmp", "image"},
    ExtType{"tga", "image"},      ExtType{"tif", "image"},      ExtType{"tiff", "image"},   ExtType{"webp", "image"},
    ExtType{"exr", "image"},      ExtType{"hdr", "image"},      ExtType{"gif", "image"},    ExtType{"dds", "texture"},
    ExtType{"ktx", "texture"},    ExtType{"ktx2", "texture"},   ExtType{"gltf", "model"},   ExtType{"glb", "model"},
    ExtType{"obj", "model"},      ExtType{"ply", "model"},      ExtType{"stl", "model"},    ExtType{"fbx", "model"},
    ExtType{"wav", "audio"},      ExtType{"mp3", "audio"},      ExtType{"flac", "audio"},   ExtType{"ogg", "audio"},
    ExtType{"opus", "audio"},     ExtType{"mp4", "video"},      ExtType{"webm", "video"},   ExtType{"mkv", "video"},
    ExtType{"mov", "video"},      ExtType{"json", "json"},      ExtType{"xml", "xml"},      ExtType{"yaml", "text"},
    ExtType{"yml", "text"},       ExtType{"toml", "text"},      ExtType{"csv", "dataset"},  ExtType{"txt", "text"},
    ExtType{"md", "text"},        ExtType{"ttf", "font"},       ExtType{"otf", "font"},     ExtType{"woff", "font"},
    ExtType{"woff2", "font"},     ExtType{"hlsl", "shader"},    ExtType{"glsl", "shader"},  ExtType{"vert", "shader"},
    ExtType{"frag", "shader"},    ExtType{"comp", "shader"},    ExtType{"spv", "shader"},   ExtType{"dxil", "shader"},
    ExtType{"metal", "shader"},   ExtType{"wgsl", "shader"},    ExtType{"h5", "dataset"},   ExtType{"hdf5", "dataset"},
    ExtType{"npy", "dataset"},    ExtType{"parquet", "dataset"}, ExtType{"onnx", "ai.model"}, ExtType{"gguf", "ai.model"},
    ExtType{"safetensors", "ai.model"}, ExtType{"pdf", "document"}, ExtType{"ts", "text"},  ExtType{"js", "text"},
    ExtType{"lua", "text"},       ExtType{"bin", "binary"},
};

constexpr std::array<std::string_view, 15> kPrecompressed = {"png",  "jpg",  "jpeg", "webp", "ogg",  "opus", "mp3", "flac",
                                                             "mp4",  "webm", "mkv",  "mov",  "woff2", "gif", "zip"};

bool startsWith(std::span<const u8> h, std::string_view magic, usize at = 0) noexcept {
    return h.size() >= at + magic.size() && std::memcmp(h.data() + at, magic.data(), magic.size()) == 0;
}

DetectedFormat byContent(std::span<const u8> h) {
    using namespace std::string_view_literals;
    if (startsWith(h, "\x89PNG\r\n\x1a\n"sv)) {
        return {"image", "png", true};
    }
    if (startsWith(h, "\xFF\xD8\xFF"sv)) {
        return {"image", "jpeg", true};
    }
    if (startsWith(h, "GIF87a"sv) || startsWith(h, "GIF89a"sv)) {
        return {"image", "gif", true};
    }
    if (startsWith(h, "BM"sv) && h.size() >= 14) {
        return {"image", "bmp", true};
    }
    if (startsWith(h, "RIFF"sv) && startsWith(h, "WEBP"sv, 8)) {
        return {"image", "webp", true};
    }
    if (startsWith(h, "RIFF"sv) && startsWith(h, "WAVE"sv, 8)) {
        return {"audio", "wav", true};
    }
    if (startsWith(h, "\x76\x2f\x31\x01"sv)) {
        return {"image", "exr", true};
    }
    if (startsWith(h, "II*\0"sv) || startsWith(h, "MM\0*"sv)) {
        return {"image", "tiff", true};
    }
    if (startsWith(h, "DDS "sv)) {
        return {"texture", "dds", true};
    }
    if (startsWith(h, "\xABKTX 20\xBB\r\n\x1A\n"sv)) {
        return {"texture", "ktx2", true};
    }
    if (startsWith(h, "\xABKTX 11\xBB\r\n\x1A\n"sv)) {
        return {"texture", "ktx", true};
    }
    if (startsWith(h, "glTF"sv)) {
        return {"model", "glb", true};
    }
    if (startsWith(h, "OggS"sv)) {
        return {"audio", "ogg", true};
    }
    if (startsWith(h, "fLaC"sv)) {
        return {"audio", "flac", true};
    }
    if (startsWith(h, "ID3"sv) || (h.size() >= 2 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0)) {
        return {"audio", "mp3", true};
    }
    if (startsWith(h, "ftyp"sv, 4)) {
        return {"video", "mp4", true};
    }
    if (startsWith(h, "\x1A\x45\xDF\xA3"sv)) {
        return {"video", "webm", true}; // Matroska / WebM
    }
    if (startsWith(h, "\0\1\0\0"sv) || startsWith(h, "OTTO"sv) || startsWith(h, "true"sv)) {
        return {"font", "ttf", true};
    }
    if (startsWith(h, "wOFF"sv)) {
        return {"font", "woff", true};
    }
    if (startsWith(h, "wOF2"sv)) {
        return {"font", "woff2", true};
    }
    if (startsWith(h, "\x03\x02\x23\x07"sv)) {
        return {"shader", "spirv", true};
    }
    if (startsWith(h, "DXBC"sv)) {
        return {"shader", "dxil", true};
    }
    if (startsWith(h, "\x89HDF\r\n\x1a\n"sv)) {
        return {"dataset", "hdf5", true};
    }
    if (startsWith(h, "\x93NUMPY"sv)) {
        return {"dataset", "npy", true};
    }
    if (startsWith(h, "GGUF"sv)) {
        return {"ai.model", "gguf", true};
    }
    if (startsWith(h, "%PDF-"sv)) {
        return {"document", "pdf", true};
    }
    if (startsWith(h, "PK\3\4"sv)) {
        return {"binary", "zip", true};
    }
    if (startsWith(h, "TPACK\0\r\n"sv)) {
        return {"package", "tpack", true};
    }
    return {};
}

} // namespace

std::string_view typeForExtension(std::string_view extension) noexcept {
    for (const auto& e : kExtensions) {
        if (e.ext == extension) {
            return e.type;
        }
    }
    return {};
}

bool isPrecompressedFormat(std::string_view format) noexcept {
    for (const auto f : kPrecompressed) {
        if (f == format) {
            return true;
        }
    }
    return false;
}

DetectedFormat detectFormat(std::string_view extension, std::span<const u8> header) {
    DetectedFormat c = byContent(header);
    if (!c.typeName.empty()) {
        // 같은 종류의 다른 확장자 (jpg/jpeg · gltf 텍스트 · ttf/otf) 는 확장자 이름을 형식으로 남긴다
        if (typeForExtension(extension) == c.typeName && !extension.empty()) {
            c.format.assign(extension);
        }
        return c;
    }
    const std::string_view t = typeForExtension(extension);
    if (!t.empty()) {
        return {std::string(t), std::string(extension), false};
    }
    return {"binary", std::string(extension), false};
}

} // namespace thesoryta
