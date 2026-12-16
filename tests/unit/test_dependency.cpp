#include <doctest/doctest.h>

#include <algorithm>

#include <thesoryta/dependency/DependencyGraph.hpp>

using namespace thesoryta;

namespace {
AssetId N(u64 n) {
    return AssetId::fromParts(0, n);
}
AssetDependency R(u64 n) {
    return {N(n), DependencyKind::Required, {}};
}
AssetDependency O(u64 n) {
    return {N(n), DependencyKind::Optional, {}};
}
AssetDependency S(u64 n) {
    return {N(n), DependencyKind::Soft, {}};
}
usize pos(const std::vector<AssetId>& v, u64 n) {
    return static_cast<usize>(std::find(v.begin(), v.end(), N(n)) - v.begin());
}
} // namespace

TEST_CASE("dependency: character prefab — load order puts dependencies first") {
    // 1 prefab → 2 model, 6 animation, 7 collider, 8 audio ; 2 model → 3 mesh, 4 skeleton, 5 material ; 5 → 9 shader, 10, 11 textures
    DependencyGraph g;
    const AssetDependency prefab[] = {R(2), R(6), O(7), R(8)};
    g.setDependencies(N(1), prefab);
    const AssetDependency model[] = {R(3), R(4), R(5)};
    g.setDependencies(N(2), model);
    const AssetDependency material[] = {R(9), R(10), R(11)};
    g.setDependencies(N(5), material);
    const AssetId root[] = {N(1)};
    auto order = g.loadOrder(root);
    REQUIRE(order);
    CHECK(order->size() == 11);
    CHECK(order->back() == N(1));
    CHECK(pos(*order, 9) < pos(*order, 5));
    CHECK(pos(*order, 5) < pos(*order, 2));
    CHECK(pos(*order, 3) < pos(*order, 2));
    // 결정적
    CHECK(g.loadOrder(root).value() == *order);
    auto deps = g.transitive(N(1));
    REQUIRE(deps);
    CHECK(deps->size() == 10);
    CHECK(g.transitiveDependents(N(10)) == std::vector<AssetId>{N(1), N(2), N(5)});
    CHECK(g.dependents(N(5)) == std::vector<AssetId>{N(2)});
    CHECK(g.edgeCount() == 10);
    CHECK(g.nodeCount() == 11);
}

TEST_CASE("dependency: cycles are detected; soft references break them") {
    DependencyGraph g;
    const AssetDependency a[] = {R(2)};
    const AssetDependency b[] = {R(3)};
    const AssetDependency c[] = {R(1)};
    g.setDependencies(N(1), a);
    g.setDependencies(N(2), b);
    g.setDependencies(N(3), c);
    const AssetId root[] = {N(1)};
    auto order = g.loadOrder(root);
    REQUIRE_FALSE(order);
    CHECK(order.error().message.find("circular dependency") != std::string::npos);
    auto cycles = g.findCycles();
    REQUIRE(cycles.size() == 1);
    CHECK(cycles[0].size() == 3);

    const AssetDependency softBack[] = {S(1)};
    g.setDependencies(N(3), softBack);
    CHECK(g.loadOrder(root));
    CHECK(g.findCycles().empty());
    CHECK(g.dependents(N(1)) == std::vector<AssetId>{N(3)});
    CHECK(g.dependents(N(1), false).empty());
}

TEST_CASE("dependency: optional edges can be excluded; strongest duplicate wins") {
    DependencyGraph g;
    const AssetDependency a[] = {O(2), S(2), R(3), O(3)};
    g.setDependencies(N(1), a);
    auto direct = g.direct(N(1));
    REQUIRE(direct.size() == 2);
    CHECK(direct[0].kind == DependencyKind::Optional);
    CHECK(direct[1].kind == DependencyKind::Required);
    TraversalOptions noOpt;
    noOpt.includeOptional = false;
    CHECK(g.transitive(N(1), noOpt).value() == std::vector<AssetId>{N(3)});
    const AssetDependency self[] = {R(1)};
    g.setDependencies(N(9), self);
    CHECK(g.direct(N(9)).size() == 1);
    const AssetDependency selfLoop[] = {R(9)};
    g.setDependencies(N(9), selfLoop);
    CHECK(g.direct(N(9)).empty()); // 자기 자신은 버린다
}

