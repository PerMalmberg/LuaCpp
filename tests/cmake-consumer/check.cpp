#include "Lua.hpp"

int check_luacpp()
{
    Lua lua;
    lua.assign("answer", 42);
    const auto [ok, error] = lua.run_script("assert(answer == 42)");
    return ok ? 0 : 1;
}
