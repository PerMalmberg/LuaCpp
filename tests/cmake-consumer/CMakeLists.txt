cmake_minimum_required(VERSION 4.4)
project(LuaCppConsumer CXX)

add_library(lua_static INTERFACE)
add_library(LuaCpp INTERFACE)

option(LUACPP_CONSUMER_USE_PACKAGE "Consume the installed LuaCpp package" OFF)
if(LUACPP_CONSUMER_USE_PACKAGE)
  find_package(LuaCpp CONFIG REQUIRED)
else()
  include(FetchContent)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/other-lua")
  FetchContent_Declare(Lua SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/other-lua")

  set(LUACPP_BUILD_EXAMPLES ON)
  add_subdirectory(../.. LuaCpp)
  add_subdirectory(../.. LuaCppAgain)
endif()

add_library(luacpp_consumer_shared SHARED check.cpp)
set_target_properties(luacpp_consumer_shared PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_link_libraries(luacpp_consumer_shared PRIVATE LuaCpp::LuaCpp)

add_executable(luacpp_consumer main.cpp)
target_link_libraries(luacpp_consumer PRIVATE luacpp_consumer_shared)

enable_testing()
add_test(NAME luacpp_consumer_runs COMMAND luacpp_consumer)
