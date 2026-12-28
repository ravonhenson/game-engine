add_library(engine_math INTERFACE)
target_include_directories(engine_math INTERFACE math/include)
add_library(engine_input INTERFACE)
target_include_directories(engine_input INTERFACE input/include)
add_library(engine_runtime INTERFACE)
target_include_directories(engine_runtime INTERFACE runtime/include)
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
target_include_directories(engine_scene INTERFACE scene/include)
target_link_libraries(engine_scene INTERFACE engine_math)

if(ENGINE_BUILD_PROJECTS)
    add_library(engine_project STATIC project/project.cpp project/files.cpp project/document.cpp
        project/hierarchy.cpp)
    target_include_directories(engine_project PUBLIC project/include)
    target_link_libraries(engine_project PUBLIC engine_math engine_input engine_ecs)
endif()

if(ENGINE_BUILD_ANIMATION)
    add_library(engine_animation STATIC animation/animation.cpp)
    target_include_directories(engine_animation PUBLIC animation/include)
    target_link_libraries(engine_animation PUBLIC engine_math PRIVATE ozz)
endif()

if(ENGINE_BUILD_PHYSICS)
    add_library(engine_physics STATIC physics/physics.cpp)
    target_include_directories(engine_physics PUBLIC physics/include)
    target_link_libraries(engine_physics PUBLIC engine_math PRIVATE Jolt::Jolt)
endif()

if(ENGINE_BUILD_TERRAIN)
    add_library(engine_terrain STATIC terrain/terrain.cpp)
    target_include_directories(engine_terrain PUBLIC terrain/include)
    target_link_libraries(engine_terrain PUBLIC engine_math)
endif()

if(ENGINE_BUILD_GRAPHICS OR ENGINE_BUILD_ASSETS)
    add_library(engine_assets STATIC assets/library.cpp assets/mesh.cpp)
    target_include_directories(engine_assets PUBLIC assets/include PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
endif()

if(TARGET engine_assets AND TARGET engine_animation)
    add_library(engine_gltf_animation STATIC assets/animation/import.cpp)
    target_include_directories(engine_gltf_animation PUBLIC assets/animation/include
        PRIVATE assets "${PROJECT_SOURCE_DIR}/third_party")
    target_link_libraries(engine_gltf_animation PUBLIC engine_assets engine_animation)
endif()

if(NOT ENGINE_BUILD_GRAPHICS)
    return()
endif()

add_library(engine_platform STATIC platform/macos/platform_macos.mm)
target_include_directories(engine_platform PUBLIC platform/include)
target_compile_options(engine_platform PRIVATE -fobjc-arc)
target_link_libraries(engine_platform
    PUBLIC engine_input Vulkan::Vulkan
    PRIVATE "-framework Cocoa" "-framework QuartzCore" "-framework ImageIO")

add_subdirectory(renderer)
if(TARGET engine_overlay_renderer)
    add_library(engine_dialog STATIC platform/macos/dialog.mm)
    target_include_directories(engine_dialog PUBLIC platform/include)
    target_compile_options(engine_dialog PRIVATE -fobjc-arc)
    target_link_libraries(engine_dialog PRIVATE "-framework Cocoa")

    add_library(engine_tools STATIC tools/overlay.cpp)
    target_include_directories(engine_tools PUBLIC tools/include)
    target_link_libraries(engine_tools PUBLIC engine imgui PRIVATE engine_overlay_renderer)
endif()
