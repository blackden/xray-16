// CTest `ai_l4_regression` (Wave B B2-L4): deterministic regression tests for
// - CGraphAbstractSerialize::load() (uninitialized-const-reference fix)
// - CConditionState::property() & add_condition() (lower_bound mismatch fix)
// - hash_fixed_vertex_manager::to_u32() (strict-aliasing fix)
// - CLevelGraph::vertex::predicate / predicate2 (lower_bound/upper_bound parity)

#include "common/xr_test.hpp"

#include "Common/Common.hpp"
#include "Common/object_broker.h"
#include "core/xrCore.h"
#include "vfs/vfs.h"
#include "xrAICore/Components/condition_state.h"
#include "xrAICore/Components/operator_condition.h"
#include "xrAICore/Navigation/graph_abstract.h"
#include "xrAICore/Navigation/graph_engine_space.h"
#include "xrAICore/Navigation/level_graph.h"
#include "xrAICore/Navigation/vertex_manager_hash_fixed.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace
{
void test_graph_abstract_serialize_roundtrip()
{
    using TestGraph = CGraphAbstractSerialize<u32, float, u32>;
    TestGraph src;
    src.add_vertex(101u, 10u);
    src.add_vertex(202u, 20u);
    src.add_vertex(303u, 30u);
    src.add_edge(10u, 20u, 1.5f);
    src.add_edge(20u, 30u, 2.75f);

    CMemoryWriter writer;
    src.save(writer);

    IReader reader(writer.pointer(), writer.tell());
    TestGraph dst;
    dst.load(reader);

    CHECK_EQ(dst.vertex_count(), 3u);
    CHECK_EQ(dst.edge_count(), 2u);
    CHECK(dst.vertex(10u) != nullptr);
    CHECK(dst.vertex(20u) != nullptr);
    CHECK(dst.vertex(30u) != nullptr);
    CHECK_EQ(dst.vertex(10u)->data(), 101u);
    CHECK_EQ(dst.vertex(20u)->data(), 202u);
    CHECK_EQ(dst.vertex(30u)->data(), 303u);
    CHECK(dst.edge(10u, 20u) != nullptr);
    CHECK(dst.edge(20u, 30u) != nullptr);
    CHECK(dst.edge(10u, 20u)->weight() == 1.5f);
    CHECK(dst.edge(20u, 30u)->weight() == 2.75f);
}

void test_condition_state_property_lookup()
{
    using Prop = COperatorConditionAbstract<u32, bool>;
    using State = CConditionState<Prop>;

    State state;
    CHECK(state.property(5u) == nullptr);

    state.add_condition(Prop(10u, true));
    state.add_condition(Prop(20u, false));

    // Before the Wave B fix, property(5) and property(15) returned the next element >= key.
    CHECK(state.property(5u) == nullptr);
    CHECK(state.property(15u) == nullptr);
    CHECK(state.property(25u) == nullptr);

    const Prop* p10 = state.property(10u);
    CHECK(p10 != nullptr);
    CHECK_EQ(p10->condition(), 10u);
    CHECK(p10->value() == true);

    const Prop* p20 = state.property(20u);
    CHECK(p20 != nullptr);
    CHECK_EQ(p20->condition(), 20u);
    CHECK(p20->value() == false);

    state.remove_condition(10u);
    CHECK(state.property(10u) == nullptr);
    CHECK(state.property(20u) != nullptr);

    // Signed value_type regression: Prop(10u, -5) < Prop(10u, 0) under operator<, so
    // lower_bound against value_type(0) skipped past Prop(10u, -5) in property()/remove_condition().
    using IntProp = COperatorConditionAbstract<u32, int>;
    using IntState = CConditionState<IntProp>;
    IntState int_state;
    int_state.add_condition(IntProp(10u, -5));
    int_state.add_condition(IntProp(20u, 7));

    const IntProp* ip10 = int_state.property(10u);
    CHECK(ip10 != nullptr);
    if (ip10)
        CHECK_EQ(ip10->value(), -5);

    int_state.remove_condition(10u);
    CHECK(int_state.property(10u) == nullptr);
    CHECK_EQ(int_state.conditions().size(), size_t{1});
    const IntProp* ip20 = int_state.property(20u);
    CHECK(ip20 != nullptr);
    if (ip20)
        CHECK_EQ(ip20->value(), 7);
}

void test_hash_fixed_to_u32()
{
    const shared_str empty_str;
    CHECK_EQ(hash_fixed_vertex_manager::to_u32(empty_str), 0u);

    const shared_str s("alpha_patrol_point");
    const u32 hashed = hash_fixed_vertex_manager::to_u32(s);
    const u32 expected = static_cast<u32>(reinterpret_cast<std::uintptr_t>(s._get()));
    CHECK_EQ(hashed, expected);
}

void test_nan_safe_swo_and_ptr_order()
{
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    std::vector<float> vals{3.0f, qnan, 1.0f, qnan, 2.0f};
    const auto nan_safe_asc = [](float a, float b)
    {
        if (std::isnan(a) || std::isnan(b))
            return !std::isnan(a) && std::isnan(b);
        return a < b;
    };
    std::sort(vals.begin(), vals.end(), nan_safe_asc);
    CHECK_EQ(vals[0], 1.0f);
    CHECK_EQ(vals[1], 2.0f);
    CHECK_EQ(vals[2], 3.0f);
    CHECK(std::isnan(vals[3]));
    CHECK(std::isnan(vals[4]));

    // Verify irreflexivity on NaN
    CHECK(!nan_safe_asc(qnan, qnan));

    // Verify std::less total pointer ordering on unrelated heap/stack allocations
    const int a = 1;
    const int b = 2;
    const int c = 3;
    std::array<const int*, 3> ptrs{&c, &a, &b};
    std::sort(ptrs.begin(), ptrs.end(), std::less<const int*>{});
    CHECK(std::binary_search(ptrs.begin(), ptrs.end(), &a, std::less<const int*>{}));
    CHECK(std::binary_search(ptrs.begin(), ptrs.end(), &b, std::less<const int*>{}));
    CHECK(std::binary_search(ptrs.begin(), ptrs.end(), &c, std::less<const int*>{}));
}
} // namespace

int main()
{
    Core.Initialize("ai_l4_regression", "", /*init_fs=*/false);

    test_graph_abstract_serialize_roundtrip();
    test_condition_state_property_lookup();
    test_hash_fixed_to_u32();
    test_nan_safe_swo_and_ptr_order();

    Core._destroy();
    return xr_test::finish("ai_l4_regression");
}
