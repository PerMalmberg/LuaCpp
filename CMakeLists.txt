cmake_minimum_required(VERSION 4.4)

# The first inclusion owns the build options and all LuaCpp targets.
if(TARGET LuaCpp::LuaCpp)
  return()
endif()

project(LuaCpp CXX)

# ---------------------------------------------------------------------------
# Library-consumption ergonomics
# ---------------------------------------------------------------------------
# LuaCpp is meant to be usable both as a standalone project (its own sample
# executable + test suite) AND as a dependency pulled into a much bigger
# project via add_subdirectory()/FetchContent(). Everything in this section
# exists to make the latter case safe and unobtrusive: no leaking global
# compiler-standard settings onto the parent build, no building/registering
# our own tests or sample executable inside someone else's build, and no
# target-name collisions (a parent project is quite likely to already have
# targets literally named "main" or "tests").
option(LUACPP_BUILD_EXAMPLES "Build LuaCpp's sample executable" ${PROJECT_IS_TOP_LEVEL})
option(LUACPP_BUILD_TESTS "Build and register LuaCpp's own Catch2 test suite" ${PROJECT_IS_TOP_LEVEL})
option(LUACPP_ENABLE_ASAN "Enable AddressSanitizer for LuaCpp's test suite (non-MSVC only)" ${PROJECT_IS_TOP_LEVEL})
option(LUACPP_ENABLE_API_CHECKS "Enable Lua C API assertions, including in Release builds" OFF)
option(LUACPP_INSTALL "Install LuaCpp and its CMake package" ${PROJECT_IS_TOP_LEVEL})
set(LUACPP_LUA_SOURCE_DIR "" CACHE PATH "Local Lua 5.5.1 source tree (instead of downloading Lua)")
set(LUACPP_LUA_ARCHIVE "" CACHE FILEPATH "Local Lua 5.5.1 tar.gz archive (instead of downloading Lua)")
set(LUACPP_MAX_TABLE_READ_DEPTH 64 CACHE STRING "Maximum Lua table nesting depth when converting to C++")
if(NOT LUACPP_MAX_TABLE_READ_DEPTH MATCHES "^[1-9][0-9]*$" OR LUACPP_MAX_TABLE_READ_DEPTH GREATER 2147483647)
  message(FATAL_ERROR "LUACPP_MAX_TABLE_READ_DEPTH must be a decimal integer from 1 to 2147483647")
endif()

# Only force these globally when built standalone. A consuming project may
# already target a different (or higher) C++ standard, or manage
# CMAKE_EXPORT_COMPILE_COMMANDS itself; clobbering those with set() here
# would leak outside this directory (CMAKE_CXX_STANDARD affects every
# target in every subdirectory that doesn't override it). LuaCpp's own
# requirement of C++17 is instead attached directly to the targets that need
# it (see target_compile_features below), so it's still enforced for anyone
# actually linking against LuaCpp without affecting unrelated parts of a
# parent build.
if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

# ---------------------------------------------------------------------------
# Fetch Lua 5.5.1 sources
# ---------------------------------------------------------------------------
include(FetchContent)

