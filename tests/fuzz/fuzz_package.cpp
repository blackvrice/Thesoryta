// 결정적 변형 퍼저: 올바른 패키지를 무작위로 바꿔 열기 · 읽기 · 검증이 충돌 없이 실패하는지 본다.
//   ThesorytaFuzzPackage <반복 수> [씨앗]
// libFuzzer 가 있으면 THESORYTA_LIBFUZZER 로 LLVMFuzzerTestOneInput 진입점을 쓴다 (tests/fuzz/README.md).
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <string>

#include <thesoryta/package/Package.hpp>

#include "support/RleCodec.hpp"

using namespace thesoryta;

namespace {

std::filesystem::path g_file;

void exercise(const std::vector<u8>& bytes) {
    {
        std::ofstream o(g_file, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    auto r = PackageReader::open(g_file, {.codecs = test::codecsWithRle()});
    if (!r) {
        return;
    }
    const auto& pack = **r;
    for (const auto& e : pack.entries()) {
        (void)pack.read(e);
        std::vector<u8> dst(777);
        (void)pack.readRange(e, e.size / 3, dst);
        (void)pack.metadata(e);
    }
    (void)pack.verify();
    (void)pack.listDirectory("");
}

std::vector<u8> seedPackage(const std::filesystem::path& dir) {
    PackageBuilder b;
    std::vector<u8> zeros(5000, 0);
    std::vector<u8> mixed(3000);
    for (usize i = 0; i < mixed.size(); ++i) {
        mixed[i] = static_cast<u8>(i * 7 / 13);
    }
    AssetMetadata m;
    m.id = AssetId::fromParts(1, 2);
    m.typeName = "text";
    m.tags = {"a", "b"};
    m.properties.emplace("image.width", PropertyValue{i64{64}});
    (void)b.addBytes("dir/zeros.bin", zeros, {.metadata = m});
    (void)b.addBytes("dir/mixed.bin", mixed);
    (void)b.addBytes("top.txt", std::vector<u8>{'h', 'i'});
    const auto out = dir / "fuzz-seed.tpack";
    auto built = b.build({.output = out, .chunkBytes = 1024, .codec = test::kRleCodecId, .codecs = test::codecsWithRle()});
    if (!built) {
        std::fprintf(stderr, "seed build failed: %s\n", built.error().message.c_str());
        std::exit(2);
    }
    std::ifstream in(out, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

} // namespace

#ifdef THESORYTA_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (g_file.empty()) {
        g_file = std::filesystem::temp_directory_path() / ("thesoryta-fuzz-" + AssetId::generate().toString().substr(0, 8));
    }
    exercise(std::vector<u8>(data, data + size));
    return 0;
}
#else
int main(int argc, char** argv) {
    const long iterations = argc > 1 ? std::strtol(argv[1], nullptr, 10) : 1000;
    const unsigned seed = argc > 2 ? static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)) : 12345u;
    const auto dir = std::filesystem::temp_directory_path() / ("thesoryta-fuzz-" + AssetId::generate().toString().substr(0, 8));
    std::filesystem::create_directories(dir);
    g_file = dir / "case.tpack";
    const auto base = seedPackage(dir);
    std::mt19937 rng(seed);
    long opened = 0;
    for (long i = 0; i < iterations; ++i) {
        auto bytes = base;
        const int edits = 1 + static_cast<int>(rng() % 8);
        for (int k = 0; k < edits; ++k) {
            switch (rng() % 6) {
            case 0: // 바이트 바꾸기
                bytes[rng() % bytes.size()] = static_cast<u8>(rng());
                break;
            case 1: // 비트 뒤집기
                bytes[rng() % bytes.size()] ^= static_cast<u8>(1u << (rng() % 8));
                break;
            case 2: // 자르기
                bytes.resize(rng() % bytes.size());
                break;
            case 3: // 끼워 넣기
                bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(rng() % (bytes.size() + 1)), static_cast<u8>(rng()));
                break;
            case 4: // 목차 쪽 (끝 부분) 집중
                if (bytes.size() > 64) {
                    bytes[bytes.size() - 1 - rng() % 64] = static_cast<u8>(rng());
                }
                break;
            default: // 머리 집중
                if (bytes.size() > 128) {
                    bytes[rng() % 128] = static_cast<u8>(rng());
                }
                break;
            }
            if (bytes.empty()) {
                bytes.push_back(0);
            }
        }
        exercise(bytes);
        opened += PackageReader::open(g_file).has_value() ? 1 : 0;
    }
    exercise(base);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::printf("fuzz_package: %ld cases, %ld still opened (checksum-consistent), no crash\n", iterations, opened);
    return 0;
}
#endif
