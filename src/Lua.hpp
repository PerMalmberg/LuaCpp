#pragma once

#include "LuaLimits.hpp"

#ifndef LUACPP_MAX_TABLE_READ_DEPTH
#define LUACPP_MAX_TABLE_READ_DEPTH 64
#endif

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace luacpp_detail
{
    int protected_call(lua_State* L, void (*function)(lua_State*, void*), void* context);
    void set_hooks(lua_State* L, lua_Hook hook, int mask, int count);
} // namespace luacpp_detail

// Determines the C++ return type for a expose_func registration based on the number
// of declared Lua return values - mirrors the convention used by call<>:
//   0 types  -> void
//   1 type   -> T          (not wrapped in a tuple)
//   N types  -> std::tuple<Ts...>
template <typename... Ts>
struct lua_return_type
{
    using type = std::tuple<Ts...>;
};
template <typename T>
struct lua_return_type<T>
{
    using type = T;
};
template <>
struct lua_return_type<>
{
    using type = void;
};
template <typename... Ts>
using lua_return_t = typename lua_return_type<Ts...>::type;

// ---------------------------------------------------------------------------
// Struct <-> Lua-table binding
//
// Describe a single named member:  lua_field("x", &Point::x)
// Register all fields at namespace scope after the struct definition:
//
//   LUA_REGISTER_STRUCT(Point,
//       lua_field("x", &Point::x),
//       lua_field("y", &Point::y))
//
// The type can then be used as an argument or return type in call<>()
// and expose_func<>(); it maps to/from a Lua table.
// Nesting is supported: a field whose type is itself registered works
// automatically.
//
// Constraints:
//   - Must be placed at namespace scope, not inside a function or class body.
//   - The struct must be default-constructible; read<T> zero-initialises a
//     T result{} before filling registered fields one by one.
//   - Only fields listed in the macro are exchanged with Lua. Extra Lua table
//     keys are silently ignored on read. Fields absent from the Lua table are
//     read as nil, which causes a type error for most C++ member types.
//   - Structs are always exchanged by value; each push or read copies the
//     entire struct, including any container-typed fields.
//   - If the struct lives in a namespace, LUA_REGISTER_STRUCT must still be
//     invoked at GLOBAL scope, not inside that namespace's braces. The macro
//     expands to an explicit specialization of the global-namespace template
//     LuaFields<T>, and the C++ standard requires explicit specializations to
//     be declared in a namespace enclosing the primary template - here, that
//     means global scope, regardless of which namespace T itself is in. Refer
//     to the type by its fully-qualified name:
//
//       namespace myapp { struct Foo { int x; }; }
//       LUA_REGISTER_STRUCT(myapp::Foo, lua_field("x", &myapp::Foo::x)) // OK, at global scope
//
//       namespace myapp {
//           struct Foo { int x; };
//           LUA_REGISTER_STRUCT(Foo, lua_field("x", &Foo::x)) // ERROR: wrong namespace
//       }
// ---------------------------------------------------------------------------

template <typename Struct, typename Member>
struct LuaField
{
    const char* name;
    Member Struct::* ptr;
};

template <typename Struct, typename Member>
constexpr LuaField<Struct, Member> lua_field(const char* name, Member Struct::* ptr)
{
    return {name, ptr};
}

// Specialise this for every struct you want to exchange with Lua.
template <typename T>
struct LuaFields; // intentionally undefined - gives a clear error for unregistered types

// True when LuaFields<T> has been specialised.
template <typename T, typename = void>
struct has_lua_fields : std::false_type
{
};
template <typename T>
struct has_lua_fields<T, std::void_t<decltype(LuaFields<T>::value)>> : std::true_type
{
};

#define LUA_REGISTER_STRUCT(Type, ...)                                                                                 \
    template <>                                                                                                        \
    struct LuaFields<Type>                                                                                             \
    {                                                                                                                  \
        static constexpr auto value = std::make_tuple(__VA_ARGS__);                                                    \
    };

// ---------------------------------------------------------------------------
// Module (namespace-table) registration - see Lua::expose_namespace()
//
// Describes a single named function destined to become a field of a Lua
// module table, e.g. lua_module_func<bool, std::string>("replace", ...)
// becomes the `replace` field of whatever table expose_namespace() builds.
// ReturnTypes follows the same convention as expose_func<>/call<>: omit for
// void, one type for a scalar return, multiple for a std::tuple<Ts...>.
// Args is deduced from the std::function argument, exactly like expose_func.
//
// Primary template intentionally left undefined; only the partial
// specialisation below (matching the tuple-wrapped parameter packs produced
// by lua_module_func()) is ever instantiated.
// ---------------------------------------------------------------------------
template <typename ReturnTuple, typename ArgTuple>
struct LuaModuleFunc;

template <typename... ReturnTypes, typename... Args>
struct LuaModuleFunc<std::tuple<ReturnTypes...>, std::tuple<Args...>>
{
    const char* name;
    std::function<lua_return_t<ReturnTypes...>(Args...)> func;
};

// Builds a LuaModuleFunc entry for use with Lua::expose_namespace(). ReturnTypes
// must be given explicitly (as with expose_func<>); Args is deduced from func.
//
// Example:
//   lua.expose_namespace("ndi",
//       lua_module_func<std::vector<XmlNode>>("find",
//           std::function<std::vector<XmlNode>(std::unordered_map<std::string,std::string>)>(...)),
//       lua_module_func<bool, std::string>("replace", std::function<...>(...)),
//       lua_module_func<>("append", std::function<void(std::vector<XmlNode>)>(...)));
template <typename... ReturnTypes, typename... Args>
constexpr LuaModuleFunc<std::tuple<ReturnTypes...>, std::tuple<Args...>> lua_module_func(
const char* name,
std::function<lua_return_t<ReturnTypes...>(Args...)> func)
{
    return {name, std::move(func)};
}

// ---------------------------------------------------------------------------
// Standard container traits
// Used by push()/read() to detect std::vector and std::map/unordered_map.
// T::value_type, T::key_type and T::mapped_type are used to recurse into
// element types, so nested containers and containers of registered structs
// work without any extra registration.
// ---------------------------------------------------------------------------

template <typename T>
struct is_std_vector : std::false_type
{
};
template <typename T, typename A>
struct is_std_vector<std::vector<T, A>> : std::true_type
{
};

template <typename T>
struct is_std_map : std::false_type
{
};
template <typename K, typename V, typename C, typename A>
struct is_std_map<std::map<K, V, C, A>> : std::true_type
{
};
template <typename K, typename V, typename H, typename E, typename A>
struct is_std_map<std::unordered_map<K, V, H, E, A>> : std::true_type
{
};

// Emitted for every Lua function call/return while call tracing is active -
// see Lua::enable_call_tracing.
struct LuaCallTraceEvent
{
    std::string name; // best-effort function name; "?" if Lua couldn't determine one
    bool is_call; // true = call/tailcall event, false = return event
    int depth; // call-stack depth at the moment of this event (1 = outermost call)
};

using LuaCallTraceCallback = std::function<void(const LuaCallTraceEvent&)>;
using LuaOutputCallback = std::function<void(std::string_view)>;
using LuaErrorLogCallback = std::function<void(std::string_view)>;

// Bitmask selecting which standard Lua libraries a Lua instance opens - see
// the Lua(LuaLib) constructor and sandbox_deny(). LuaLib::All (the default,
// used by the no-arg Lua() constructor) matches the previous unconditional
// luaL_openlibs() behavior exactly, so existing code is unaffected.
enum class LuaLib : unsigned
{
    None = 0,
    Base = 1u << 0, // _G: print, pcall, type, ipairs, error, ...
    Table = 1u << 1,
    String = 1u << 2,
    Math = 1u << 3,
    Os = 1u << 4,
    Io = 1u << 5,
    Package = 1u << 6, // also enables require()
    Debug = 1u << 7,
    Coroutine = 1u << 8,
    Utf8 = 1u << 9,
    All = Base | Table | String | Math | Os | Io | Package | Debug | Coroutine | Utf8,
};

constexpr LuaLib operator|(LuaLib lhs, LuaLib rhs)
{
    return static_cast<LuaLib>(static_cast<unsigned>(lhs) | static_cast<unsigned>(rhs));
}

constexpr LuaLib operator&(LuaLib lhs, LuaLib rhs)
{
    return static_cast<LuaLib>(static_cast<unsigned>(lhs) & static_cast<unsigned>(rhs));
}

constexpr LuaLib operator~(LuaLib lib)
{
    return static_cast<LuaLib>(~static_cast<unsigned>(lib) & static_cast<unsigned>(LuaLib::All));
}

constexpr bool has_lib(LuaLib set, LuaLib lib)
{
    return (set & lib) == lib;
}

class Lua final
{
  public:
    // Opens every standard library
    Lua() : Lua(LuaLib::All)
    {
    }

    // Opens only the standard libraries selected by `libs`, instead of every
    // one of them. Use this to reduce a script's attack surface - e.g.
    // excluding LuaLib::Os/LuaLib::Io/LuaLib::Package/LuaLib::Debug removes
    // os.execute, io.*, require/package, and the debug library entirely,
    // rather than trying to individually nil out dangerous functions after
    // the fact. Combine with sandbox_deny() for finer-grained denial within
    // a library that is otherwise still opened (e.g. keeping `os.time` but
    // removing `os.execute`).
    //
    // print() is unaffected by this constructor either way - see
    // enable_output_capture: print() output is discarded by default
    // regardless of which libraries are opened.
    explicit Lua(LuaLib libs)
    {
        if(!state)
        {
            throw std::bad_alloc();
        }
        *static_cast<Lua**>(lua_getextraspace(static_cast<lua_State*>(*this))) = this;
        lua_atpanic(*this, &Lua::panic);
        open_selected_libs(libs);
        if(has_lib(libs, LuaLib::Base))
        {
            lua_pushcfunction(*this, &Lua::protected_rawset);
            lua_setglobal(*this, "rawset");
            lua_pushcfunction(*this, &Lua::protected_rawget);
            lua_setglobal(*this, "rawget");
            lua_pushcfunction(*this, &Lua::protected_next);
            lua_setglobal(*this, "next");
        }
        lua_pushcfunction(*this, &Lua::captured_print);
        lua_setglobal(*this, "print"); // default: print() output goes nowhere
        setup_global_protection_proxy();
    }

    ~Lua()
    {
        state.reset();
    }

    // Permanently closes the state, running finalizers (even for reachable
    // objects) before releasing the registered C++ callables. Call at the
    // start of an embedding object's destructor when callbacks capture its
    // members by reference. Repeated calls are harmless; VM operations after
    // close or from its finalizers throw std::logic_error. See LIFETIME.md.
    void close()
    {
        if(!state)
        {
            return;
        }
        if(active_operations != 0)
        {
            throw std::logic_error("cannot close Lua during an active operation");
        }
        state.reset();
        registered_funcs.clear();
        protected_globals.clear();
    }

    Lua(const Lua&) = delete;
    Lua& operator=(const Lua&) = delete;
    Lua(Lua&&) = delete;
    Lua& operator=(Lua&&) = delete;

    // ---------------------------------------------------------------------------
    // Call tracing, output capture, error logging, and script-protection hooks
    //
    // All of these are backed by a single lua_sethook installation (Lua only
    // allows one hook callback + mask per Lua thread), merged and re-installed
    // on every thread whenever any one of them is (re)configured, so
    // enabling several of them together composes safely instead of one
    // overwriting another's registration.
    // ---------------------------------------------------------------------------

    // Installs `cb`, invoked synchronously on every Lua function call/return
    // while tracing is active. `cb` runs from inside the Lua hook - it must be
    // cheap and must not rely on exceptions escaping uncleanly: any
    // std::exception it throws is caught here and reported via the error-log
    // callback (see enable_error_logging), if one is registered; non-
    // std::exception throws are also caught and reported generically. Either
    // way the script itself is unaffected - tracing failures never abort
    // execution.
    //
    // Value-capture in `cb` is always safe; reference captures must not
    // outlive this Lua instance (same rule as expose_func/expose_method).
    void enable_call_tracing(LuaCallTraceCallback cb)
    {
        hooks.trace_callback = std::move(cb);
        refresh_hook_mask();
    }

