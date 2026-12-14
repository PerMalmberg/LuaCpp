#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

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

TEST_CASE("fixed Lua result counts respect the VM boundary", "[call][stack]")
{
    // Exercise the VM boundary without
    // instantiating a C++ tuple with hundreds of elements.
    const std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), lua_close);
    REQUIRE(state);
    auto* L = state.get();
    int invocations = 0;
    REQUIRE(lua_checkstack(L, 251));
    lua_pushlightuserdata(L, &invocations);
    lua_pushcclosure(
    L,
    [](lua_State* state)
    {
        ++*static_cast<int*>(lua_touserdata(state, lua_upvalueindex(1)));
        lua_pushinteger(state, 42);
        return 1;
    },
    1);

    lua_call(L, 0, static_cast<int>(luacpp_detail::max_fixed_results));
    REQUIRE(invocations == 1);
    REQUIRE(lua_gettop(L) == 250);
    REQUIRE(lua_tointeger(L, 1) == 42);
    REQUIRE(lua_isnil(L, 250));
}

TEST_CASE("call stack capacity: nested values round-trip through an exposed function", "[call][stack]")
{
    constexpr int depth = 24;
    if constexpr(LUACPP_MAX_TABLE_READ_DEPTH < 2 * (depth + 1))
    {
        SKIP("configured table depth is too low for the stack capacity fixture");
    }
    Lua lua;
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

TEST_CASE("table conversion rejects cycles but accepts shared subtrees", "[call][stack]")
{
    if constexpr(LUACPP_MAX_TABLE_READ_DEPTH < 4)
    {
        SKIP("configured table depth is too low for the shared subtree fixture");
    }
    Lua lua;
    REQUIRE(std::get<0>(lua.run_script(R"(
        function cycle()
            local root = {value = 1, children = {}}
            root.children[1] = root
            return root
        end
        function shared()
            local child = {value = 2, children = {}}
            return {value = 1, children = {child, child}}
        end
    )")));

    bool invoked = false;
    lua.expose_func("visit", std::function<void(StackNode)>([&](StackNode) { invoked = true; }));
    auto [arg_ok, arg_err] = lua.run_script("visit(cycle())");
    REQUIRE_FALSE(arg_ok);
    REQUIRE_THAT(arg_err, Catch::Matchers::ContainsSubstring("cycle in Lua table conversion"));
    REQUIRE_FALSE(invoked);

    auto [cycle_ok, cycle_err, unused] = lua.call<StackNode>("cycle");
    REQUIRE_FALSE(cycle_ok);
    REQUIRE_THAT(cycle_err, Catch::Matchers::ContainsSubstring("cycle in Lua table conversion"));

    auto [ok, err, result] = lua.call<StackNode>("shared");
    INFO(err);
    REQUIRE(ok);
    REQUIRE(result.children.size() == 2);
    REQUIRE(result.children[0].value == 2);
    REQUIRE(result.children[1].value == 2);
}

TEST_CASE("table conversion enforces the maximum depth", "[call][stack]")
{
    constexpr int limit = LUACPP_MAX_TABLE_READ_DEPTH;
    if constexpr(limit > 128)
    {
        SKIP("configured table depth exceeds the test's native stack budget");
    }
    Lua lua;
    REQUIRE(std::get<0>(lua.run_script(R"(
        function chain(nodes)
            local head = {value = 1, children = {}}
            for i = 2, nodes do head = {value = i, children = {head}} end
            return head
        end
        function wrapped_chain(nodes) return {chain(nodes)} end
        function leaf() return {1} end
    )")));

    const auto expect_depth_error = [](const auto& result)
    {
        REQUIRE_FALSE(std::get<0>(result));
        REQUIRE_THAT(std::get<1>(result),
                     Catch::Matchers::ContainsSubstring("Lua table conversion depth limit exceeded"));
    };
    if constexpr(limit % 2 == 0)
    {
        expect_depth_error(lua.call<std::vector<StackNode>>("wrapped_chain", limit / 2));
        REQUIRE(std::get<0>(lua.call<StackNode>("chain", limit / 2)));
    }
    else
    {
        expect_depth_error(lua.call<StackNode>("chain", limit / 2 + 1));
        if constexpr(limit > 1)
        {
            REQUIRE(std::get<0>(lua.call<std::vector<StackNode>>("wrapped_chain", limit / 2)));
        }
        else
        {
            REQUIRE(std::get<0>(lua.call<std::vector<int>>("leaf")));
        }
    }
}