block(SCOPE_FOR VARIABLES PROPAGATE luacpp_lua_SOURCE_DIR LUA_SRC_DIR LUA_PUBLIC_HEADERS)
  if(LUACPP_LUA_SOURCE_DIR AND LUACPP_LUA_ARCHIVE)
    message(FATAL_ERROR "Set only one of LUACPP_LUA_SOURCE_DIR and LUACPP_LUA_ARCHIVE.")
  endif()
  if((LUACPP_LUA_SOURCE_DIR OR LUACPP_LUA_ARCHIVE) AND FETCHCONTENT_SOURCE_DIR_LUACPP_LUA)
    message(FATAL_ERROR "Unset FETCHCONTENT_SOURCE_DIR_LUACPP_LUA when using LUACPP_LUA_SOURCE_DIR or LUACPP_LUA_ARCHIVE.")
  endif()

  if(LUACPP_LUA_SOURCE_DIR)
    cmake_path(ABSOLUTE_PATH LUACPP_LUA_SOURCE_DIR NORMALIZE OUTPUT_VARIABLE luacpp_lua_SOURCE_DIR)
    if(NOT IS_DIRECTORY "${luacpp_lua_SOURCE_DIR}")
      message(FATAL_ERROR "LUACPP_LUA_SOURCE_DIR is not a directory: '${luacpp_lua_SOURCE_DIR}'.")
    endif()
  else()
    set(_lua_url "https://www.lua.org/ftp/lua-5.5.1.tar.gz")
    set(_lua_sha256 "1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce")
    if(LUACPP_LUA_ARCHIVE)
      cmake_path(ABSOLUTE_PATH LUACPP_LUA_ARCHIVE NORMALIZE OUTPUT_VARIABLE _lua_url)
      if(NOT EXISTS "${_lua_url}" OR IS_DIRECTORY "${_lua_url}")
        message(FATAL_ERROR "LUACPP_LUA_ARCHIVE is not a file: '${_lua_url}'.")
      endif()
      file(SHA256 "${_lua_url}" _lua_sha256)
    endif()

    FetchContent_Declare(
      luacpp_lua
      URL "${_lua_url}"
      URL_HASH "SHA256=${_lua_sha256}"
    )
    FetchContent_MakeAvailable(luacpp_lua)
  endif()

  # ---------------------------------------------------------------------------
  # Lua static library
  # ---------------------------------------------------------------------------
  set(LUA_SRC_DIR "${luacpp_lua_SOURCE_DIR}/src")
  if(EXISTS "${luacpp_lua_SOURCE_DIR}/lua.h")
    set(LUA_SRC_DIR "${luacpp_lua_SOURCE_DIR}")
  endif()
  set(LUA_PUBLIC_HEADERS lua.h luaconf.h lauxlib.h lualib.h)
  set(LUA_SOURCES
    lapi.c lauxlib.c lbaselib.c lcode.c lcorolib.c lctype.c ldblib.c ldebug.c
    ldo.c ldump.c lfunc.c lgc.c linit.c liolib.c llex.c lmathlib.c lmem.c
    loadlib.c lobject.c lopcodes.c loslib.c lparser.c lstate.c lstring.c
    lstrlib.c ltable.c ltablib.c ltm.c lundump.c lutf8lib.c lvm.c lzio.c
  )
  foreach(_file IN LISTS LUA_PUBLIC_HEADERS LUA_SOURCES)
    if(NOT EXISTS "${LUA_SRC_DIR}/${_file}")
      message(FATAL_ERROR "LuaCpp requires Lua 5.5.1 sources: missing '${LUA_SRC_DIR}/${_file}'. Check your Lua source or archive override.")
    endif()
  endforeach()
  file(STRINGS "${LUA_SRC_DIR}/lua.h" _lua_version REGEX "^#define LUA_VERSION_(MAJOR|MINOR|RELEASE)_N[ \t]+[0-9]+$")
  if(NOT _lua_version MATCHES "MAJOR_N[ \t]+5;" OR NOT _lua_version MATCHES "MINOR_N[ \t]+5;" OR
     NOT _lua_version MATCHES "RELEASE_N[ \t]+1$")
    message(FATAL_ERROR "LuaCpp requires Lua 5.5.1 sources: unexpected version in '${LUA_SRC_DIR}/lua.h'. Check your Lua source or archive override.")
  endif()

  list(TRANSFORM LUA_PUBLIC_HEADERS PREPEND "${LUA_SRC_DIR}/")
  list(TRANSFORM LUA_SOURCES PREPEND "${LUA_SRC_DIR}/")

  # Compile Lua as C++ while keeping the public API's C linkage.
  #
  # Lua's headers (lua.h/lauxlib.h/lualib.h) do NOT wrap their declarations in
  # extern "C" themselves - callers are expected to do that (as Lua.hpp does).
  # If we simply compiled each .c file individually as C++ (LANGUAGE CXX), the
  # *definitions* in those translation units would get C++ name-mangled since
  # they never see an extern "C" block, causing linker errors against code
  # that consumes the C-linkage declarations.
  #
  # We generate a single unity/amalgamated wrapper .cpp that #includes every
  # Lua .c source inside one `extern "C" { ... }` block. This single-TU
  # approach builds and passes all tests reliably on Windows, Linux and
  # macOS (Windows correctness depends on the /EHa flag applied to
  # luacpp_lua_static below), and is kept for its simplicity.
  set(LUA_CXX_WRAPPER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_cxx")

  set(_wrapper "${LUA_CXX_WRAPPER_DIR}/lua_cxx_unity.cpp")
  set(_wrapper_content "// Auto-generated: compiles all Lua .c sources as one C++ TU with C linkage.\n")
  if(LUACPP_ENABLE_API_CHECKS)
    string(APPEND _wrapper_content "#undef NDEBUG\n#define LUA_USE_APICHECK\n")
  endif()
  # Lua intentionally throws through its extern "C" API boundary; its bit-
  # shift expressions trigger C4334 when compiled as C++. Keep both warnings
  # local to the generated Lua amalgamation.
  string(APPEND _wrapper_content "#ifdef _MSC_VER\n#pragma warning(disable: 4297 4334)\n#endif\n")
  string(APPEND _wrapper_content "extern \"C\" {\n")

  foreach(_lua_src IN LISTS LUA_SOURCES)
    string(APPEND _wrapper_content "#include \"${_lua_src}\"\n")
  endforeach()
  string(APPEND _wrapper_content "}\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/LuaInternals.inc\"\n")
  file(CONFIGURE OUTPUT "${_wrapper}" CONTENT "${_wrapper_content}" @ONLY)

  add_library(luacpp_lua_static STATIC "${_wrapper}")
  set_target_properties(luacpp_lua_static PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME Lua)

  target_include_directories(luacpp_lua_static PUBLIC "$<BUILD_INTERFACE:${LUA_SRC_DIR}>")
  target_compile_features(luacpp_lua_static PUBLIC cxx_std_17)

  # Lua's ldo.c auto-selects its error-propagation mechanism based on whether
  # it detects a C++ compiler: when __cplusplus is defined it switches from
  # setjmp/longjmp to throwing/catching a raw `lua_longjmp*` as a C++
  # exception (LUAI_THROW/LUAI_TRY -> throw/catch(...) at the lua_pcall
  # boundary). This is Lua's own documented/supported mechanism for
  # embedding in C++ and, unlike raw longjmp, properly unwinds the C++ stack
  # and runs destructors. This project relies on that behavior, together
  # with the /EHa flag applied to luacpp_lua_static below (required for this to be
  # safe on MSVC), so LUA_USE_LONGJMP is intentionally never defined here.

  # Platform-specific Lua defines and system libraries.
  # lua.c (the interactive REPL) is excluded from the build so LUA_USE_READLINE
  # never pulls in libreadline on any platform.
  if(MSVC)
    target_compile_options(luacpp_lua_static PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> /W3)
    target_compile_definitions(luacpp_lua_static PRIVATE _CRT_SECURE_NO_WARNINGS)

    # MSVC defaults to /EHsc (synchronous C++ exceptions only). Even though
    # Lua no longer uses setjmp/longjmp for error handling (LUA_USE_LONGJMP is
    # intentionally not defined - see above), /EHa is kept as a defense-in-
    # depth requirement: it is documented by Microsoft as the correct model
    # whenever C code with its own error/unwind conventions is compiled as
    # C++ and mixed with real C++ exceptions, and protects against any future
    # reintroduction of LUA_USE_LONGJMP (by this project or a consumer) or
    # any other latent setjmp/longjmp use inside Lua.
    #
    # PUBLIC (not PRIVATE) is essential here: this project is meant to be
    # consumed as a library (via add_subdirectory/FetchContent/find_package)
    # from a much larger project. A PRIVATE flag only affects translation
    # units built inside THIS CMakeLists.txt - it does not reach the
    # consumer's own targets that #include Lua.hpp and call into it. By
    # attaching /EHa (and /bigobj, needed because /EHa generates more unwind
    # metadata) as a PUBLIC usage requirement on luacpp_lua_static, CMake
    # automatically appends both flags to the compile command line of any
    # target that does target_link_libraries(<consumer> PRIVATE|PUBLIC
    # luacpp_lua_static) - including in a completely separate top-level project.
    # MSVC resolves conflicting /EH* switches by taking the last one on the
    # command line, and CMake always places a target's own (PUBLIC/INTERFACE)
    # compile options after the directory-wide defaults, so this reliably
    # overrides the consumer's default /EHsc without them having to do
    # anything themselves.
    target_compile_options(luacpp_lua_static PUBLIC /EHa /bigobj)
  elseif(APPLE)
    # AppleClang doesn't know the GCC-specific -Wmaybe-uninitialized warning;
    # use its closest equivalent instead (see the Linux branch below for why
    # this is downgraded from an error).
    target_compile_options(luacpp_lua_static PRIVATE -O2 -Wall -Wextra -Werror -Wno-error=uninitialized)
    target_compile_definitions(luacpp_lua_static PRIVATE LUA_USE_MACOSX)
    target_link_libraries(luacpp_lua_static PUBLIC m)
  else() # Linux
    # -Wmaybe-uninitialized triggers false positives in the (unmodified) Lua C
    # sources once they are compiled as C++, because GCC's flow analysis for
    # unions/structs differs between the two languages. Downgrade it to a
    # warning instead of disabling -Werror for the rest of the target.
    target_compile_options(luacpp_lua_static PRIVATE -O2 -Wall -Wextra -Werror
      $<$<CXX_COMPILER_ID:GNU>:-Wno-error=maybe-uninitialized>)
    target_compile_definitions(luacpp_lua_static PRIVATE LUA_USE_LINUX)
    target_link_libraries(luacpp_lua_static PUBLIC m dl)
  endif()

endblock()

# ---------------------------------------------------------------------------
# LuaCpp: the target consumers should actually link against.
# ---------------------------------------------------------------------------
# Lua.hpp is header-only on top of the compiled luacpp_lua_static library, so this
# is a plain INTERFACE target: it contributes no object code of its own, it
# just bundles "link against luacpp_lua_static" + "add src/ to the include path"
# (and, transitively via luacpp_lua_static, the /EHa usage requirement on MSVC)
# into a single target consumers can depend on with one line:
#   target_link_libraries(your_target PRIVATE LuaCpp::LuaCpp)
add_library(luacpp_interface INTERFACE)
set_target_properties(luacpp_interface PROPERTIES EXPORT_NAME LuaCpp)
target_link_libraries(luacpp_interface INTERFACE luacpp_lua_static)
target_include_directories(luacpp_interface INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
target_compile_definitions(luacpp_interface INTERFACE LUACPP_MAX_TABLE_READ_DEPTH=${LUACPP_MAX_TABLE_READ_DEPTH})
add_library(LuaCpp::LuaCpp ALIAS luacpp_interface)

if(LUACPP_INSTALL)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)

  set(LUACPP_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/LuaCpp")
  set(LUACPP_INSTALL_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}/LuaCpp")
  target_include_directories(luacpp_interface INTERFACE "$<INSTALL_INTERFACE:${LUACPP_INSTALL_INCLUDEDIR}>")
  target_include_directories(luacpp_lua_static INTERFACE "$<INSTALL_INTERFACE:${LUACPP_INSTALL_INCLUDEDIR}/lua>")

  install(TARGETS luacpp_interface luacpp_lua_static EXPORT LuaCppTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
  install(FILES src/Lua.hpp src/LuaLimits.hpp DESTINATION "${LUACPP_INSTALL_INCLUDEDIR}")
  install(FILES ${LUA_PUBLIC_HEADERS} DESTINATION "${LUACPP_INSTALL_INCLUDEDIR}/lua")
  install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/LuaCpp")
  install(EXPORT LuaCppTargets NAMESPACE LuaCpp:: DESTINATION "${LUACPP_INSTALL_CMAKEDIR}")

  configure_package_config_file(cmake/LuaCppConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/LuaCppConfig.cmake"
    INSTALL_DESTINATION "${LUACPP_INSTALL_CMAKEDIR}")
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/LuaCppConfig.cmake" DESTINATION "${LUACPP_INSTALL_CMAKEDIR}")
endif()

# ---------------------------------------------------------------------------
# Sample host executable
# ---------------------------------------------------------------------------
# Named luacpp_example rather than a generic "main" specifically so it can't
# collide with a target of the same name in whatever parent project pulls
# LuaCpp in via add_subdirectory()/FetchContent(). Gated behind
# LUACPP_BUILD_EXAMPLES (off by default when not the top-level project) so
# it's never built at all unless explicitly requested.
if(LUACPP_BUILD_EXAMPLES)
  add_executable(luacpp_example src/main.cpp)
  target_link_libraries(luacpp_example PRIVATE LuaCpp::LuaCpp)
  if(MSVC)
    target_compile_options(luacpp_example PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> /W4 /WX)
  else()
    target_compile_options(luacpp_example PRIVATE -O2 -Wall -Wextra -Werror)
  endif()

  if(LUACPP_ENABLE_ASAN AND NOT MSVC)
    target_compile_options(luacpp_example PRIVATE -fsanitize=address -fno-omit-frame-pointer)
    target_link_options(luacpp_example PRIVATE -fsanitize=address)
    message(STATUS "ASAN enabled for 'luacpp_example'")
  endif()
endif()

# ---------------------------------------------------------------------------
# Catch2 and tests
# ---------------------------------------------------------------------------
# Everything below - fetching Catch2, building the test binary, enabling
# ASAN, and registering with ctest - only happens for LUACPP_BUILD_TESTS
# (on by default when built standalone, off when consumed as a
# subdirectory). A parent project has no use for LuaCpp's own test suite,
# and forcing enable_testing()/a Catch2 dependency/an extra "tests" target
# onto it would be poor library citizenship - doubly so since "tests" is a
# very likely name for the parent's own test binary.
if(LUACPP_BUILD_TESTS)

  # Guarded in case a parent project already provides Catch2 itself (e.g. it
  # also uses Catch2 for its own tests) - avoids re-fetching or clashing over
  # a different GIT_TAG.
  if(NOT TARGET Catch2::Catch2WithMain)
    FetchContent_Declare(
      Catch2
      GIT_REPOSITORY https://github.com/catchorg/Catch2.git
      GIT_TAG v3.15.2
  )
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
  endif()
  include(Catch)

  add_executable(luacpp_tests src/test.cpp src/test_stack_capacity.cpp)
  target_link_libraries(luacpp_tests PRIVATE LuaCpp::LuaCpp Catch2::Catch2WithMain)
  if(MSVC)
    target_compile_options(luacpp_tests PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> /W4 /WX)
  else()
    target_compile_options(luacpp_tests PRIVATE -O2 -Wall -Wextra -Werror)
  endif()

  if(LUACPP_ENABLE_ASAN AND NOT MSVC)
    target_compile_options(luacpp_tests PRIVATE -fsanitize=address -fno-omit-frame-pointer)
    target_link_options(luacpp_tests PRIVATE -fsanitize=address)
    message(STATUS "ASAN enabled for 'luacpp_tests'")
  endif()

  enable_testing()
  catch_discover_tests(luacpp_tests)

  if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CROSSCOMPILING)
    function(luacpp_add_consumer_test name)
      set(_build "${CMAKE_CURRENT_BINARY_DIR}/${name}")
      add_test(NAME "${name}"
        COMMAND "${CMAKE_CTEST_COMMAND}"
          --build-and-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake-consumer" "${_build}"
          --build-generator "${CMAKE_GENERATOR}"
          --build-generator-platform "${CMAKE_GENERATOR_PLATFORM}"
          --build-generator-toolset "${CMAKE_GENERATOR_TOOLSET}"
          --build-config "$<CONFIG>"
          --build-target luacpp_consumer
          --build-noclean
          --build-options "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" ${ARGN}
          --test-command "${CMAKE_CTEST_COMMAND}" --test-dir "${_build}" -C "$<CONFIG>" --output-on-failure
      )
    endfunction()

    luacpp_add_consumer_test(luacpp_source_consumer
      "-DLUACPP_LUA_SOURCE_DIR=${luacpp_lua_SOURCE_DIR}"
    )
    set(_archive "${CMAKE_CURRENT_BINARY_DIR}/luacpp-lua-source.tar.gz")
    file(GLOB _lua_archive_files RELATIVE "${LUA_SRC_DIR}" "${LUA_SRC_DIR}/*.c" "${LUA_SRC_DIR}/*.h")
    add_test(NAME luacpp_create_lua_archive
      COMMAND "${CMAKE_COMMAND}" -E tar czf "${_archive}" --format=gnutar ${_lua_archive_files}
      WORKING_DIRECTORY "${LUA_SRC_DIR}"
    )
    luacpp_add_consumer_test(luacpp_archive_consumer "-DLUACPP_LUA_ARCHIVE=${_archive}")
    set_tests_properties(luacpp_create_lua_archive PROPERTIES FIXTURES_SETUP luacpp_lua_archive)
    set_tests_properties(luacpp_archive_consumer PROPERTIES FIXTURES_REQUIRED luacpp_lua_archive)
    if(LUACPP_INSTALL)
      set(_package_prefix "${CMAKE_CURRENT_BINARY_DIR}/luacpp-package-prefix")
      add_test(NAME luacpp_install_package
        COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_CURRENT_BINARY_DIR}" --prefix "${_package_prefix}"
          --config "$<CONFIG>"
      )
      luacpp_add_consumer_test(luacpp_installed_consumer
        "-DLUACPP_CONSUMER_USE_PACKAGE=ON" "-DCMAKE_PREFIX_PATH=${_package_prefix}"
      )
      set_tests_properties(luacpp_install_package PROPERTIES FIXTURES_SETUP luacpp_package)
      set_tests_properties(luacpp_installed_consumer PROPERTIES FIXTURES_REQUIRED luacpp_package)
    endif()
  endif()

endif() # LUACPP_BUILD_TESTS

