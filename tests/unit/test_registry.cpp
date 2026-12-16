#include <doctest/doctest.h>

#include <atomic>
#include <thread>

#include <thesoryta/registry/AssetRegistry.hpp>

using namespace thesoryta;

namespace {
AssetMetadata asset(std::string path, std::string type, std::vector<std::string> tags = {}, std::string content = "x") {
    AssetMetadata m;
    m.id = AssetId::fromPath(path);
    m.virtualPath = path;
    m.name = path.substr(path.rfind('/') + 1);
    m.typeName = std::move(type);
    m.tags = std::move(tags);
    m.contentHash = ContentHash::of(std::string_view(content));
    return m;
}
} // namespace

TEST_CASE("registry: add, find by id, path, name and hash") {
    AssetRegistry reg;
    REQUIRE(reg.add(asset("assets://tex/a.png", "texture", {"hero"}, "A")));
    REQUIRE(reg.add(asset("assets://tex/b.png", "texture", {}, "A")));
    REQUIRE(reg.add(asset("assets://snd/a.ogg", "audio", {"hero"}, "S")));
    CHECK(reg.size() == 3);
    const auto id = AssetId::fromPath("assets://tex/a.png");
    CHECK(reg.find(id)->name == "a.png");
    CHECK(reg.findByPath("assets://tex/./a.png")->id == id); // 정규화
    CHECK(reg.findByName("a.png").size() == 1);
    CHECK(reg.findByHash(ContentHash::of(std::string_view("A"))).size() == 2);
    CHECK(reg.duplicateGroups().size() == 1);
    CHECK_FALSE(reg.findByPath("assets://nope"));
}

TEST_CASE("registry: duplicate id or path is refused") {
    AssetRegistry reg;
    REQUIRE(reg.add(asset("assets://a", "binary")));
    CHECK(reg.add(asset("assets://a", "binary")).error().code == ErrorCode::AlreadyExists);
    auto other = asset("assets://a", "binary");
    other.id = AssetId::generate();
    CHECK(reg.add(other).error().code == ErrorCode::AlreadyExists);
    auto badPath = asset("assets://b", "binary");
    badPath.virtualPath = "assets://../x";
    CHECK_FALSE(reg.add(badPath));
}

TEST_CASE("registry: query by type, tags, name, prefix, property, status, limit") {
    AssetRegistry reg;
    auto a = asset("assets://chars/hero.png", "texture", {"character", "hero"});
    a.properties["image.width"] = i64{512};
    REQUIRE(reg.add(a));
    REQUIRE(reg.add(asset("assets://chars/villain.png", "texture", {"character"})));
    REQUIRE(reg.add(asset("assets://ui/button.png", "texture", {"ui"})));
    REQUIRE(reg.add(asset("assets://chars/hero.ogg", "audio", {"character", "hero"})));
    CHECK(reg.query({.type = AssetTypeId::of("texture")}).size() == 3);
    auto r = reg.query({.type = AssetTypeId::of("texture"), .tags = {"character"}});
    REQUIRE(r.size() == 2);
    CHECK(r[0].virtualPath == "assets://chars/hero.png"); // 경로 순
    CHECK(reg.query({.tags = {"character", "hero"}}).size() == 2);
    CHECK(reg.query({.nameContains = "vill"}).size() == 1);
    CHECK(reg.query({.pathPrefix = "assets://chars"}).size() == 3);
    CHECK(reg.query({.pathPrefix = "assets://char"}).empty());
    CHECK(reg.query({.properties = {{"image.width", PropertyValue{i64{512}}}}}).size() == 1);
    CHECK(reg.query({.limit = 2}).size() == 2);
    REQUIRE(reg.setStatus(AssetId::fromPath("assets://ui/button.png"), AssetStatus::Missing));
    CHECK(reg.query({.status = AssetStatus::Missing}).size() == 1);
}

TEST_CASE("registry: update reindexes; remove unindexes") {
    AssetRegistry reg;
    auto a = asset("assets://a.png", "texture", {"old"});
    REQUIRE(reg.add(a));
    a.tags = {"new"};
    a.virtualPath = "assets://moved/a.png"; // 경로가 바뀌어도 id 는 그대로
    REQUIRE(reg.update(a));
    CHECK(reg.query({.tags = {"old"}}).empty());
    CHECK(reg.query({.tags = {"new"}}).size() == 1);
    CHECK_FALSE(reg.findByPath("assets://a.png"));
    CHECK(reg.findByPath("assets://moved/a.png")->id == a.id);
    REQUIRE(reg.remove(a.id));
    CHECK(reg.size() == 0);
    CHECK(reg.query({.tags = {"new"}}).empty());
    CHECK(reg.remove(a.id).error().code == ErrorCode::NotFound);
    CHECK(reg.update(a).error().code == ErrorCode::NotFound);
    REQUIRE(reg.upsert(a));
    REQUIRE(reg.upsert(a));
    CHECK(reg.size() == 1);
}