    void disable_call_tracing()
    {
        hooks.trace_callback = nullptr;
        refresh_hook_mask();
    }

    // By default, before this is ever called, print() output is discarded
    // entirely - LuaCpp never writes to stdout. Call this to start receiving
    // print() output via `cb`: one call per invocation of print(), arguments
    // tab-separated (honouring any __tostring metamethod, via luaL_tolstring,
    // matching Lua's own print() formatting) and newline-terminated.
    // disable_output_capture() returns to discarding output - it does NOT
    // restore writing to stdout. Independent of error logging - see
    // enable_error_logging; enabling one does not affect the other.
    void enable_output_capture(LuaOutputCallback cb)
    {
        output_callback = std::move(cb);
    }

    void disable_output_capture()
    {
        output_callback = nullptr;
    }

    // By default, internal LuaCpp problems (currently: an exception thrown by
    // a call-trace callback registered via enable_call_tracing) are silently
    // dropped. Call this to receive them via `cb` as single, "[LuaCpp] "-
    // prefixed messages - NOT newline-terminated; the consumer's callback is
    // responsible for its own line formatting (e.g. appending '\n' when
    // writing to a stream, or none at all when appending to a structured log
    // record). Independent of enable_output_capture - does not receive
    // print() output, and does not require print() capture to be enabled.
    void enable_error_logging(LuaErrorLogCallback cb)
    {
        error_log_callback = std::move(cb);
    }

    void disable_error_logging()
    {
        error_log_callback = nullptr;
    }

    // Enables LUA_MASKCOUNT-based instruction counting: get_instruction_count()
    // increases by roughly `period` Lua VM instructions at a time (an
    // approximation - lua_sethook's count parameter fires the hook every
    // `period` instructions, and the counter is incremented by `period` on
    // each firing rather than tracking the exact instruction executed).
    // If instruction-limit protection (set_instruction_limit) is also active,
    // the smaller of the two requested periods is used for both, since Lua
    // only supports a single count-period per lua_State. `period` must be
    // positive.
    void enable_instruction_counting(int period = DEFAULT_INSTRUCTION_COUNT_PERIOD)
    {
        validate_hook_period(period);
        hooks.counting_enabled = true;
        hooks.counting_period = period;
        hooks.instruction_count = 0;
        update_count_period();
        refresh_hook_mask();
    }

    void disable_instruction_counting()
    {
        hooks.counting_enabled = false;
        update_count_period();
        refresh_hook_mask();
    }

    std::uint64_t get_instruction_count() const
    {
        return hooks.instruction_count;
    }

    // Enables the instruction-limit protection: once the running instruction
    // count reaches `limit`, the next LUA_HOOKCOUNT firing raises a catchable
    // Lua error (visible via run_script's/call<>'s {false, msg} return),
    // aborting the offending script. See enable_instruction_counting for the
    // note on shared count periods when both features are active together.
    // `period` must be positive.
    void set_instruction_limit(std::uint64_t limit, int period = DEFAULT_INSTRUCTION_COUNT_PERIOD)
    {
        validate_hook_period(period);
        hooks.instruction_limit = limit;
        hooks.instruction_limit_period = period;
        update_count_period();
        refresh_hook_mask();
    }

    void clear_instruction_limit()
    {
        hooks.instruction_limit = 0;
        update_count_period();
        refresh_hook_mask();
    }

    // Enables the recursion-depth-cap protection: once the Lua call stack
    // depth exceeds `max_depth`, the next call raises a catchable Lua error
    // instead of recursing further. Depth is derived from the active Lua
    // frames, so tail calls and error unwinding cannot leave stale depth state.
    void set_recursion_depth_cap(int max_depth)
    {
        hooks.max_depth = max_depth;
        refresh_hook_mask();
    }

    void clear_recursion_depth_cap()
    {
        hooks.max_depth = 0;
        refresh_hook_mask();
    }

    // Enables a memory cap: once total bytes allocated by this Lua instance
    // (tracked via a custom lua_Alloc - see limited_alloc) would exceed
    // `bytes`, the allocator refuses the offending allocation by returning
    // nullptr. Lua treats this exactly like a real out-of-memory condition and
    // raises a catchable "not enough memory" error (visible via run_script's/
    // call<>'s {false, msg} return) - it does NOT crash or corrupt the state.
    // Existing allocations already above the limit are left untouched; only
    // future allocations that would push usage over the limit are rejected.
    // Pass 0 to disable the cap (the default - unlimited).
    void set_memory_limit(std::size_t bytes)
    {
        memory.limit = bytes;
    }

    void clear_memory_limit()
    {
        memory.limit = 0;
    }

    // Total bytes currently allocated by this Lua instance's custom allocator
    // (i.e. everything Lua itself has allocated - state, strings, tables,
    // closures, etc. - not just script-visible data). Always tracked, whether
    // or not a memory limit is set.
    std::size_t get_memory_usage() const
    {
        return memory.bytes_used;
    }

    // Removes a single global, or a single nested field one level deep, so it
    // is no longer reachable from Lua code. `dotted_path` is either a bare
    // global name (e.g. "dofile") or exactly one dot-separated nesting level
    // (e.g. "os.execute"). Deeper paths are not supported.
    //
    // If the parent of a nested path does not exist or is not a table, this
    // is a silent no-op rather than an error - so it is
    // safe to call sandbox_deny("os.execute") even when LuaLib::Os was never
    // opened at all; the two approaches compose without needing to be kept in
    // sync with each other.
    //
    // Nested removal operates on stored fields, without invoking metamethods.
    // LuaCpp does not ship a built-in denylist.
    void sandbox_deny(const std::string& dotted_path)
    {
        const auto dot = dotted_path.find('.');
        if(dot == std::string::npos)
        {
            checked_operation(
            [&](lua_State* L)
            {
                reserve_stack(L, 1);
                lua_pushnil(L);
                write_real_global(dotted_path.c_str());
            });
            protected_globals.erase(dotted_path); // no longer meaningful once nil'd
            return;
        }

        const auto parent_name = dotted_path.substr(0, dot);
        const auto field_name = dotted_path.substr(dot + 1);

        checked_operation(
        [&](lua_State* L)
        {
            reserve_stack(L, 5);
            lua_rawgetp(L, LUA_REGISTRYINDEX, real_globals_key());
            lua_pushlstring(L, parent_name.data(), parent_name.size());
            if(lua_rawget(L, -2) != LUA_TTABLE)
            {
                return;
            }
            const int parent = lua_gettop(L);
            const int table = is_global_proxy(L, parent) ? parent - 1 : parent;
            lua_pushlstring(L, field_name.data(), field_name.size());
            lua_pushnil(L);
            lua_rawset(L, table);
        });
    }

    // Marks an existing Lua global as protected: subsequent script-side
    // attempts to write to it raise a catchable Lua error ("attempt to
    // modify protected global '<name>'") instead of silently overwriting it.
    // Every global set via assign() or expose_func() is protected
    // automatically the moment it is registered - use this to extend the
    // same protection to a global instead set from Lua itself (e.g. via
    // run_script), or to re-protect a name after unprotect_global(). Reads
    // of a protected global are completely unaffected; only writes are
    // rejected. Has no effect on globals set via expose_method/
    // expose_mutable_method, which are not stored as globals at all.
    void protect_global(const std::string& name)
    {
        protected_globals.insert(name);
    }

    // Removes protection from `name`, allowing script code to overwrite it
    // again. No effect if `name` was not protected.
    void unprotect_global(const std::string& name)
    {
        protected_globals.erase(name);
    }

    std::tuple<bool, std::string> run_script(const char* script)
    {
        StackGuard guard(*this);
        // Lua's own loader (luaL_loadstring/lua_load) transparently accepts
        // pre-compiled bytecode when the input starts with the bytecode
        // signature byte '\x1b' ('\27', LUA_SIGNATURE[0]) - it skips the
        // lexer/parser entirely, so a script string can never be "just text"
        // in that case. Precompiled chunks are not sandboxed the same way
        // source is (e.g. crafted bytecode can encode out-of-range constant/
        // register indices that the parser would never produce, historically
        // a source of crashes/memory corruption in Lua and other embedders),
        // so untrusted input must never be allowed to reach the bytecode
        // loader. Reject it up front, before doing anything else.
        if(script != nullptr && script[0] == '\x1b')
        {
            auto msg = std::string("bytecode not allowed");
            log_error(msg);
            return {false, std::move(msg)};
        }

        // Use luaL_loadstring + lua_pcall(L,0,0,0) to discard script return values and prevent stack
        // growth on repeated calls
        if(luaL_loadstring(*this, script) != LUA_OK)
        {
            auto msg = get_error_message(guard.L);
            log_error(msg);
            return {false, std::move(msg)};
        }
        if(lua_pcall(*this, 0, 0, 0) != LUA_OK)
        {
            auto msg = get_error_message(guard.L);
            log_error(msg);
            return {false, std::move(msg)};
        }
        return {true, {}};
    }

    // Assigns a C++ value to a named Lua global, replacing any previous value.
    //
    // bool: pushed as a native Lua boolean; Lua code compares with == true / == false.
    //
    // const char*: the string is copied by Lua immediately; the pointer does not
    //   need to remain valid after assign() returns.
    //
    // Structs and containers: copied in full by value into a new Lua table.
    //   Subsequent Lua-side mutations to the table do not affect the original
    //   C++ object.
    template <typename T>
    void assign(const char* name, const T& value)
    {
        write_protected_global(name, [&](lua_State* L) { push(L, decay_for_push(value)); });
    }

    // Calls a named Lua global function and collects up to N typed return values.
    //
    // ReturnTypes must appear in the same left-to-right order as the Lua
    // function's return values. Specifying fewer types than the function returns
    // is safe; Lua discards the extras. Specifying MORE types causes missing
    // stack slots to be nil, which fails read<T> and returns
    // {false, "expected ..., got nil", ...}. Counts above Lua's fixed-result
    // limit are rejected at compile time.
    //
    // bool ReturnType: expects a native Lua boolean. Integers (even 0 or 1)
    //   fail the lua_isboolean check and produce a type error.
    //
    // On any failure the first tuple element is false and the second is the
    // error message; all ReturnType slots hold their zero-initialised defaults.
    template <typename... ReturnTypes, typename... Args>
    std::tuple<bool, std::string, ReturnTypes...> call(const char* func, Args&&... args)
    {
        static_assert(sizeof...(ReturnTypes) <= luacpp_detail::max_fixed_results,
                      "Lua::call supports at most 250 return values");
        constexpr auto ret_count = static_cast<int>(sizeof...(ReturnTypes));
        StackGuard guard(*this);
        try
        {
            std::optional<std::tuple<ReturnTypes...>> results;
            const auto status =
            protect_operation(guard.L,
                              [&](lua_State* L)
                              {
                                  constexpr auto arg_count = static_cast<int>(sizeof...(Args));
                                  reserve_stack(L, 1 + std::max(arg_count, ret_count));
                                  lua_getglobal(L, func);
                                  if(!lua_isfunction(L, TOP_OF_STACK))
                                  {
                                      throw std::runtime_error("Not a function: " + std::string(func));
                                  }
                                  (push(L, decay_for_push(std::forward<Args>(args))), ...);
                                  lua_call(L, arg_count, ret_count);
                                  results.emplace(
                                  collect<ReturnTypes...>(L, std::index_sequence_for<ReturnTypes...>{}));
                              });
            if(status != LUA_OK)
            {
                auto msg = get_error_message(guard.L);
                log_error(msg);
                return {false, std::move(msg), ReturnTypes{}...};
            }
            return std::tuple_cat(std::make_tuple(true, std::string{}), std::move(*results));
        }
        catch(const std::runtime_error& e)
        {
            log_error(e.what());
            return {false, e.what(), ReturnTypes{}...};
        }
    }

