// 배포: 폴더를 .tpack 으로 묶고, 검증하고, 패키지와 패치를 VFS 에 겹쳐 마운트한다.
#include <cstdio>
#include <fstream>

#include <thesoryta/asset.hpp>

namespace fs = std::filesystem;
using namespace thesoryta;

int main() {
    const fs::path root = fs::temp_directory_path() / "thesoryta-example-package";
    fs::remove_all(root);
    fs::create_directories(root / "v1/text");
    fs::create_directories(root / "v2/text");
    std::ofstream(root / "v1/text/greeting.txt") << "Hello";
    std::ofstream(root / "v1/text/farewell.txt") << "Bye";
    std::ofstream(root / "v2/text/greeting.txt") << "Hello, patched world";

    PackageBuilder base;
    if (!base.addDirectory(root / "v1")) {
        return 1;
    }
    auto built = base.build({.output = root / "game.tpack", .name = "game", .version = "1.0.0"});
    if (!built) {
        std::fprintf(stderr, "build failed: %s\n", built.error().message.c_str());
        return 1;
    }
    std::printf("base: %llu assets, %llu bytes\n", static_cast<unsigned long long>(built->entries),
                static_cast<unsigned long long>(built->info.fileBytes));

    PackageBuilder patch;
    if (!patch.addDirectory(root / "v2")) {
        return 1;
    }
    PackageBuildOptions po{.output = root / "patch-1.0.1.tpack", .name = "game-patch", .version = "1.0.1", .kind = PackageKind::Patch};
    po.dependencies.push_back({PackageId::fromName("game"), "game", "1.0.0"});
    if (!patch.build(po)) {
        return 1;
    }

    auto basePack = PackageReader::open(root / "game.tpack");
    auto patchPack = PackageReader::open(root / "patch-1.0.1.tpack");
    if (!basePack || !patchPack) {
        return 1;
    }
    if (!(*basePack)->verify().ok()) {
        std::fprintf(stderr, "verification failed\n");
        return 1;
    }
    const auto diff = diffPackages(**basePack, **patchPack);
    std::printf("patch changes %zu asset(s), %llu new bytes\n", diff.changed.size(),
                static_cast<unsigned long long>(diff.newChunkBytes));

    VirtualFileSystem vfs;
    (void)vfs.mount("assets://", std::make_shared<PackageFileProvider>(*basePack));
    (void)vfs.mount("assets://", std::make_shared<PackageFileProvider>(*patchPack), {.priority = 10});
    auto greeting = vfs.readText("assets://text/greeting.txt");
    auto farewell = vfs.readText("assets://text/farewell.txt");
    if (!greeting || !farewell) {
        return 1;
    }
    std::printf("greeting (from patch): %s\nfarewell (from base): %s\n", greeting->c_str(), farewell->c_str());
    basePack->reset();
    patchPack->reset();
    fs::remove_all(root);
    return *greeting == "Hello, patched world" ? 0 : 1;
}