TEST_CASE("registry: batches are atomic") {
    AssetRegistry reg;
    REQUIRE(reg.add(asset("assets://exists", "binary")));
    std::vector<AssetMetadata> batch = {asset("assets://n1", "binary"), asset("assets://n2", "binary"),
                                        asset("assets://exists", "binary")};
    CHECK_FALSE(reg.addBatch(batch));
    CHECK(reg.size() == 1);
    batch.pop_back();
    REQUIRE(reg.addBatch(batch));
    CHECK(reg.size() == 3);
    const AssetId ids[] = {AssetId::fromPath("assets://n1"), AssetId::fromPath("assets://missing")};
    CHECK_FALSE(reg.removeBatch(ids));
    CHECK(reg.size() == 3);
    const AssetId ok[] = {AssetId::fromPath("assets://n1"), AssetId::fromPath("assets://n2")};
    REQUIRE(reg.removeBatch(ok));
    CHECK(reg.size() == 1);
}

TEST_CASE("registry: events fire outside the lock and may re-enter") {
    AssetRegistry reg;
    std::vector<RegistryEventKind> seen;
    const auto token = reg.subscribe([&](const RegistryEvent& e) {
        seen.push_back(e.kind);
        CHECK(reg.contains(e.id) == (e.kind != RegistryEventKind::Removed)); // 재진입 읽기
    });
    auto a = asset("assets://a", "binary");
    const u64 r0 = reg.revision();
    REQUIRE(reg.add(a));
    REQUIRE(reg.update(a));
    REQUIRE(reg.setStatus(a.id, AssetStatus::Invalid));
    REQUIRE(reg.remove(a.id));
    CHECK(reg.revision() > r0);
    CHECK(seen == std::vector<RegistryEventKind>{RegistryEventKind::Registered, RegistryEventKind::Updated,
                                                 RegistryEventKind::StatusChanged, RegistryEventKind::Removed});
    reg.unsubscribe(token);
    REQUIRE(reg.add(a));
    CHECK(seen.size() == 4);
}

TEST_CASE("registry: concurrent queries and writes") {
    AssetRegistry reg;
    for (int i = 0; i < 500; ++i) {
        REQUIRE(reg.add(asset("assets://base/" + std::to_string(i), "binary", {"t"})));
    }
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&] {
            while (!stop) {
                const auto r = reg.query({.tags = {"t"}});
                if (r.size() < 500) {
                    ++bad;
                }
                if (!reg.findByPath("assets://base/7")) {
                    ++bad;
                }
            }
        });
    }
    for (int i = 0; i < 300; ++i) {
        auto m = asset("assets://churn/" + std::to_string(i), "binary", {"t"});
        REQUIRE(reg.add(m));
        REQUIRE(reg.remove(m.id));
    }
    stop = true;
    for (auto& t : readers) {
        t.join();
    }
    CHECK(bad == 0);
}

TEST_CASE("registry: v0.2 indices (type, tag, prefix, dependency, reverse dependency) and updateBatch") {
    AssetRegistry reg;
    auto tex = asset("assets://textures/hero/body.png", "texture", {"character", "hd"});
    auto shd = asset("assets://shaders/pbr.hlsl", "shader", {"pbr"});
    auto mat = asset("assets://materials/hero.mat", "material", {"character"});
    mat.dependencies.push_back({tex.id, DependencyKind::Required, {}});
    mat.dependencies.push_back({shd.id, DependencyKind::Required, {}});
    auto other = asset("assets://textures_old/bg.png", "texture", {"env"});

    REQUIRE(reg.addBatch({tex, shd, mat, other}));

    CHECK(reg.findByType(AssetTypeId::of("texture")).size() == 2);
    CHECK(reg.findByTag("character").size() == 2);
    CHECK(reg.findByTag("pbr") == std::vector<AssetId>{shd.id});

    // 단계 단위 접두사 색인: textures_old 는 assets://textures 접두사에 걸리지 않아야 한다
    auto pref = reg.findByPrefix("assets://textures");
    REQUIRE(pref.size() == 1);
    CHECK(pref[0] == tex.id);

    // 의존성 · 역의존성 색인
    auto deps = reg.findDependencies(mat.id);
    REQUIRE(deps.size() == 2);
    CHECK(reg.findDependents(tex.id) == std::vector<AssetId>{mat.id});
    CHECK(reg.findDependents(shd.id) == std::vector<AssetId>{mat.id});

    // updateBatch 성공: 경로 교환 + 태그/의존 변경
    auto tex2 = tex;
    tex2.virtualPath = "assets://textures_old/bg.png";
    tex2.tags = {"swapped"};
    auto other2 = other;
    other2.virtualPath = "assets://textures/hero/body.png";
    auto mat2 = mat;
    mat2.dependencies = {{tex.id, DependencyKind::Required, {}}}; // shd 의존 제거
    REQUIRE(reg.updateBatch({tex2, other2, mat2}));

    CHECK(reg.idForPath("assets://textures_old/bg.png") == tex.id);
    CHECK(reg.idForPath("assets://textures/hero/body.png") == other.id);
    CHECK(reg.findByTag("swapped") == std::vector<AssetId>{tex.id});
    CHECK(reg.findByTag("hd").empty());
    CHECK(reg.findDependents(shd.id).empty());
    CHECK(reg.findDependents(tex.id) == std::vector<AssetId>{mat.id});

    // updateBatch 실패 롤백: 없는 에셋 포함 시 기존 색인 불변
    auto ghost = asset("assets://ghost.bin", "binary");
    auto badTex = tex2;
    badTex.tags = {"must-not-apply"};
    CHECK(reg.updateBatch({badTex, ghost}).error().code == ErrorCode::NotFound);
    CHECK(reg.findByTag("must-not-apply").empty());
    CHECK(reg.findByTag("swapped") == std::vector<AssetId>{tex.id});
}