TEST_CASE("dependency: missing and version mismatches") {
    DependencyGraph g;
    AssetDependency pinned = R(2);
    pinned.expectedHash = ContentHash::of(std::string_view("v1"));
    const AssetDependency a[] = {pinned, R(3), O(4)};
    g.setDependencies(N(1), a);
    auto missing = g.findMissing([](AssetId id) { return id != N(3) && id != N(4); });
    REQUIRE(missing.size() == 1);
    CHECK(missing[0].dependency.id == N(3));
    auto mism = g.findVersionMismatches([](AssetId) { return std::optional(ContentHash::of(std::string_view("v2"))); });
    REQUIRE(mism.size() == 1);
    CHECK(mism[0].to == N(2));
    CHECK(g.findVersionMismatches([](AssetId) { return std::optional(ContentHash::of(std::string_view("v1"))); }).empty());
}

TEST_CASE("dependency: deep chains do not overflow the stack and respect maxDepth") {
    DependencyGraph g;
    constexpr u64 kDepth = 100'000;
    for (u64 i = 1; i < kDepth; ++i) {
        const AssetDependency d[] = {R(i + 1)};
        g.setDependencies(N(i), d);
    }
    const AssetId root[] = {N(1)};
    CHECK(g.loadOrder(root).error().code == ErrorCode::OutOfRange);
    TraversalOptions deep;
    deep.maxDepth = 200'000;
    auto order = g.loadOrder(root, deep);
    REQUIRE(order);
    CHECK(order->size() == kDepth);
    CHECK(order->front() == N(kDepth));
    CHECK(g.findCycles().empty());
    CHECK(g.transitiveDependents(N(kDepth)).size() == kDepth - 1);
}

TEST_CASE("dependency: removing an asset keeps incoming edges as missing") {
    DependencyGraph g;
    const AssetDependency a[] = {R(2)};
    const AssetDependency b[] = {R(3)};
    g.setDependencies(N(1), a);
    g.setDependencies(N(2), b);
    g.removeAsset(N(2));
    CHECK_FALSE(g.contains(N(2)));
    CHECK(g.dependents(N(2)) == std::vector<AssetId>{N(1)});
    CHECK(g.dependents(N(3)).empty());
    g.clear();
    CHECK(g.edgeCount() == 0);
}

TEST_CASE("dependency: incremental cache invalidation, affectedAssets, hasCycle, revision") {
    DependencyGraph g;
    const u64 rev0 = g.revision();
    const AssetDependency d1[] = {R(2)};
    const AssetDependency d2[] = {R(3)};
    const AssetDependency d4[] = {R(5)};
    g.setDependencies(N(1), d1);
    g.setDependencies(N(2), d2);
    g.setDependencies(N(4), d4);
    CHECK(g.revision() == rev0 + 3);
    CHECK_FALSE(g.hasCycle());

    // 캐시 채우기
    CHECK(g.transitiveDependents(N(3)) == std::vector<AssetId>{N(1), N(2)});
    CHECK(g.transitiveDependents(N(5)) == std::vector<AssetId>{N(4)});

    // N(2) 의 의존을 끊으면 N(3) 의 역의존 캐시는 증분 무효화되고 N(5) 는 유지되어야 한다
    g.setDependencies(N(2), {});
    CHECK(g.transitiveDependents(N(3)).empty());
    CHECK(g.transitiveDependents(N(5)) == std::vector<AssetId>{N(4)});

    // affectedAssets: 여러 변경 에셋 합집합
    g.setDependencies(N(2), d2);
    const AssetId changed[] = {N(3), N(5)};
    auto aff = g.affectedAssets(changed);
    CHECK(aff == std::vector<AssetId>{N(1), N(2), N(4)});
}
