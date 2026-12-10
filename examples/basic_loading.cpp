// 기본: 폴더를 마운트하고, 훑어 등록하고, 비동기로 로드한다.
#include <cstdio>
#include <fstream>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/asset.hpp>

namespace fs = std::filesystem;
using namespace thesoryta;

int main() {
    const fs::path root = fs::temp_directory_path() / "thesoryta-example-basic";
    fs::remove_all(root);
    fs::create_directories(root / "config");
    std::ofstream(root / "config/game.json") << R"({"title":"Demo","speed":3})";
    std::ofstream(root / "readme.txt") << "Thesoryta example";

    // 1. 가상 파일 시스템
    auto vfs = std::make_shared<VirtualFileSystem>();
    auto provider = LocalFileProvider::create(root);
    if (!provider || !vfs->mount("assets://", *provider)) {
        std::fprintf(stderr, "mount failed\n");
        return 1;
    }

    // 2. 훑기 → 레지스트리 (사이드카가 없으면 경로에서 만든 id)
    auto scan = scanDirectory(root);
    if (!scan) {
        std::fprintf(stderr, "scan failed: %s\n", scan.error().message.c_str());
        return 1;
    }
    auto registry = std::make_shared<AssetRegistry>();
    (void)registry->addBatch(scan->assets);
    std::printf("registered %zu assets\n", registry->size());

    // 3. 관리자 — Worker 2 개, 게임 루프에서 update()
    axiontela::JobSystem jobs(2);
    auto manager = AssetManager::create({.vfs = vfs, .registry = registry, .jobs = &jobs});
    if (!manager) {
        return 1;
    }
    (*manager)->subscribe([](const AssetEvent& e) {
        std::printf("event: %s %s\n", std::string(assetEventKindName(e.kind)).c_str(), e.path.c_str());
    });
    auto config = (*manager)->load<TextAsset>("assets://config/game.json", LoadPriority::High);
    auto readme = (*manager)->load<BinaryAsset>("assets://readme.txt");
    for (int frame = 0; frame < 1000 && (config.pending() || readme.pending()); ++frame) {
        (*manager)->update(); // 한 프레임
    }
    if (!(*manager)->waitIdle() || !config.ready() || !readme.ready()) {
        std::fprintf(stderr, "load failed\n");
        return 1;
    }
    std::printf("config: %s\n", config.get()->text.c_str());
    std::printf("readme: %zu bytes\n", readme.get()->bytes.size());
    const auto s = (*manager)->stats();
    std::printf("memory: %llu bytes in %zu assets\n", static_cast<unsigned long long>(s.memoryBytes), s.ready);
    manager->reset();
    fs::remove_all(root);
    return 0;
}
