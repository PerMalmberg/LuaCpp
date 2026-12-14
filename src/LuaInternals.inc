#include <exception>

namespace luacpp_detail
{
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
} // namespace luacpp_detail
