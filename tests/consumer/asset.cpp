// Thesoryta::Asset (전체) — 패키지를 만들고 마운트해 관리자로 읽는다.
#include <cstdio>
#include <filesystem>

#include <thesoryta/asset.hpp>

int main() {
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / ("thesoryta-consumer-" + thesoryta::AssetId::generate().toString() + ".tpack");
    thesoryta::PackageBuilder b;
    if (!b.addBytes("hello.txt", std::vector<thesoryta::u8>{'h', 'i'})) {
        return 1;
    }
    if (!b.build({.output = file, .name = "consumer"})) {
        return 1;
    }
    int rc = 1;
    {
        auto pack = thesoryta::PackageReader::open(file);
        if (pack && (*pack)->verify().ok()) {
            auto vfs = std::make_shared<thesoryta::VirtualFileSystem>();
            (void)vfs->mount("assets://", std::make_shared<thesoryta::PackageFileProvider>(*pack));
            auto mgr = thesoryta::AssetManager::create({.vfs = vfs});
            if (mgr) {
                auto h = (*mgr)->loadNow<thesoryta::TextAsset>("assets://hello.txt");
                if (h && h->get()->text == "hi") {
                    std::printf("consumer_asset OK (Thesoryta %s)\n", THESORYTA_VERSION_STRING);
                    rc = 0;
                }
            }
        }
    }
    std::error_code ec;
    fs::remove(file, ec);
    return rc;
}
