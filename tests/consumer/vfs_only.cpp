// Thesoryta::VFS 만 링크한다.
#include <cstdio>

#include <thesoryta/vfs/MemoryFileProvider.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>

int main() {
    thesoryta::VirtualFileSystem vfs;
    auto mem = std::make_shared<thesoryta::MemoryFileProvider>();
    if (!mem->add("a/b.txt", std::string_view("consumer"))) {
        return 1;
    }
    if (!vfs.mount("data://", mem)) {
        return 1;
    }
    auto text = vfs.readText("data://a/./x/../b.txt");
    if (!text || *text != "consumer") {
        std::fprintf(stderr, "vfs read failed\n");
        return 1;
    }
    if (thesoryta::VirtualPath::parse("data://../escape")) {
        return 1;
    }
    std::printf("consumer_vfs OK\n");
    return 0;
}
