#include <exception>

#include "LuaLimits.hpp"

namespace luacpp_detail
{
    static_assert(max_fixed_results == MAXRESULTS, "LuaCpp fixed-result limit must match Lua");

    using ProtectedFunction = void (*)(lua_State*, void*);

    struct ProtectedCall
    {
        ProtectedFunction function;
        void* context;
        std::exception_ptr exception;
    };

    static void invoke_protected(lua_State* L, void* context)
    {
        auto& call = *static_cast<ProtectedCall*>(context);
        try
        {
            call.function(L, call.context);
        }
        catch(lua_longjmp*)
        {
            throw;
        }
        catch(...)
        {
            call.exception = std::current_exception();
            // Unwind Lua to the saved stack and call frame without allocating
            // an error object; the original C++ exception is rethrown below.
            luaD_throw(L, LUA_ERRMEM);
        }
    }

    int protected_call(lua_State* L, ProtectedFunction function, void* context)
    {
        ProtectedCall call{function, context, {}};
        const auto status = luaD_pcall(L, invoke_protected, &call, savestack(L, L->top.p), 0);
        if(call.exception)
        {
            std::rethrow_exception(call.exception);
        }
        return APIstatus(status);
    }

    void set_hooks(lua_State* L, lua_Hook hook, int mask, int count)
    {
        // Threads, including the main thread, are never moved off allgc.
        // lua_sethook does not allocate or run Lua; the list stays stable.
        for(GCObject* object = G(L)->allgc; object; object = object->next)
        {
            if(object->tt == LUA_VTHREAD)
            {
                lua_sethook(gco2th(object), hook, mask, count);
            }
        }
    }
} // namespace luacpp_detail