    // Bundles multiple std::shared_ptr<Owner> objects into a single
    // std::tuple, for use with the multi-owner expose_func/expose_method
    // overloads below. Each owner is kept alive for as long as the
    // registered closure exists, exactly like the single-owner overloads -
    // this just extends the mechanism to more than one object at once.
    //
    // Example:
    //   auto sensor = std::make_shared<Sensor>();
    //   auto logger = std::make_shared<Logger>();
    //   lua.expose_func<int>("read_sensor", Lua::keep_alive(sensor, logger), func);
    template <typename... Owners>
    static std::tuple<std::shared_ptr<Owners>...> keep_alive(std::shared_ptr<Owners>... owners)
    {
        return std::make_tuple(std::move(owners)...);
    }

    // Registers a C++ callable as a named Lua global.
    //
    // ReturnTypes - what the function returns to Lua, using the same convention
    //               as call<>: omit for void, one type for a scalar return,
    //               multiple types when the function returns std::tuple<Ts...>.
    // Args        - deduced from the std::function signature.
    //
    // Type mismatches in arguments or return values, and wrong argument counts,
    // are reported as Lua errors (visible to the caller via pcall / call<>).
    //
    // Example - scalar return:
    //   lua.expose_func<int>("add",
    //       std::function<int(int, int)>([](int a, int b){ return a + b; }));
    //
    // Example - multiple returns:
    //   lua.expose_func<int, std::string>("pair",
    //       std::function<std::tuple<int,std::string>(int)>(
    //           [](int n){ return std::make_tuple(n, std::to_string(n)); }));
    //
    // Example - void return:
    //   lua.expose_func("log",
    //       std::function<void(std::string)>(
    //           [](std::string msg){ std::cout << msg << '\n'; }));
    //
    // Pitfalls:
    //   - The callable must be wrapped in std::function; a raw lambda or
    //     function pointer is not accepted because Args... cannot be deduced.
    //   - const char* cannot be used as an Arg type: read<const char*> is
    //     disabled via static_assert to prevent dangling pointers into Lua
    //     memory. Use std::string instead.
    //   - Lambda captures that hold references must outlive the Lua instance.
    //     Value captures are always safe. If a reference capture is needed,
    //     use the overload below that takes a std::shared_ptr<Owner> so the
    //     referent's lifetime is tied to the registered closure instead.
    //   - Registering a name that already exists as a Lua global silently
    //     replaces it; no warning is produced.
    //
    // Implemented in terms of the keep_alive() overload further below (with an
    // empty owner list) so there is only one real registration code path for
    // expose_func, regardless of how many owners (zero, one, or several) are
    // involved.
    template <typename... ReturnTypes, typename... Args>
    void expose_func(const char* name, std::function<lua_return_t<ReturnTypes...>(Args...)> func)
    {
        expose_func<ReturnTypes...>(name, keep_alive(), std::move(func));
    }

    // Same as expose_func above, but keeps `owner` alive until Lua collects
    // the closure or the state closes. Use this overload whenever
    // `func` captures a reference to *owner, or to something owned by it,
    // so the closure can never outlive the referent - the shared_ptr copy
    // captured inside the closure keeps the object alive even if all other
    // owners release it. Implemented in terms of the keep_alive() overload
    // below (wraps `owner` in a 1-element tuple) - kept as its own overload
    // purely so the common single-owner case doesn't require an explicit
    // keep_alive() call at the use site.
    //
    // Example:
    //   auto sensor = std::make_shared<Sensor>();
    //   lua.expose_func<int>("read_sensor", sensor,
    //       std::function<int()>([s = sensor.get()]{ return s->read(); }));
    template <typename... ReturnTypes, typename... Args, typename Owner>
    void expose_func(const char* name,
                     std::shared_ptr<Owner> owner,
                     std::function<lua_return_t<ReturnTypes...>(Args...)> func)
    {
        expose_func<ReturnTypes...>(name, keep_alive(std::move(owner)), std::move(func));
    }

    // Same as expose_func(name, owner, func) above, but keeps MULTIPLE owners
    // alive for as long as the registered Lua closure exists, for callables
    // whose captures reference more than one shorter-lived object. Bundle the
    // owners with the keep_alive() helper below - each is copied by value into
    // the closure alongside func, exactly like the single-owner overload.
    //
    // Example:
    //   auto sensor = std::make_shared<Sensor>();
    //   auto logger = std::make_shared<Logger>();
    //   lua.expose_func<int>("read_sensor", Lua::keep_alive(sensor, logger),
    //       std::function<int()>([s = sensor.get(), l = logger.get()]{ return s->read() + l->count(); }));
    template <typename... ReturnTypes, typename... Args, typename... Owners>
    void expose_func(const char* name,
                     std::tuple<std::shared_ptr<Owners>...> owners,
                     std::function<lua_return_t<ReturnTypes...>(Args...)> func)
    {
        register_global_func(name, make_func_wrapper<ReturnTypes...>(std::move(func), std::move(owners)));
    }

    // Registers a group of C++ callables as fields of a single Lua global
    // table (a "module"/"namespace"), rather than as separate flat globals.
    // Each entry is built with lua_module_func<ReturnTypes...>("field_name",
    // std::function<sig>(...)) - see its documentation above for the exact
    // convention. Entries may have entirely different signatures from one
    // another; each is registered independently, exactly as if it had been
    // passed to expose_func() on its own, except the resulting closure is
    // stored as `module_name.field_name` instead of a bare global.
    //
    // Example:
    //   lua.expose_namespace("example_ns",
    //       lua_module_func<std::vector<XmlNode>>("find",
    //           std::function<std::vector<XmlNode>(std::unordered_map<std::string,std::string>)>(
    //               [](std::unordered_map<std::string,std::string> params) { ... })),
    //       lua_module_func<bool, std::string>("replace",
    //           std::function<std::tuple<bool,std::string>(std::unordered_map<std::string,std::string>,
    //                                                        std::vector<XmlNode>)>(
    //               [](auto params, auto new_data) { ... })),
    //       lua_module_func<>("append",
    //           std::function<void(std::vector<XmlNode>)>([](std::vector<XmlNode> new_data) { ... })));
    //   lua.run_script("local found = example_ns.find({element_name = 'Hardware'})");
    //
    // Like expose_func(), the resulting global (`module_name`) is protected
    // against script-side overwrite by default.
    // Re-calling expose_namespace() with the same module_name replaces the
    // whole table, exactly like re-registering a flat expose_func() global.
    //
    // Pitfalls (same as expose_func()):
    //   - Each callable must be wrapped in std::function.
    //   - Lambda captures that hold references must outlive the Lua instance;
    //     value captures are always safe. If a reference capture is needed,
    //     use one of the owner-keeping overloads below so the referent's
    //     lifetime is tied to the whole module's registered closures instead.
    //   - Registering a module_name that already exists as a Lua global
    //     silently replaces it; no warning is produced.
    //
    // Implemented in terms of the keep_alive() overload further below (with an
    // empty owner list) so there is only one real registration code path for
    // expose_namespace, regardless of how many owners (zero, one, or several)
    // are involved - exactly like expose_func().
    template <typename... Entries>
    void expose_namespace(const char* module_name, Entries... entries)
    {
        expose_namespace(module_name, keep_alive(), std::move(entries)...);
    }

    // Same as expose_namespace above, but keeps `owner` alive for as long as
    // ANY of the module's registered closures exist, even after the module
    // global is replaced or erased if Lua still holds a reference. Use this
    // overload whenever any entry's callable captures a reference to *owner,
    // or to something owned by it - the shared_ptr copy captured inside every
    // entry's closure keeps the object alive even if all other owners release
    // it. Implemented in terms of the keep_alive() overload below (wraps
    // `owner` in a 1-element tuple) - kept as its own overload purely so the
    // common single-owner case doesn't require an explicit keep_alive() call
    // at the use site.
    //
    // Example:
    //   auto document = std::make_shared<std::vector<XmlNode>>();
    //   lua.expose_namespace("example_ns", document,
    //       lua_module_func<std::vector<XmlNode>>("find",
    //           std::function<std::vector<XmlNode>(std::unordered_map<std::string,std::string>)>(
    //               [doc = document.get()](std::unordered_map<std::string,std::string> params) { ... })));
    template <typename Owner, typename... Entries>
    void expose_namespace(const char* module_name, std::shared_ptr<Owner> owner, Entries... entries)
    {
        expose_namespace(module_name, keep_alive(std::move(owner)), std::move(entries)...);
    }

    // Same as expose_namespace(module_name, owner, entries...) above, but
    // keeps MULTIPLE owners alive for as long as ANY of the module's
    // registered closures exist, for callables whose captures reference more
    // than one shorter-lived object. Bundle the owners with the keep_alive()
    // helper - each is copied by value into every entry's closure alongside
    // its function, exactly like the single-owner overload. This is the one
    // real implementation shared by all three expose_namespace() overloads.
    //
    // Example:
    //   auto document = std::make_shared<std::vector<XmlNode>>();
    //   auto logger = std::make_shared<Logger>();
    //   lua.expose_namespace("example_ns", Lua::keep_alive(document, logger),
    //       lua_module_func<>("append", std::function<void(std::vector<XmlNode>)>(
    //           [doc = document.get(), log = logger.get()](std::vector<XmlNode> new_data) { ... })));
    template <typename... Owners, typename... Entries>
    void expose_namespace(const char* module_name, std::tuple<std::shared_ptr<Owners>...> owners, Entries... entries)
    {
        PendingCallables pending(*this);
        write_protected_global(module_name,
                               [&](lua_State* L)
                               {
                                   reserve_stack(L, 4);
                                   lua_newtable(L);
                                   (register_module_entry(L, std::move(entries), owners, pending), ...);
                               });
        pending.commit();
    }

    // Registers a C++ callable as a named method on all Lua instances of StructType.
    //
    // After registration every StructType value pushed to Lua (via assign, call<>,
    // or an expose_func return value) carries a shared metatable whose __index
    // table contains this method, enabling colon-call syntax from Lua:
    //   obj:name(extra_args...)
    //
    // StructType is always the first explicit template argument.
    // ReturnTypes follow the same convention as expose_func<>:
    //   omit for void, one type for a scalar return, multiple for a tuple.
    // The C++ function receives self (the struct) as its first argument by value;
    // any additional arguments follow in order.
    //
    // Example - no extra args:
    //   lua.expose_method<Point, int>("magnitude_sq",
    //       std::function<int(Point)>([](Point p){ return p.x*p.x + p.y*p.y; }));
    //
    // Example - extra args:
    //   lua.expose_method<Point, Point>("translate",
    //       std::function<Point(Point, int, int)>(
    //           [](Point p, int dx, int dy){ return Point{p.x+dx, p.y+dy}; }));
    //
    // Pitfalls:
    //   - Methods must be registered BEFORE any instance of StructType is pushed
    //     to Lua (via assign, call<>, or an expose_func return value). Tables
    //     already in Lua do not retroactively gain the metatable.
    //   - self is read from the Lua table by value on every call. Mutations
    //     inside the C++ function are NOT written back to Lua. Use
    //     expose_mutable_method when the struct must be updated in place.
    //   - self is a BY-VALUE COPY local to this call, living on the C++ call
    //     stack (or, for expose_mutable_method, additionally captured by value
    //     before being written back - see below). Storing its address (e.g.
    //     &self, or a pointer/reference into one of its fields) anywhere that
    //     outlives the call - a global registry, a singleton, a captured
    //     lambda, another container - leaves a dangling pointer the moment the
    //     method returns; the stack slot is reused or popped immediately
    //     afterward. Copy the value (or the specific field) instead of taking
    //     its address.
    //   - const char* cannot be used as an Arg or ReturnType (see expose_func).
    //   - Lambda captures that hold references must outlive the Lua instance.
    //     Value captures are always safe. Use the std::shared_ptr<Owner> overload
    //     below when a reference capture to a shorter-lived object is needed.
    //
    // Implemented in terms of the keep_alive() overload further below (with an
    // empty owner list), the same way as expose_func - see there.
    template <typename StructType, typename... ReturnTypes, typename... Args>
    void expose_method(const char* name, std::function<lua_return_t<ReturnTypes...>(StructType, Args...)> func)
    {
        expose_method<StructType, ReturnTypes...>(name, keep_alive(), std::move(func));
    }

