#include <catch2/catch_test_macros.hpp>

#include "Lua.hpp"

template <std::size_t... Is>
static auto echo_many(Lua& lua, std::index_sequence<Is...>)
{
    return lua.call<decltype((void)Is, int{})...>("echo", static_cast<int>(Is)...);
}

struct StackNode
{
    int value;
    std::vector<StackNode> children;
};
LUA_REGISTER_STRUCT(StackNode, lua_field("value", &StackNode::value), lua_field("children", &StackNode::children))

TEST_CASE("call stack capacity: argument and result packs exceed Lua's minimum stack", "[call][stack]")
{
    Lua lua;
    REQUIRE(std::get<0>(lua.run_script("function echo(...) return ... end")));
    auto result = echo_many(lua, std::make_index_sequence<24>{});
    REQUIRE(std::get<0>(result));
    REQUIRE(std::get<2>(result) == 0);
    REQUIRE(std::get<25>(result) == 23);
}

TEST_CASE("call stack capacity: nested values round-trip through an exposed function", "[call][stack]")
{
    Lua lua;
    constexpr int depth = 24;
    StackNode value{depth, {}};
    for(int level = depth - 1; level >= 0; --level)
    {
        std::vector<StackNode> children;
        children.push_back(std::move(value));
        value = StackNode{level, std::move(children)};
    }

    lua.expose_func<StackNode>("echo", std::function<StackNode(StackNode)>([](StackNode arg) { return arg; }));
    auto [ok, err, result] = lua.call<StackNode>("echo", value);
    INFO(err);
    REQUIRE(ok);
    const StackNode* node = &result;
    for(int level = 0; level < depth; ++level)
    {
        REQUIRE(node->value == level);
        REQUIRE(node->children.size() == 1);
        node = &node->children.front();
    }
    REQUIRE(node->value == depth);
    REQUIRE(node->children.empty());
}
