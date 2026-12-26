add_library(engine_math INTERFACE)
target_include_directories(engine_math INTERFACE math/include)
add_library(engine_input INTERFACE)
target_include_directories(engine_input INTERFACE input/include)
add_library(engine_profiling INTERFACE)
target_include_directories(engine_profiling INTERFACE profiling/include)
add_library(engine_ecs STATIC ecs/entity.cpp ecs/components.cpp ecs/world.cpp)
target_include_directories(engine_ecs PUBLIC ecs/include)
target_compile_features(engine_ecs PUBLIC cxx_std_20)

add_library(engine_simulation STATIC simulation/collision.cpp)
target_include_directories(engine_simulation PUBLIC simulation/include)
target_compile_features(engine_simulation PUBLIC cxx_std_20)

# Public scene descriptions have no window or GPU dependency.
add_library(engine_scene INTERFACE)
target_include_directories(engine_scene INTERFACE renderer/include)
target_link_libraries(engine_scene INTERFACE engine_input engine_math engine_profiling)

if(NOT ENGINE_BUILD_GRAPHICS)
    return()
endif()

add_library(engine_assets STATIC assets/mesh.cpp)
target_include_directories(engine_assets PUBLIC assets/include PRIVATE "${PROJECT_SOURCE_DIR}/third_party")

add_library(engine_platform STATIC platform/macos/platform_macos.mm)
target_include_directories(engine_platform PUBLIC platform/include)
target_compile_options(engine_platform PRIVATE -fobjc-arc)
target_link_libraries(engine_platform
    PUBLIC engine_input Vulkan::Vulkan
    PRIVATE "-framework Cocoa" "-framework QuartzCore" "-framework ImageIO")

add_subdirectory(renderer)