    // Same as expose_method above, but keeps `owner` alive for as long as the
    // registered Lua closure exists. Use this overload whenever `func`
    // captures a reference to *owner, or to something owned by it - see
    // expose_func(name, owner, func) for the full rationale. Implemented in
    // terms of the keep_alive() overload below, the same way as expose_func.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename Owner>
    void expose_method(const char* name,
                       std::shared_ptr<Owner> owner,
                       std::function<lua_return_t<ReturnTypes...>(StructType, Args...)> func)
    {
        expose_method<StructType, ReturnTypes...>(name, keep_alive(std::move(owner)), std::move(func));
    }

    // Same as expose_method(name, owner, func) above, but keeps MULTIPLE owners
    // alive for as long as the registered method closure exists - see
    // expose_func's own multi-owner overload and keep_alive() for the
    // rationale and usage pattern; self/Args are handled the same way as the
    // single-owner expose_method overload.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename... Owners>
    void expose_method(const char* name,
                       std::tuple<std::shared_ptr<Owners>...> owners,
                       std::function<lua_return_t<ReturnTypes...>(StructType, Args...)> func)
    {
        static_assert(has_lua_fields<StructType>::value,
                      "expose_method: StructType must be registered with LUA_REGISTER_STRUCT");

        register_method<StructType>(name, make_method_wrapper<StructType, ReturnTypes...>(std::move(func),
                                                                                          std::move(owners)));
    }

    // Registers a C++ callable as a named mutating method on all Lua instances of StructType.
    //
    // Unlike expose_method, the C++ function receives self as a non-const reference
    // (StructType&). Any modifications made to self are written back into the caller's
    // Lua table before the closure returns, enabling true in-place mutation:
    //
    //   p:translate(1, 1)   -- p.x and p.y are modified in place in the Lua table
    //
    // StructType is always the first explicit template argument.
    // ReturnTypes follow the same convention as expose_method:
    //   omit for void, one type for a scalar return, multiple for a tuple.
    // The C++ function receives self by reference as its first argument;
    // any additional arguments follow in order.
    //
    // Example - void return, modifies self:
    //   lua.expose_mutable_method<Point>("translate",
    //       std::function<void(Point&, int, int)>(
    //           [](Point& p, int dx, int dy){ p.x += dx; p.y += dy; }));
    //
    // Example - scalar return, also modifies self:
    //   lua.expose_mutable_method<Point, int>("scale_and_sum",
    //       std::function<int(Point&, int)>(
    //           [](Point& p, int f){ p.x *= f; p.y *= f; return p.x + p.y; }));
    //
    // Pitfalls:
    //   - Same registration-timing rule as expose_method: register before
    //     pushing instances to Lua.
    //   - Write-back covers only fields declared in LUA_REGISTER_STRUCT for
    //     StructType. Extra keys added to the Lua table by Lua code are
    //     preserved but not managed.
    //   - self follows a copy-mutate-write-back cycle: copied from the Lua
    //     table into a C++ value, mutated by the function, then all registered
    //     fields are written back. There is no shared pointer into Lua memory;
    //     all exchanged fields must be copyable value types (or supported
    //     containers / registered structs thereof).
    //   - self is a BY-VALUE COPY local to this call (see expose_method's
    //     pitfall above for the full rationale). Even though it is passed as
    //     StructType&, that reference refers to a local variable on this call's
    //     C++ stack, NOT to any Lua-managed memory. Storing &self (or a
    //     pointer/reference into one of its fields) anywhere that outlives the
    //     call leaves a dangling pointer; the write-back to Lua happens
    //     separately, by value, after the function returns.
    //   - Lambda captures that hold references must outlive the Lua instance.
    //     Value captures are always safe. Use the std::shared_ptr<Owner>
    //     overload below (or keep_alive() for multiple owners) when a
    //     reference capture to a shorter-lived object is needed - see
    //     expose_func's owner overloads for the full rationale.
    //
    // Implemented in terms of the keep_alive() overload further below (with an
    // empty owner list), the same way as expose_func/expose_method.
    template <typename StructType, typename... ReturnTypes, typename... Args>
    void expose_mutable_method(const char* name, std::function<lua_return_t<ReturnTypes...>(StructType&, Args...)> func)
    {
        expose_mutable_method<StructType, ReturnTypes...>(name, keep_alive(), std::move(func));
    }

    // Same as expose_mutable_method above, but keeps `owner` alive for as long
    // as the registered Lua closure exists. Use this overload whenever `func`
    // captures a reference to *owner, or to something owned by it - see
    // expose_func(name, owner, func) for the full rationale. Implemented in
    // terms of the keep_alive() overload below.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename Owner>
    void expose_mutable_method(const char* name,
                               std::shared_ptr<Owner> owner,
                               std::function<lua_return_t<ReturnTypes...>(StructType&, Args...)> func)
    {
        expose_mutable_method<StructType, ReturnTypes...>(name, keep_alive(std::move(owner)), std::move(func));
    }

    // Same as expose_mutable_method(name, owner, func) above, but keeps
    // MULTIPLE owners alive for as long as the registered method closure
    // exists - see expose_func's own multi-owner overload and keep_alive()
    // for the rationale and usage pattern; self/Args are handled the same way
    // as the single-owner expose_mutable_method overload.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename... Owners>
    void expose_mutable_method(const char* name,
                               std::tuple<std::shared_ptr<Owners>...> owners,
                               std::function<lua_return_t<ReturnTypes...>(StructType&, Args...)> func)
    {
        static_assert(has_lua_fields<StructType>::value,
                      "expose_mutable_method: StructType must be registered with LUA_REGISTER_STRUCT");

        register_method<StructType>(name, make_mutable_method_wrapper<StructType, ReturnTypes...>(std::move(func),
                                                                                                  std::move(owners)));
    }

  private:
    using LuaCloser = std::function<void(lua_State*)>;
    using LuaStatePtr = std::unique_ptr<lua_State, LuaCloser>;
    using LuaFunc = std::function<int(lua_State*)>;
    using CallableId = std::uint64_t;

    struct PendingCallables
    {
        explicit PendingCallables(Lua& owner) : owner(owner)
        {
        }

        ~PendingCallables()
        {
            for(auto id : ids)
            {
                (void)owner.registered_funcs.extract(id);
            }
        }

        void commit()
        {
            ids.clear();
        }

        Lua& owner;
        std::vector<CallableId> ids;
    };

    struct StackGuard
    {
        explicit StackGuard(Lua& owner) : owner(owner), L(owner), top(lua_gettop(L))
        {
            ++owner.active_operations;
        }

        ~StackGuard()
        {
            lua_settop(L, top);
            --owner.active_operations;
        }

        Lua& owner;
        lua_State* L;
        int top;
    };

    template <typename Operation>
    static int protect_operation(lua_State* L, Operation&& operation)
    {
        // Unlike a C closure invoked by lua_pcall, this adds no Lua frame
        // that would show up in call tracing or count against recursion caps.
        return luacpp_detail::protected_call(
        L, [](lua_State* state, void* context) { (*static_cast<Operation*>(context))(state); }, &operation);
    }

    template <typename Operation>
    void checked_operation(Operation&& operation)
    {
        StackGuard guard(*this);
        try
        {
            if(protect_operation(guard.L, std::forward<Operation>(operation)) != LUA_OK)
            {
                throw std::runtime_error(get_error_message(guard.L));
            }
        }
        catch(const std::runtime_error& e)
        {
            log_error(e.what());
            throw;
        }
    }

    template <typename PushValue>
    void write_protected_global(const char* name, PushValue&& push_value)
    {
        const std::string key(name);
        bool inserted = false;
        try
        {
            checked_operation(
            [&](lua_State* L)
            {
                push_value(L);
                inserted = protected_globals.insert(key).second;
                write_real_global(key.c_str());
            });
        }
        catch(...)
        {
            if(inserted)
            {
                protected_globals.erase(key);
            }
            throw;
        }
    }

    static void reserve_stack(lua_State* L, int slots)
    {
        if(!lua_checkstack(L, slots))
        {
            throw std::runtime_error("insufficient Lua stack space");
        }
    }

    // Default LUA_MASKCOUNT period (in Lua VM instructions) used by both
    // enable_instruction_counting() and set_instruction_limit() when the
    // caller doesn't specify one - see either for what the period means.
    static constexpr int DEFAULT_INSTRUCTION_COUNT_PERIOD = 1000;

    // ---------------------------------------------------------------------------
    // Hook-based auditing/protection state (call tracing, instruction counting,
    // instruction limit, recursion depth cap) - see the public enable_*/set_*
    // methods above. All four share a single lua_sethook installation, since
    // Lua only allows one hook callback + mask per lua_State; refresh_hook_mask()
    // merges whichever of these are currently active into one mask.
    // ---------------------------------------------------------------------------
    struct HookState
    {
        // Call tracing - no natural "disabled" sentinel value, so an empty
        // std::function (rather than a separate bool) IS the disabled state.
        LuaCallTraceCallback trace_callback;

        // Instruction counting - needs its own flag since instruction_count == 0
        // does not imply "disabled" (e.g. right after being (re)enabled).
        bool counting_enabled = false;
        std::uint64_t instruction_count = 0;
        int counting_period = 0;

        // Instruction limit (protection) - 0 unambiguously means "no limit set".
        std::uint64_t instruction_limit = 0;
        int instruction_limit_period = 0;

        // Recursion depth cap (protection) - 0 unambiguously means "no cap set".
        int max_depth = 0;

        // Shared LUA_MASKCOUNT period between instruction counting and the
        // instruction limit, since lua_sethook only accepts a single count
        // period per lua_State. See update_count_period().
        int count_period = 0;
    };
    HookState hooks;

    // Sink for print() output - see enable_output_capture/disable_output_capture.
    // Empty by default: print() output is discarded, never written to stdout.
    LuaOutputCallback output_callback;

    // Sink for internal LuaCpp error reports (currently: exceptions thrown by a
    // call-trace callback) - see enable_error_logging/disable_error_logging.
    // Deliberately independent of output_callback: enabling one does not imply
    // or require the other.
    LuaErrorLogCallback error_log_callback;

    // Backs set_memory_limit/get_memory_usage - see limited_alloc. Declared
    // here (before `state`, further down) so it is already default-constructed
    // by the time state's own member initializer calls lua_newstate(), which
    // immediately makes allocator calls through limited_alloc with ud == this.
    struct MemoryState
    {
        std::size_t bytes_used = 0;
        std::size_t limit = 0; // 0 = unlimited (default)
    };
    MemoryState memory;

    // Opens exactly the standard libraries selected by `libs`, using
    // luaL_requiref (matching what luaL_openlibs does internally for each
    // one) instead of the unconditional luaL_openlibs() call. Used by the
    // Lua(LuaLib) constructor - see there for the rationale.
    void open_selected_libs(LuaLib libs)
    {
        struct Entry
        {
            LuaLib flag;
            const char* name;
            lua_CFunction open_fn;
        };
        static constexpr Entry entries[] = {
        {LuaLib::Base, LUA_GNAME, luaopen_base},
        {LuaLib::Table, LUA_TABLIBNAME, luaopen_table},
        {LuaLib::String, LUA_STRLIBNAME, luaopen_string},
        {LuaLib::Math, LUA_MATHLIBNAME, luaopen_math},
        {LuaLib::Os, LUA_OSLIBNAME, luaopen_os},
        {LuaLib::Io, LUA_IOLIBNAME, luaopen_io},
        {LuaLib::Package, LUA_LOADLIBNAME, luaopen_package},
        {LuaLib::Debug, LUA_DBLIBNAME, luaopen_debug},
        {LuaLib::Coroutine, LUA_COLIBNAME, luaopen_coroutine},
        {LuaLib::Utf8, LUA_UTF8LIBNAME, luaopen_utf8},
        };

        for(const auto& entry : entries)
        {
            if(has_lib(libs, entry.flag))
            {
                luaL_requiref(*this, entry.name, entry.open_fn, 1);
                lua_pop(*this, 1); // pop the library table luaL_requiref leaves on the stack
            }
        }
    }

