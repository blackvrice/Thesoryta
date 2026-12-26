// 프로젝트 폴더 → 훑기 · 등록 → 의존 검사 → 패키지 빌드 → 패키지 마운트 → 관리자로 로드 (모든 모듈을 함께)
#include <doctest/doctest.h>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/asset.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::TempDir;

namespace {

struct Level {
    std::string body;
    std::shared_ptr<const TextAsset> palette;
};

class LevelLoader final : public IAssetLoader {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "level"; }
    [[nodiscard]] std::type_index resultType() const noexcept override { return typeid(Level); }
    [[nodiscard]] std::vector<std::string> typeNames() const override { return {"level"}; }
    [[nodiscard]] Result<LoadResult> load(const LoadContext& ctx) const override {
        auto l = std::make_shared<Level>();
        l->body.assign(reinterpret_cast<const char*>(ctx.bytes.data()), ctx.bytes.size());
        if (ctx.metadata != nullptr) {
            for (const auto& d : ctx.metadata->dependencies) {
                l->palette = ctx.dependency<TextAsset>(d.id);
            }
        }
        const u64 bytes = l->body.size(); // 인자 평가 순서는 정해져 있지 않다 — l 을 옮기기 전에 읽는다
        return makeLoadResult<Level>(std::move(l), bytes);
    }
};

} // namespace

TEST_CASE("end to end: scan, register, package, mount, load") {
    TempDir project;
    project.write("assets/palettes/forest.txt", "green,brown");
    project.write("assets/levels/forest.level", "trees=40");
    project.write("assets/music/theme.ogg", "OggS fake");

    // 1. 안정 id 를 사이드카로 준다 (첫 훑기 → assignSidecarIds)
    auto first = scanDirectory(project / "assets");
    REQUIRE(first);
    CHECK(first->unidentified.size() == 3);
    auto written = assignSidecarIds(project / "assets", *first);
    REQUIRE(written);
    CHECK(*written == 3);

    // 2. 레벨이 팔레트를 Required 로 쓴다 (사이드카 고치기)
    auto rescan = scanDirectory(project / "assets");
    REQUIRE(rescan);
    REQUIRE(rescan->ok());
    REQUIRE(rescan->unidentified.empty());
    AssetMetadata palette;
    AssetMetadata level;
    for (const auto& a : rescan->assets) {
        if (a.virtualPath == "assets://palettes/forest.txt") {
            palette = a;
        } else if (a.virtualPath == "assets://levels/forest.level") {
            level = a;
        }
    }
    REQUIRE(palette.id.valid());
    REQUIRE(level.id.valid());
    AssetMetadata levelSidecar = level;
    levelSidecar.typeName = "level";
    levelSidecar.dependencies.push_back({palette.id, DependencyKind::Required, palette.contentHash});
    project.write("assets/levels/forest.level.tmeta", writeSidecar(levelSidecar));

    auto scan = scanDirectory(project / "assets");
    REQUIRE(scan);
    REQUIRE(scan->ok());
    auto registry = std::make_shared<AssetRegistry>();
    REQUIRE(registry->addBatch(scan->assets));
    CHECK(registry->size() == 3);

    // 3. 의존 그래프: 순환 · 빠진 것 · 버전 차이 없음
    DependencyGraph graph;
    for (const auto& a : scan->assets) {
        graph.setDependencies(a.id, a.dependencies);
    }
    CHECK(graph.findCycles().empty());
    CHECK(graph.findMissing([&](AssetId id) { return registry->contains(id); }).empty());
    const AssetId root = level.id;
    auto order = graph.loadOrder(std::span(&root, 1));
    REQUIRE(order);
    REQUIRE(order->size() == 2);
    CHECK((*order)[0] == palette.id);

    // 4. 패키지 (병렬 빌드) 와 검증
    axiontela::JobSystem jobs(2);
    PackageBuilder builder;
    auto added = builder.addDirectory(project / "assets");
    REQUIRE(added);
    CHECK(*added == 3);
    auto built = builder.build({.output = project / "out/game.tpack", .name = "game", .version = "1.0.0", .jobs = &jobs});
    REQUIRE(built);
    auto pack = PackageReader::open(project / "out/game.tpack");
    REQUIRE(pack);
    CHECK((*pack)->verify(&jobs).ok());
    const PackageEntry* packedLevel = (*pack)->find("levels/forest.level");
    REQUIRE(packedLevel != nullptr);
    CHECK(packedLevel->id == level.id); // 사이드카 id 가 패키지에 남는다
    auto packedMeta = (*pack)->metadata(*packedLevel);
    REQUIRE(packedMeta);
    REQUIRE(packedMeta->has_value());
    CHECK((*packedMeta)->dependencies.size() == 1);

    // 5. 원본 폴더 없이 패키지만으로 실행
    std::filesystem::remove_all(project / "assets");
    auto vfs = std::make_shared<VirtualFileSystem>();
    REQUIRE(vfs->mount("assets://", std::make_shared<PackageFileProvider>(*pack)));
    auto runtimeRegistry = std::make_shared<AssetRegistry>();
    for (const auto& e : (*pack)->entries()) {
        auto m = (*pack)->metadata(e);
        REQUIRE(m);
        REQUIRE(m->has_value());
        REQUIRE(runtimeRegistry->add(**m));
    }
    auto mgr = AssetManager::create({.vfs = vfs, .registry = runtimeRegistry, .jobs = &jobs});
    REQUIRE(mgr);
    REQUIRE((*mgr)->addLoader(std::make_shared<LevelLoader>()));
    auto lvl = (*mgr)->loadNow<Level>(level.id);
    REQUIRE(lvl);
    CHECK(lvl->get()->body == "trees=40");
    REQUIRE(lvl->get()->palette);
    CHECK(lvl->get()->palette->text == "green,brown");
    auto music = (*mgr)->loadNow<BinaryAsset>("assets://music/theme.ogg");
    REQUIRE(music);
    CHECK(music->get()->bytes.size() == 9);

    // 6. 디스크 캐시: 가공 결과를 내용 · 설정 키로 저장하고 다시 꺼낸다
    auto cache = DiskCache::open(project / "cache");
    REQUIRE(cache);
    const ContentHash key = CacheKeyBuilder("level.baked").source(packedLevel->contentHash).importer("level", 1).build();
    const std::string baked = "baked:" + lvl->get()->body;
    REQUIRE((*cache)->put(key, test::bytesOf(baked)));
    auto hit = (*cache)->get(key);
    REQUIRE(hit);
    REQUIRE(hit->has_value());
    CHECK(test::textOf(**hit) == baked);
}
