cmake_minimum_required(VERSION 3.24)
project(engine LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Accept the original switch in existing build directories and research scripts.
if(DEFINED SIEGE_BUILD_GRAPHICS AND NOT DEFINED ENGINE_BUILD_GRAPHICS)
    set(ENGINE_BUILD_GRAPHICS "${SIEGE_BUILD_GRAPHICS}")
endif()
option(ENGINE_BUILD_GRAPHICS "Build the macOS Vulkan renderer and sandbox apps" ${APPLE})
option(BUILD_SIEGE "Build the Siege demo, replay runner and ECS benchmark" ON)
include(CTest)

if(ENGINE_BUILD_GRAPHICS)
    if(NOT APPLE)
        message(FATAL_ERROR "The window backend currently requires macOS. Use -DENGINE_BUILD_GRAPHICS=OFF for headless builds.")
    endif()
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    find_package(Vulkan REQUIRED COMPONENTS glslc)
endif()

add_subdirectory(engine)

add_executable(sawmill apps/headless/sawmill.cpp)
target_link_libraries(sawmill PRIVATE engine_ecs engine_simulation)

if(BUILD_SIEGE)
    add_subdirectory(games/siege)
    add_executable(breach apps/headless/main.cpp)
    target_link_libraries(breach PRIVATE siege_simulation)
    add_executable(ecs_bench apps/benchmark/ecs.cpp)
    target_link_libraries(ecs_bench PRIVATE siege_simulation engine_ecs engine_profiling)
endif()

if(ENGINE_BUILD_GRAPHICS)
    add_subdirectory(apps/sandbox)
endif()

if(BUILD_SIEGE)
    add_subdirectory(apps/battlefield)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