    static void validate_hook_period(int period)
    {
        if(period <= 0)
        {
            throw std::invalid_argument("instruction hook period must be positive");
        }
    }

    // Recomputes the shared LUA_MASKCOUNT period from the active features,
    // since lua_sethook only supports one count period per lua_State.
    void update_count_period()
    {
        int period = 0;
        if(hooks.counting_enabled)
        {
            period = hooks.counting_period;
        }
        if(hooks.instruction_limit > 0)
        {
            period = period == 0 ? hooks.instruction_limit_period : std::min(period, hooks.instruction_limit_period);
        }
        hooks.count_period = period;
    }

    // Merges whichever hook-based features are currently active into a single
    // lua_sethook mask and (re)installs it - or removes the hook entirely when
    // nothing needs it. Must be called after any change to `hooks`.
    void refresh_hook_mask()
    {
        int mask = 0;
        if(hooks.trace_callback || hooks.max_depth > 0)
        {
            mask |= LUA_MASKCALL;
            if(hooks.trace_callback)
            {
                mask |= LUA_MASKRET;
            }
        }
        if(hooks.counting_enabled || hooks.instruction_limit > 0)
        {
            mask |= LUA_MASKCOUNT;
        }

        luacpp_detail::set_hooks(*this, mask == 0 ? nullptr : &Lua::master_hook, mask, hooks.count_period);
    }

    // Reports an internal LuaCpp problem (currently only: an exception thrown
    // from a user-supplied call-trace callback) via error_log_callback, if one
    // is registered. Silently dropped otherwise. Never throws.
    //
    // The message is prefixed with "[LuaCpp] " but is NOT newline-terminated -
    // the consumer's callback is responsible for its own line formatting
    // (e.g. appending '\n' before writing to a stream, or none at all if
    // appending to a structured log record).
    void log_error(std::string_view what)
    {
        if(!error_log_callback)
        {
            return;
        }
        std::string line = "[LuaCpp] ";
        line.append(what);
        try
        {
            error_log_callback(line);
        }
        catch(...)
        {
            // Logging itself must never throw back into hook code.
        }
    }

    // Best-effort function name for a call/return hook event; "?" when Lua
    // couldn't determine one (e.g. anonymous functions, tail calls).
    static std::string get_call_name(lua_State* L, lua_Debug* ar)
    {
        lua_getinfo(L, "nS", ar);
        return ar->name ? std::string(ar->name) : std::string("?");
    }

    static int get_call_depth(lua_State* L)
    {
        lua_Debug ar;
        int depth = 0;
        while(lua_getstack(L, depth, &ar))
        {
            ++depth;
        }
        return depth;
    }

