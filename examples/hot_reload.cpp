// 개발 중 Hot Reload: 파일을 고치면 다음 update() 에서 새 내용으로 바뀐다 (실패하면 옛 내용 유지).
#include <cstdio>
#include <fstream>
#include <thread>

#include <thesoryta/asset.hpp>

namespace fs = std::filesystem;
using namespace thesoryta;
using namespace std::chrono_literals;

int main() {
    const fs::path root = fs::temp_directory_path() / "thesoryta-example-hot-reload";
    fs::remove_all(root);
    fs::create_directories(root);
    std::ofstream(root / "dialog.txt") << "Version 1";

    auto vfs = std::make_shared<VirtualFileSystem>();
    (void)vfs->mount("assets://", *LocalFileProvider::create(root));
    FileWatcherOptions wo;
    wo.interval = 20ms;
    wo.debounce = 50ms; // 에디터가 여러 번 나눠 저장해도 한 번만
    auto watcher = FileWatcher::create(root, wo);
    auto manager = AssetManager::create({.vfs = vfs});
    if (!watcher || !manager) {
        return 1;
    }
    (*manager)->setHotReloadSource(watcher->get(), "assets://");
    (*manager)->subscribe([](const AssetEvent& e) {
        std::printf("event: %s %s\n", std::string(assetEventKindName(e.kind)).c_str(), e.path.c_str());
    });
    auto dialog = (*manager)->loadNow<TextAsset>("assets://dialog.txt");
    if (!dialog) {
        return 1;
    }
    std::printf("loaded: %s (version %llu)\n", dialog->get()->text.c_str(), static_cast<unsigned long long>(dialog->version()));
    (void)(*watcher)->start();

    std::ofstream(root / "dialog.txt", std::ios::trunc) << "Version 2 — edited while running";
    for (int frame = 0; frame < 400 && dialog->version() < 2; ++frame) {
        (*manager)->update();
        std::this_thread::sleep_for(5ms);
    }
    (*watcher)->stop();
    std::printf("now: %s (version %llu)\n", dialog->get()->text.c_str(), static_cast<unsigned long long>(dialog->version()));
    const bool ok = dialog->version() == 2;
    *dialog = {};
    manager->reset();
    fs::remove_all(root);
    return ok ? 0 : 1;
}