    // Single lua_sethook callback shared by call tracing, instruction counting,
    // the instruction limit, and the recursion depth cap. Recovers the owning
    // Lua instance via lua_getextraspace (set once in the constructor) and
    // dispatches by event type.
    static void master_hook(lua_State* L, lua_Debug* ar)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));
        if(self)
        {
            self->dispatch_hook(L, ar);
        }
    }

    void dispatch_hook(lua_State* L, lua_Debug* ar)
    {
        switch(ar->event)
        {
            case LUA_HOOKCALL:
            case LUA_HOOKTAILCALL:
            {
                const int depth = get_call_depth(L);
                if(hooks.trace_callback)
                {
                    try
                    {
                        hooks.trace_callback(LuaCallTraceEvent{get_call_name(L, ar), true, depth});
                    }
                    catch(const std::exception& e)
                    {
                        log_error(e.what());
                    }
                    catch(...)
                    {
                        log_error("unknown non-std::exception thrown");
                    }
                }
                if(hooks.max_depth > 0 && depth > hooks.max_depth)
                {
                    luaL_error(L, "recursion depth limit exceeded (%d)", hooks.max_depth);
                }
                break;
            }
            case LUA_HOOKRET:
            {
                if(hooks.trace_callback)
                {
                    try
                    {
                        hooks.trace_callback(LuaCallTraceEvent{get_call_name(L, ar), false, get_call_depth(L)});
                    }
                    catch(const std::exception& e)
                    {
                        log_error(e.what());
                    }
                    catch(...)
                    {
                        log_error("unknown non-std::exception thrown");
                    }
                }
                break;
            }
            case LUA_HOOKCOUNT:
            {
                // This branch only fires while LUA_MASKCOUNT is installed, which only
                // happens when counting_enabled and/or instruction_limit is active (see
                // refresh_hook_mask) - so the counter must advance unconditionally here,
                // regardless of whether get_instruction_count() reporting is enabled.
                // Otherwise set_instruction_limit() alone (without also calling
                // enable_instruction_counting()) would never observe progress and an
                // infinite loop would never be aborted.
                hooks.instruction_count += static_cast<std::uint64_t>(lua_gethookcount(L));
                if(hooks.instruction_limit > 0 && hooks.instruction_count >= hooks.instruction_limit)
                {
                    // Lua's luaL_error/lua_pushvfstring only understands its own small
                    // format subset (%d, %s, %f, %p, %c, %U, %I, %%) - NOT the C/glibc
                    // %llu specifier, which would otherwise leak into the error message
                    // verbatim instead of being substituted. Format the number in C++
                    // first and pass it through as a plain %s.
                    luaL_error(L, "instruction limit exceeded (%s)", std::to_string(hooks.instruction_limit).c_str());
                }
                break;
            }
            default:
                break;
        }
    }

    // Replacement for the Lua global `print`, installed by the constructor.
    // Formats arguments exactly like Lua's own print() (tab-separated,
    // honouring __tostring via luaL_tolstring, newline-terminated) but sends
    // the result to output_callback instead of stdout. If output capture has
    // not been enabled (output_callback is empty), the call is a no-op and no
    // formatting work is done at all - print() output goes nowhere by default.
    static int captured_print(lua_State* L)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));
        if(!self || !self->output_callback)
        {
            return 0;
        }

        std::string line;
        const int n = lua_gettop(L);
        for(int i = 1; i <= n; ++i)
        {
            std::size_t len = 0;
            const char* s = luaL_tolstring(L, i, &len);
            if(i > 1)
            {
                line += '\t';
            }
            line.append(s, len);
            lua_pop(L, 1); // pop the string luaL_tolstring pushed
        }
        line += '\n';

        try
        {
            self->output_callback(line);
        }
        catch(...)
        {
            // Never let a user callback's exception propagate into Lua's C call chain.
        }
        return 0;
    }

    // Custom lua_Alloc used in place of Lua's default allocator (l_alloc), so
    // every allocation/reallocation/free can be tracked and, optionally,
    // capped via set_memory_limit(). `ud` is the owning Lua* (passed to
    // lua_newstate as the userdata argument in the constructor).
    //
    // Per the lua_Alloc manual entry: when `ptr` is nullptr, `osize` is NOT a
    // real byte count - it's a type tag (e.g. LUA_TSTRING) identifying what
    // kind of object is being allocated for the first time. Only `osize` is
    // meaningful as a byte count when `ptr` is non-null (a real, previously-
    // tracked allocation is being resized or freed).
    static void* limited_alloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize)
    {
        auto* self = static_cast<Lua*>(ud);
        const std::size_t old_size = ptr ? osize : 0;

        if(nsize == 0)
        {
            std::free(ptr);
            self->memory.bytes_used -= old_size;
            return nullptr;
        }

        if(self->memory.limit > 0)
        {
            const std::size_t projected = self->memory.bytes_used - old_size + nsize;
            if(projected > self->memory.limit)
            {
                // Rejecting here makes Lua treat this exactly like a real
                // out-of-memory condition: it raises a catchable "not enough
                // memory" error that lua_pcall (run_script/call<>) reports via
                // the usual {false, msg} tuple - the existing allocation at
                // `ptr` (if any) is left untouched and still valid.
                self->log_error("memory limit exceeded: refused allocation of " + std::to_string(nsize) +
                                " byte(s) (limit " + std::to_string(self->memory.limit) + ", currently " +
                                std::to_string(self->memory.bytes_used) + " byte(s) in use)");
                return nullptr;
            }
        }

        void* new_ptr = std::realloc(ptr, nsize);
        if(!new_ptr)
        {
            // Genuine system OOM, not our own cap - still logged for visibility.
            self->log_error("memory allocation failed: system out of memory (requested " + std::to_string(nsize) +
                            " byte(s))");
            return nullptr;
        }

        self->memory.bytes_used = self->memory.bytes_used - old_size + nsize;
        return new_ptr;
    }

    // Replaces the panic handler luaL_newstate would otherwise install (we use
    // lua_newstate + our own limited_alloc instead of luaL_newstate, so that
    // default handler is never installed automatically). Mirrors Lua's own
    // default panic behaviour (report the unprotected error) but routes the
    // message through log_error instead of writing directly to stderr. Only
    // fires for errors raised with no lua_pcall protection anywhere on the
    // call stack - should not normally trigger, since run_script/call<> always
    // go through lua_pcall.
    static int panic(lua_State* L)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));

        const char* msg = lua_tostring(L, -1);
        if(!msg)
        {
            msg = "error object is not a string";
        }

        if(self)
        {
            self->log_error(std::string("PANIC: unprotected error in call to Lua API (") + msg + ")");
        }
        return 0;
    }

    // Builds the typed trampoline closure shared by all expose_func overloads.
    // `keep_alive` is captured by value inside the closure purely to extend the
    // lifetime of zero or more owning objects that `func`'s captures may
    // reference; it is never otherwise accessed. Pass an empty std::tuple<>
    // (i.e. keep_alive()'s result with no arguments) when there is nothing to
    // keep alive - see the expose_func(name, owner, func) overload for the
    // rationale.
    template <typename... ReturnTypes, typename... Args, typename KeepAlive>
    static std::unique_ptr<LuaFunc> make_func_wrapper(std::function<lua_return_t<ReturnTypes...>(Args...)> func,
                                                      KeepAlive keep_alive)
    {
        // Typed wrapper: validates argument count, reads typed arguments, invokes
        // the C++ function, and pushes return values onto the Lua stack.
        // Throws std::runtime_error on argument count or type mismatch.
        return std::make_unique<LuaFunc>(
        [func = std::move(func), keep_alive = std::move(keep_alive)](lua_State* L) -> int
        {
            (void)keep_alive; // captured only to extend the owner's lifetime
            constexpr int expected = static_cast<int>(sizeof...(Args));
            if(const int got = lua_gettop(L); got != expected)
            {
                throw std::runtime_error("expected " + std::to_string(expected) + " argument(s), got " +
                                         std::to_string(got));
            }

            auto args = collect_args_from<Args...>(L, FIRST_ARG_NO_SELF, std::index_sequence_for<Args...>{});

            if constexpr(sizeof...(ReturnTypes) == 0)
            {
                std::apply(func, std::move(args));
                return 0;
            }
            else if constexpr(sizeof...(ReturnTypes) == 1)
            {
                push(L, std::apply(func, std::move(args)));
                return 1;
            }
            else
            {
                auto results = std::apply(func, std::move(args));
                push_results(L, results, std::index_sequence_for<ReturnTypes...>{});
                return static_cast<int>(sizeof...(ReturnTypes));
            }
        });
    }

    void register_global_func(const char* name, std::unique_ptr<LuaFunc> wrapper)
    {
        PendingCallables pending(*this);
        write_protected_global(name, [&](lua_State* L) { push_callable(L, std::move(wrapper), pending); });
        pending.commit();
    }

    // Builds a wrapper closure for one LuaModuleFunc entry and stores it as a
    // field of the table currently on top of the Lua stack (used by
    // expose_namespace() - one call per entry, table left on top throughout).
    // `keep_alive` is the same tuple passed to every entry in the module (see
    // expose_namespace's keep_alive-tuple overload) - passed by const& and
    // copied into make_func_wrapper for each entry, since a single tuple of
    // shared_ptr owners is shared across all of a module's entries (copying a
    // shared_ptr is a cheap refcount bump). Unlike register_global_func(), the
    // resulting closure is never itself a Lua global, so it is not added to
    // protected_globals - only the module table as a
    // whole is (see expose_namespace()).
    template <typename... ReturnTypes, typename... Args, typename KeepAlive>
    static void register_module_entry(lua_State* L,
                                      LuaModuleFunc<std::tuple<ReturnTypes...>, std::tuple<Args...>> entry,
                                      const KeepAlive& keep_alive,
                                      PendingCallables& pending)
    {
        push_callable(L, make_func_wrapper<ReturnTypes...>(std::move(entry.func), keep_alive), pending);
        lua_setfield(L, -2, entry.name);
    }

    template <typename T>
    void register_method(const char* name, std::unique_ptr<LuaFunc> wrapper)
    {
        PendingCallables pending(*this);
        checked_operation([&](lua_State* L) { add_method_to_registry<T>(L, name, std::move(wrapper), pending); });
        pending.commit();
    }

    // Builds the typed trampoline closure shared by both expose_method overloads.
    // See make_func_wrapper for the meaning of `keep_alive`.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename KeepAlive>
    static std::unique_ptr<LuaFunc> make_method_wrapper(
    std::function<lua_return_t<ReturnTypes...>(StructType, Args...)> func,
    KeepAlive keep_alive)
    {
        return std::make_unique<LuaFunc>(
        [func = std::move(func), keep_alive = std::move(keep_alive)](lua_State* L) -> int
        {
            (void)keep_alive; // captured only to extend the owner's lifetime
            constexpr int n_method_args = static_cast<int>(sizeof...(Args));
            constexpr int expected = n_method_args + 1; // +1 for implicit self
            if(const int got = lua_gettop(L); got != expected)
            {
                throw std::runtime_error("expected " + std::to_string(n_method_args) + " argument(s), got " +
                                         std::to_string(got - 1));
            }

            auto self = read<StructType>(L, SELF_STACK_INDEX);
            auto args = collect_args_from<Args...>(L, FIRST_ARG_AFTER_SELF, std::index_sequence_for<Args...>{});
            auto all_args = std::tuple_cat(std::make_tuple(std::move(self)), std::move(args));

            if constexpr(sizeof...(ReturnTypes) == 0)
            {
                std::apply(func, std::move(all_args));
                return 0;
            }
            else if constexpr(sizeof...(ReturnTypes) == 1)
            {
                push(L, std::apply(func, std::move(all_args)));
                return 1;
            }
            else
            {
                auto results = std::apply(func, std::move(all_args));
                push_results(L, results, std::index_sequence_for<ReturnTypes...>{});
                return static_cast<int>(sizeof...(ReturnTypes));
            }
        });
    }

    // Builds the typed trampoline closure shared by all three expose_mutable_method
    // overloads. See make_func_wrapper for the meaning of `keep_alive`.
    template <typename StructType, typename... ReturnTypes, typename... Args, typename KeepAlive>
    static std::unique_ptr<LuaFunc> make_mutable_method_wrapper(
    std::function<lua_return_t<ReturnTypes...>(StructType&, Args...)> func,
    KeepAlive keep_alive)
    {
        return std::make_unique<LuaFunc>(
        [func = std::move(func), keep_alive = std::move(keep_alive)](lua_State* L) -> int
        {
            (void)keep_alive; // captured only to extend the owner(s)' lifetime
            constexpr int n_method_args = static_cast<int>(sizeof...(Args));
            constexpr int expected = n_method_args + 1; // +1 for implicit self
            if(const int got = lua_gettop(L); got != expected)
            {
                throw std::runtime_error("expected " + std::to_string(n_method_args) + " argument(s), got " +
                                         std::to_string(got - 1));
            }

            auto self = read<StructType>(L, SELF_STACK_INDEX);
            auto extra_args = collect_args_from<Args...>(L, FIRST_ARG_AFTER_SELF, std::index_sequence_for<Args...>{});

            if constexpr(sizeof...(ReturnTypes) == 0)
            {
                std::apply([&](auto&&... a) { func(self, std::forward<decltype(a)>(a)...); }, std::move(extra_args));
                write_struct_back(L, SELF_STACK_INDEX, self);
                return 0;
            }
            else if constexpr(sizeof...(ReturnTypes) == 1)
            {
                auto result = std::apply([&](auto&&... a) { return func(self, std::forward<decltype(a)>(a)...); },
                                         std::move(extra_args));
                write_struct_back(L, SELF_STACK_INDEX, self);
                push(L, result);
                return 1;
            }
            else
            {
                auto results = std::apply([&](auto&&... a) { return func(self, std::forward<decltype(a)>(a)...); },
                                          std::move(extra_args));
                write_struct_back(L, SELF_STACK_INDEX, self);
                push_results(L, results, std::index_sequence_for<ReturnTypes...>{});
                return static_cast<int>(sizeof...(ReturnTypes));
            }
        });
    }

    // Positive indexes are from the bottom of the stack, negative indexes are
    // from the top of the stack. -1 = top, -2 = second from top, etc.
    //  1 = bottom, 2 = second from bottom, etc.
    static constexpr int TOP_OF_STACK = -1;

    // expose_method/expose_mutable_method always receive self as the first
    // argument, per Lua's colon-call convention (obj:method(...) is sugar for
    // Type.method(obj, ...)) - so self is always stack slot 1, and any extra
    // arguments always start at slot 2. Used by make_method_wrapper/
    // make_mutable_method_wrapper instead of repeating the literals 1 and 2.
    static constexpr int SELF_STACK_INDEX = 1;
    static constexpr int FIRST_ARG_AFTER_SELF = SELF_STACK_INDEX + 1;

    // expose_func has no implicit self, so its arguments start at slot 1 -
    // used by make_func_wrapper instead of a bare literal.
    static constexpr int FIRST_ARG_NO_SELF = 1;

    // Every trampoline closure (expose_func/expose_method/expose_mutable_method)
    // is created with exactly one upvalue holding a callable ID, so both lua_pushcclosure's upvalue count and
    // trampoline()'s lua_upvalueindex() argument always refer to slot 1.
    static constexpr int CALLABLE_UPVALUE_COUNT = 1;

    static std::string get_error_message(lua_State* L)
    {
        const int type = lua_type(L, TOP_OF_STACK);
        if(type == LUA_TSTRING)
        {
            std::size_t size = 0;
            const char* text = lua_tolstring(L, TOP_OF_STACK, &size);
            return {text, size};
        }
        return std::string("Lua error object of type ") + lua_typename(L, type);
    }

    operator lua_State*() const
    {
        if(!state)
        {
            throw std::logic_error("Lua state is closed");
        }
        return state.get();
    }

    // The closure's userdata finalizer retires its ID during normal collection.
    // During lua_close all IDs stay valid until user finalizers finish.
    // Rollback and collection use extract() to unlink an entry and return an
    // owning node handle. The discarded handle is destroyed at the semicolon,
    // so captures that may reenter Lua are released after the map is updated.
    std::unordered_map<CallableId, std::shared_ptr<LuaFunc>> registered_funcs;
    CallableId last_callable_id = 0;

    // Names that script-side writes are currently rejected for - see
    // protect_global/unprotect_global and setup_global_protection_proxy().
    // Every assign()/expose_func() registration inserts its name here
    // automatically; entries are removed again by unprotect_global() and
    // sandbox_deny() (for a bare name it nils out).
    std::unordered_set<std::string> protected_globals;

    int active_operations = 0;

    // Uses lua_newstate (not luaL_newstate) with limited_alloc as the custom
    // allocator and `this` as its userdata, so every allocation is tracked and
    // optionally capped via set_memory_limit(). This is why the constructor
    // installs the panic handler itself (see Lua()) instead of relying on
    // luaL_newstate's automatic one.
    LuaStatePtr state{lua_newstate(&Lua::limited_alloc, this, luaL_makeseed(nullptr)),
                      [](lua_State* L) { lua_close(L); }};

    // ---------------------------------------------------------------------------
    // Read-only C++ globals (script-side write protection for assign()/
    // expose_func()-registered globals)
    //
    // Lua only consults a table's __newindex metamethod for keys that don't
    // already raw-exist in it (lua_load in lapi.c reads the globals table
    // from the registry - LUA_RIDX_GLOBALS - at chunk-load time to bind each
    // chunk's _ENV upvalue). Because assign()/expose_func() write directly
    // into the real globals table, a metamethod attached to THAT table would
    // never fire for a second write to an already-existing key - exactly the
    // case that needs to be caught. So instead, the real globals table is
    // renamed internally ("real_G", kept reachable via a private registry
    // key) and a brand-new, permanently-EMPTY proxy table is installed in
    // its place as LUA_RIDX_GLOBALS. Because the proxy never gains raw
    // entries of its own, its __index/__newindex metamethods fire for every
    // single global read/write from Lua code, without exception - __index
    // transparently forwards reads to real_G; __newindex
    // (protected_newindex) rejects writes to any name in protected_globals
    // and otherwise writes through to real_G. rawset is wrapped to enforce
    // the same rule while keeping the proxy empty. All C++-driven global
    // writes (assign/register_global_func/sandbox_deny) go through
    // write_real_global() instead of lua_setglobal(), bypassing the proxy
    // entirely - protection only ever blocks *script*-side writes, never
    // LuaCpp's own. rawget and next map reads from the proxy to real_G, while
    // pairs returns the proxy itself as iterator state so real_G never escapes
    // to the script.
    // ---------------------------------------------------------------------------

    // Stable registry key under which the real globals table is stashed once
    // the proxy is installed - see setup_global_protection_proxy().
    static const void* real_globals_key()
    {
        static const char sentinel = 0;
        return &sentinel;
    }

    // Writes the value currently on top of the stack directly into the real
    // (unproxied) globals table under `name`, consuming that value. Used for
    // every C++-driven global write so protection never blocks LuaCpp's own
    // writes, only script-side ones.
    void write_real_global(const char* name)
    {
        reserve_stack(*this, 2);
        lua_rawgetp(*this, LUA_REGISTRYINDEX, real_globals_key());
        lua_pushstring(*this, name);
        lua_rotate(*this, -3, -1); // [value, real_G, key] -> [real_G, key, value]
        lua_rawset(*this, -3);
        lua_pop(*this, 1);
    }

    // Snapshots the current (real) globals table under a private registry
    // key, then installs a fresh, permanently-empty proxy table as the
    // "globals table" that lua_getglobal/lua_setglobal and every future
    // chunk's _ENV actually operate on - see the block comment above.
    // Called once, at the end of construction, after every library and
    // `print` have already been installed into the real table.
    void setup_global_protection_proxy()
    {
        lua_rawgeti(*this, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS); // push current (real) globals table
        lua_rawsetp(*this, LUA_REGISTRYINDEX, real_globals_key()); // registry[key] = real_G; pops it

        lua_newtable(*this); // proxy
        lua_newtable(*this); // metatable
        lua_rawgetp(*this, LUA_REGISTRYINDEX, real_globals_key());
        lua_setfield(*this, -2, "__index"); // metatable.__index = real_G
        lua_pushcfunction(*this, &Lua::protected_newindex);
        lua_setfield(*this, -2, "__newindex"); // metatable.__newindex = protected_newindex
        lua_pushliteral(*this, "LuaCpp protected globals");
        lua_setfield(*this, -2, "__metatable"); // prevent setmetatable(_G, ...) from removing protection
        lua_pushcfunction(*this, &Lua::protected_pairs);
        lua_setfield(*this, -2, "__pairs");
        lua_setmetatable(*this, -2); // set metatable on proxy; pops metatable
        lua_pushvalue(*this, -1);
        write_real_global("_G"); // make _G refer to the protected proxy, not real_G
        lua_rawseti(*this, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS); // proxy becomes THE globals table; pops it
    }

    static bool is_global_proxy(lua_State* L, int index)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
        const bool matches = lua_rawequal(L, index, -1);
        lua_pop(L, 1);
        return matches;
    }

    static bool is_protected_global_key(lua_State* L, Lua* self, int key_index)
    {
        if(!self || lua_type(L, key_index) != LUA_TSTRING)
        {
            return false;
        }

        std::size_t len = 0;
        const char* key = lua_tolstring(L, key_index, &len);
        return self->protected_globals.count(std::string(key, len)) > 0;
    }

    static int raise_protected_global_write(lua_State* L, Lua* self, int key_index)
    {
        std::size_t len = 0;
        const char* key = lua_tolstring(L, key_index, &len);
        const std::string name(key, len);
        const auto msg = "attempt to modify protected global '" + name + "'";
        self->log_error(msg);
        return luaL_error(L, "%s", msg.c_str());
    }

    // __newindex metamethod for the globals proxy installed by
    // setup_global_protection_proxy(). Standard __newindex signature:
    // argument 1 = table (the proxy), 2 = key, 3 = value. Raises a catchable
    // Lua error (also reported via log_error) for any string key present in
    // protected_globals; otherwise writes through to the real globals table.
    static int protected_newindex(lua_State* L)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));

        if(is_protected_global_key(L, self, 2))
        {
            return raise_protected_global_write(L, self, 2);
        }

        lua_rawgetp(L, LUA_REGISTRYINDEX, real_globals_key()); // stack: [table, key, value, real_G]
        lua_pushvalue(L, 2); // key
        lua_pushvalue(L, 3); // value
        lua_rawset(L, -3); // real_G[key] = value
        lua_pop(L, 1); // pop real_G
        return 0;
    }

    static int protected_rawset(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        luaL_checkany(L, 2);
        luaL_checkany(L, 3);
        lua_settop(L, 3);

        auto* self = *static_cast<Lua**>(lua_getextraspace(L));
        if(self && is_global_proxy(L, 1))
        {
            if(is_protected_global_key(L, self, 2))
            {
                return raise_protected_global_write(L, self, 2);
            }

            lua_rawgetp(L, LUA_REGISTRYINDEX, real_globals_key());
            lua_pushvalue(L, 2);
            lua_pushvalue(L, 3);
            lua_rawset(L, -3);
            lua_pop(L, 1);
        }
        else
        {
            lua_rawset(L, 1);
        }

        lua_pushvalue(L, 1);
        return 1;
    }

    static int protected_rawget(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        luaL_checkany(L, 2);
        lua_settop(L, 2);

        if(is_global_proxy(L, 1))
        {
            lua_rawgetp(L, LUA_REGISTRYINDEX, real_globals_key());
            lua_pushvalue(L, 2);
            lua_rawget(L, -2);
        }
        else
        {
            lua_pushvalue(L, 2);
            lua_rawget(L, 1);
        }
        return 1;
    }

    static int protected_next(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        lua_settop(L, 2);

        if(is_global_proxy(L, 1))
        {
            lua_rawgetp(L, LUA_REGISTRYINDEX, real_globals_key());
            lua_pushvalue(L, 2);
            if(lua_next(L, -2))
            {
                return 2;
            }
        }
        else if(lua_next(L, 1))
        {
            return 2;
        }
        lua_pushnil(L);
        return 1;
    }

    static int protected_pairs(lua_State* L)
    {
        lua_pushcfunction(L, &Lua::protected_next);
        lua_pushvalue(L, 1);
        lua_pushnil(L);
        return 3;
    }

    // ---------------------------------------------------------------------------
    // Stack I/O - static so they work both from instance methods and from inside
    // expose_func closures that only have a bare lua_State *.
    // ---------------------------------------------------------------------------

    template <typename To, typename From>
    static bool integer_fits(From value)
    {
        if constexpr(std::is_signed_v<From> && !std::is_signed_v<To>)
        {
            return value >= 0 && integer_fits<To>(static_cast<std::make_unsigned_t<From>>(value));
        }
        else if constexpr(std::numeric_limits<To>::digits >= std::numeric_limits<From>::digits)
        {
            return true;
        }
        else if constexpr(std::is_signed_v<From>)
        {
            return value >= static_cast<From>(std::numeric_limits<To>::min()) &&
                   value <= static_cast<From>(std::numeric_limits<To>::max());
        }
        else
        {
            return value <= static_cast<From>(std::numeric_limits<To>::max());
        }
    }

    struct TableReadPath
    {
        static_assert(LUACPP_MAX_TABLE_READ_DEPTH > 0 && LUACPP_MAX_TABLE_READ_DEPTH <= std::numeric_limits<int>::max(),
                      "LUACPP_MAX_TABLE_READ_DEPTH must be a positive int");
        static constexpr int MAX_DEPTH = LUACPP_MAX_TABLE_READ_DEPTH;

        TableReadPath(lua_State* L, int index, const TableReadPath* parent)
            : table(lua_topointer(L, index)), parent(parent), depth(1)
        {
            for(auto* ancestor = parent; ancestor; ancestor = ancestor->parent)
            {
                if(ancestor->table == table)
                {
                    throw std::runtime_error("cycle in Lua table conversion");
                }
            }
            if(parent && parent->depth >= MAX_DEPTH)
            {
                throw std::runtime_error("Lua table conversion depth limit exceeded");
            }
            depth = parent ? parent->depth + 1 : 1;
        }

        const void* table;
        const TableReadPath* parent;
        int depth;
    };

    template <typename T>
    static T read(lua_State* L, int index, const TableReadPath* parent = nullptr)
    {
        const auto actual = std::string(lua_typename(L, lua_type(L, index)));
        if constexpr(std::is_same_v<T, bool>)
        {
            if(!lua_isboolean(L, index))
            {
                throw std::runtime_error("expected boolean, got " + actual);
            }
            return lua_toboolean(L, index) != 0;
        }
        else if constexpr(std::is_integral_v<T>)
        {
            // lua_isinteger returns false for Lua floats, even whole-number ones
            // such as 1.0. Use a floating-point ReturnType if the Lua expression
            // may yield a float.
            if(!lua_isinteger(L, index))
            {
                throw std::runtime_error("expected integer, got " + actual);
            }
            const auto value = lua_tointeger(L, index);
            if(!integer_fits<T>(value))
            {
                throw std::runtime_error("Lua integer is out of range for the requested C++ type");
            }
            return static_cast<T>(value);
        }
        else if constexpr(std::is_floating_point_v<T>)
        {
            // lua_isnumber returns true for Lua integers as well as floats, so
            // integer values are silently widened to the C++ floating-point type.
            if(!lua_isnumber(L, index))
            {
                throw std::runtime_error("expected number, got " + actual);
            }
            return static_cast<T>(lua_tonumber(L, index));
        }
        else if constexpr(std::is_same_v<T, std::string>)
        {
            // lua_isstring returns true for Lua numbers (implicit coercion), so a
            // Lua integer or float value can be read back as std::string.
            // lua_tolstring is used (not lua_tostring) so that the explicit byte
            // length is obtained; this preserves embedded null bytes that
            // std::string{lua_tostring(...)} would otherwise truncate.
            if(!lua_isstring(L, index))
            {
                throw std::runtime_error("expected string, got " + actual);
            }
            std::size_t len = 0;
            const char* ptr = lua_tolstring(L, index, &len);
            return {ptr, len};
        }
        else if constexpr(std::is_same_v<T, const char*>)
        {
            static_assert(!std::is_same_v<T, T>, "read: const char* is unsafe as a return type - "
                                                 "lua_tostring returns a pointer into Lua-managed memory "
                                                 "that becomes invalid after the value is popped from the "
                                                 "stack. Use std::string instead.");
        }
        else if constexpr(has_lua_fields<T>::value)
        {
            if(!lua_istable(L, index))
            {
                throw std::runtime_error("expected table, got " + actual);
            }
            // T result{} zero-initialises all fields before individual reads.
            // If a registered field is absent from the Lua table, lua_getfield
            // returns nil and read<Member> will throw a type error. All registered
            // fields must be present and correctly typed in the Lua table.
            const TableReadPath path(L, index, parent);
            reserve_stack(L, 1);
            T result{};
            std::apply([&](const auto&... fields) { (read_struct_field(L, index, result, fields, path), ...); },
                       LuaFields<T>::value);
            return result;
        }
        else if constexpr(is_std_vector<T>::value)
        {
            if(!lua_istable(L, index))
            {
                throw std::runtime_error("expected table, got " + actual);
            }

            const TableReadPath path(L, index, parent);
            reserve_stack(L, 1);
            T result;
            const lua_Integer len = static_cast<lua_Integer>(lua_rawlen(L, index));
            result.reserve(static_cast<std::size_t>(len));
            for(lua_Integer i = 1; i <= len; ++i)
            {
                lua_rawgeti(L, index, i);
                result.push_back(read<typename T::value_type>(L, -1, &path));
                lua_pop(L, 1);
            }
            return result;
        }
        else if constexpr(is_std_map<T>::value)
        {
            if(!lua_istable(L, index))
            {
                throw std::runtime_error("expected table, got " + actual);
            }

            const TableReadPath path(L, index, parent);
            reserve_stack(L, 3);
            T result;
            const int abs_idx = lua_absindex(L, index);
            lua_pushnil(L); // first key for lua_next
            while(lua_next(L, abs_idx) != 0)
            {
                // key at -2, value at -1
                // push a copy of the key so lua_tostring cannot mutate the original
                // during traversal (lua manual: do not call lua_tolstring on a key directly)
                lua_pushvalue(L, -2);
                auto key = read<typename T::key_type>(L, -1, &path);
                lua_pop(L, 1); // pop key copy
                auto val = read<typename T::mapped_type>(L, -1, &path);
                lua_pop(L, 1); // pop value; leave original key for next iteration
                if(!result.emplace(std::move(key), std::move(val)).second)
                {
                    throw std::runtime_error("distinct Lua table keys convert to the same C++ map key");
                }
            }
            return result;
        }
        else
        {
            static_assert(!std::is_same_v<T, T>, "read: unsupported type");
        }
    }

    template <typename T>
    static void push(lua_State* L, const T& value)
    {
        reserve_stack(L, 2);
        if constexpr(std::is_same_v<T, bool>)
        {
            lua_pushboolean(L, value ? 1 : 0);
        }
        else if constexpr(std::is_integral_v<T>)
        {
            if(!integer_fits<lua_Integer>(value))
            {
                throw std::runtime_error("C++ integer is out of range for Lua");
            }
            lua_pushinteger(L, static_cast<lua_Integer>(value));
        }
        else if constexpr(std::is_floating_point_v<T>)
        {
            lua_pushnumber(L, static_cast<lua_Number>(value));
        }
        else if constexpr(std::is_same_v<T, std::string>)
        {
            lua_pushlstring(L, value.c_str(), value.size());
        }
        else if constexpr(std::is_same_v<T, const char*>)
        {
            lua_pushstring(L, value);
        }
        else if constexpr(has_lua_fields<T>::value)
        {
            lua_newtable(L);
            std::apply([&](const auto&... fields) { (push_struct_field(L, value, fields), ...); }, LuaFields<T>::value);
            attach_methods_if_any<T>(L);
        }
        else if constexpr(is_std_vector<T>::value)
        {
            lua_newtable(L);
            for(lua_Integer i = 0; i < static_cast<lua_Integer>(value.size()); ++i)
            {
                push(L, value[static_cast<std::size_t>(i)]);
                lua_rawseti(L, -2, i + 1); // 1-indexed; table is at -2 after element push
            }
        }
        else if constexpr(is_std_map<T>::value)
        {
            lua_newtable(L);
            for(const auto& [k, v] : value)
            {
                push(L, k);
                push(L, v);
                lua_rawset(L, -3); // table is at -3 after pushing key and value
            }
        }
        else
        {
            static_assert(!std::is_same_v<T, T>, "push: unsupported type");
        }
    }

    // Decays array types (e.g. const char[N] from string literals) to pointers
    // before they reach push(). Other types are forwarded unchanged.
    // Needed because const T& and T&& bind without array-to-pointer decay.
    template <typename T>
    static decltype(auto) decay_for_push(T&& value)
    {
        if constexpr(std::is_array_v<std::remove_reference_t<T>>)
        {
            return static_cast<std::decay_t<std::remove_reference_t<T>>>(std::forward<T>(value));
        }
        else
        {
            return std::forward<T>(value);
        }
    }

    // Reads N typed arguments from the Lua stack starting at position `base`.
    // expose_func passes base=1 (args at 1..N).
    // expose_method / expose_mutable_method pass base=2 (self at 1, args at 2..N+1).
    template <typename... Args, std::size_t... Is>
    static std::tuple<Args...> collect_args_from([[maybe_unused]] lua_State* L, int base, std::index_sequence<Is...>)
    {
        return {read<Args>(L, base + static_cast<int>(Is))...};
    }

    // Pushes each element of a tuple onto the Lua stack in order.
    // Used by expose_func to return multiple values.
    template <typename Tuple, std::size_t... Is>
    static void push_results(lua_State* L, const Tuple& t, std::index_sequence<Is...>)
    {
        reserve_stack(L, static_cast<int>(sizeof...(Is)));
        (push(L, std::get<Is>(t)), ...);
    }

    // Reads N return values from the top of the Lua stack into a typed tuple.
    // Used by call() to collect results after lua_pcall.
    template <typename... ReturnTypes, std::size_t... Is>
    static std::tuple<ReturnTypes...> collect(lua_State* L, std::index_sequence<Is...>)
    {
        constexpr int N = static_cast<int>(sizeof...(ReturnTypes));
        // Stack layout after lua_pcall (N=3): [-3]=first, [-2]=second, [-1]=last
        // index_sequence {0,1,2} maps to stack indices {0-3, 1-3, 2-3} = {-3,-2,-1}
        (void)L;
        return {read<ReturnTypes>(L, static_cast<int>(Is) - N)...};
    }

    // Pushes one field of a registered struct as a named Lua table entry.
    template <typename Struct, typename Member>
    static void push_struct_field(lua_State* L, const Struct& s, const LuaField<Struct, Member>& f)
    {
        push(L, s.*f.ptr);
        lua_setfield(L, -2, f.name); // table is at -2 after the field value was pushed
    }

    // Reads one named table entry into a field of a registered struct.
    template <typename Struct, typename Member>
    static void read_struct_field(lua_State* L,
                                  int idx,
                                  Struct& s,
                                  const LuaField<Struct, Member>& f,
                                  const TableReadPath& path)
    {
        lua_getfield(L, idx, f.name); // pushes field value; idx still refers to the table
        s.*f.ptr = read<Member>(L, -1, &path);
        lua_pop(L, 1);
    }

    // Writes one field from a C++ struct back into an existing Lua table at idx.
    // The counterpart of push_struct_field; used by expose_mutable_method to
    // propagate self mutations back to the Lua-side table.
    template <typename Struct, typename Member>
    static void write_struct_field_back(lua_State* L, int idx, const Struct& s, const LuaField<Struct, Member>& f)
    {
        push(L, s.*f.ptr);
        lua_setfield(L, idx, f.name); // table[f.name] = value; pops the value
    }

    // Writes all registered fields of s back into the Lua table at idx.
    // Used by expose_mutable_method after calling the C++ handler so that any
    // modifications made to self are reflected in the caller's Lua table.
    // Only fields declared in LuaFields<T> are written; extra keys that Lua
    // code may have added to the table are left untouched.
    template <typename T>
    static void write_struct_back(lua_State* L, int idx, const T& s)
    {
        const int abs = lua_absindex(L, idx);
        std::apply([&](const auto&... fields) { (write_struct_field_back(L, abs, s, fields), ...); },
                   LuaFields<T>::value);
    }

    // ---------------------------------------------------------------------------
    // Struct method dispatch
    // ---------------------------------------------------------------------------

    // Non-capturing lua_CFunction used as the trampoline for both expose_func
    // and expose_method/expose_mutable_method closures.
    //
    // Holds a strong reference while calling, independent of registry changes.
    //
    // Calling lua_error()/luaL_error() directly from within this try/catch
    // frame is safe: Lua is compiled as C++ WITHOUT LUA_USE_LONGJMP, so
    // lua_error() propagates via a genuine C++ exception (`throw(lua_longjmp*)`
    // in ldo.c) rather than a raw longjmp. A real C++ throw correctly unwinds
    // this frame - including running fn's destructor - and is safe to
    // propagate through an unrelated try/catch(const std::exception&) block
    // regardless of the compiler's exception model (/EHsc or /EHa), given the
    // /EHa flag applied to luacpp_lua_static in CMakeLists.txt and the absence of
    // LUA_USE_LONGJMP.
    static int trampoline(lua_State* L)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));
        const auto* id = get_callable_id(L, lua_upvalueindex(CALLABLE_UPVALUE_COUNT));
        std::shared_ptr<LuaFunc> fn;
        if(self && id)
        {
            const auto found = self->registered_funcs.find(*id);
            if(found != self->registered_funcs.end())
            {
                fn = found->second;
            }
        }
        if(!fn)
        {
            const char* msg = "stale function reference: the registered C++ callable no longer exists";
            if(self)
            {
                self->log_error(msg);
            }
            return luaL_error(L, "%s", msg);
        }

        try
        {
            return (*fn)(L);
        }
        catch(const std::exception& e)
        {
            if(self)
            {
                self->log_error(e.what());
            }
            return luaL_error(L, "%s", e.what());
        }
    }

    static const void* callable_metatable_key()
    {
        static const char key = 0;
        return &key;
    }

    static const CallableId* get_callable_id(lua_State* L, int index)
    {
        if(lua_type(L, index) != LUA_TUSERDATA || lua_rawlen(L, index) != sizeof(CallableId) ||
           !lua_getmetatable(L, index))
        {
            return nullptr;
        }
        lua_rawgetp(L, LUA_REGISTRYINDEX, callable_metatable_key());
        const bool matches = lua_rawequal(L, -1, -2);
        lua_pop(L, 2);
        return matches ? static_cast<const CallableId*>(lua_touserdata(L, index)) : nullptr;
    }

    static int callable_gc(lua_State* L)
    {
        auto* self = *static_cast<Lua**>(lua_getextraspace(L));
        if(self && self->state)
        {
            if(const auto* id = get_callable_id(L, 1))
            {
                // Lua clears weak keys after marking objects reachable from
                // pending finalizers. If one can still reach the closure,
                // keep it callable and check again in a later collection.
                if(lua_getiuservalue(L, 1, 1) == LUA_TTABLE)
                {
                    lua_pushnil(L);
                    if(lua_next(L, -2))
                    {
                        lua_getmetatable(L, 1);
                        lua_setmetatable(L, 1);
                        return 0;
                    }
                }
                (void)self->registered_funcs.extract(*id);
            }
        }
        return 0;
    }

    static void track_callable_closure(lua_State* L)
    {
        static const char weak_keys_metatable_key = 0;
        // Stack: userdata, closure. The userdata's only link back to the
        // closure must be weak so its own finalizer cannot keep it alive.
        lua_createtable(L, 0, 1);
        if(lua_rawgetp(L, LUA_REGISTRYINDEX, &weak_keys_metatable_key) == LUA_TNIL)
        {
            lua_pop(L, 1);
            lua_createtable(L, 0, 1);
            lua_pushliteral(L, "k");
            lua_setfield(L, -2, "__mode");
            lua_pushvalue(L, -1);
            lua_rawsetp(L, LUA_REGISTRYINDEX, &weak_keys_metatable_key);
        }
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -2);
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
        lua_setiuservalue(L, -3, 1);
        lua_remove(L, -2);
    }

    static void push_callable(lua_State* L, std::unique_ptr<LuaFunc> fn, PendingCallables& pending)
    {
        reserve_stack(L, 5);
        if(lua_rawgetp(L, LUA_REGISTRYINDEX, callable_metatable_key()) == LUA_TNIL)
        {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushcfunction(L, &Lua::callable_gc);
            lua_setfield(L, -2, "__gc");
            lua_pushvalue(L, -1);
            lua_rawsetp(L, LUA_REGISTRYINDEX, callable_metatable_key());
        }

        auto& owner = pending.owner;
        if(owner.last_callable_id == std::numeric_limits<CallableId>::max())
        {
            throw std::runtime_error("Lua callable ID limit exceeded");
        }
        const auto id = ++owner.last_callable_id;
        pending.ids.push_back(id);
        owner.registered_funcs.emplace(id, std::move(fn));
        void* mem = lua_newuserdatauv(L, sizeof(CallableId), 1);
        new(mem) CallableId(id);
        lua_insert(L, -2);
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        lua_pushcclosure(L, &Lua::trampoline, CALLABLE_UPVALUE_COUNT);
        track_callable_closure(L);
    }

    // Returns a unique void* identifying type T in the Lua registry.
    // The address of the function-local static is stable for the process lifetime
    // and unique per template instantiation.
    template <typename T>
    static const void* get_type_key()
    {
        static const char sentinel = 0;
        return &sentinel;
    }

    // Looks up (or creates) the per-type metatable for T in the Lua registry and
    // adds a trampoline closure to its __index sub-table under `name`.
    // Leaves the Lua stack balanced.
    template <typename T>
    static void add_method_to_registry(lua_State* L,
                                       const char* name,
                                       std::unique_ptr<LuaFunc> fn,
                                       PendingCallables& pending)
    {
        reserve_stack(L, 4);
        const bool new_type = lua_rawgetp(L, LUA_REGISTRYINDEX, get_type_key<T>()) == LUA_TNIL;

        if(new_type)
        {
            lua_pop(L, 1);

            lua_newtable(L); // metatable
            lua_newtable(L); // __index table
            lua_setfield(L, -2, "__index"); // metatable.__index = {}

            // Setting __metatable makes this metatable opaque to Lua code:
            // getmetatable(instance) returns this sentinel value instead of the
            // real metatable, and setmetatable(instance, ...) raises "cannot
            // change a protected metatable" (built into Lua's own
            // luaB_setmetatable) - so a script can neither read nor replace an
            // instance's metatable, and therefore can never reach the shared
            // __index table to overwrite/add methods for the type. Note: the
            // debug library intentionally bypasses __metatable
            // (debug.getmetatable/debug.setmetatable) - exclude LuaLib::Debug
            // (see Sandboxing) if this protection must hold against untrusted
            // scripts.
            lua_pushstring(L, typeid(T).name());
            lua_setfield(L, -2, "__metatable");
        }
        // stack: [metatable]

        lua_getfield(L, -1, "__index"); // stack: [metatable, __index_table]

        // Guard against duplicate registration: if `name` already exists in the
        // __index table a second expose_method / expose_mutable_method call with
        // the same name would silently overwrite the first.  Throw instead so the
        // mistake is caught at registration time rather than producing mysterious
        // runtime behaviour.
        lua_pushstring(L, name);
        lua_pushvalue(L, -1);
        lua_rawget(L, -3); // stack: [metatable, __index_table, key, existing_or_nil]
        const bool duplicate = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if(duplicate)
        {
            throw std::runtime_error(std::string("method '") + name + "' is already registered on this type");
        }

        push_callable(L, std::move(fn), pending);
        lua_rawset(L, -3); // __index_table[name] = closure
        lua_pop(L, 1);
        if(new_type)
        {
            lua_rawsetp(L, LUA_REGISTRYINDEX, get_type_key<T>());
        }
        else
        {
            lua_pop(L, 1);
        }
    }

    // Attaches T's method metatable (if any) to the table currently on top of the
    // stack. Looks up the Lua registry; no-op when no methods have been registered
    // for T yet.
    // Instances pushed before any expose_method / expose_mutable_method call for T
    // will not have a metatable and cannot use colon-call syntax. Always register
    // all methods before pushing instances of the type.
    template <typename T>
    static void attach_methods_if_any(lua_State* L)
    {
        lua_pushlightuserdata(L, const_cast<void*>(get_type_key<T>()));
        lua_rawget(L, LUA_REGISTRYINDEX); // push metatable or nil
        if(lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            return;
        }
        // metatable at -1, struct table at -2
        lua_setmetatable(L, -2); // consumes the metatable
    }
};
