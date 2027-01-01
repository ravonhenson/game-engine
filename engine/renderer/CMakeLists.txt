# Applications use the same GLSL interfaces and compiler as the built-in passes.
function(engine_compile_shaders target output_dir)
    set(outputs)
    cmake_parse_arguments(SHADER "INDEXED;RAY_QUERY" "" "" ${ARGN})
    set(defines)
    if(SHADER_INDEXED)
        set(defines -DINDEXED_TEXTURES=1)
    endif()
    if(SHADER_RAY_QUERY)
        list(APPEND defines --target-env=vulkan1.2)
    endif()
    foreach(source IN LISTS SHADER_UNPARSED_ARGUMENTS)
        cmake_path(ABSOLUTE_PATH source NORMALIZE)
        cmake_path(GET source FILENAME name)
        if(SHADER_INDEXED)
            set(name "indexed_${name}")
        endif()
        set(output "${output_dir}/${name}.spv")
        add_custom_command(
            OUTPUT "${output}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}"
            COMMAND Vulkan::glslc ${defines} -I "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/shaders"
                    -MD -MF "${output}.d" "${source}" -o "${output}"
            DEPENDS "${source}"
            DEPFILE "${output}.d"
            COMMENT "Compiling ${name}"
            VERBATIM)
        list(APPEND outputs "${output}")
    endforeach()
    add_custom_target(${target} DEPENDS ${outputs})
endfunction()

set(shader_output "${PROJECT_BINARY_DIR}/shaders")
engine_compile_shaders(shaders "${shader_output}"
    shaders/triangle.vert shaders/triangle.frag shaders/scene.vert shaders/scene.frag
    shaders/depth.vert shaders/pyramid.comp shaders/clusters.comp
    shaders/geometry_cull.comp shaders/geometry_pack.comp
    shaders/motion.vert shaders/motion.frag shaders/motion_sky.frag shaders/transparency.frag
    shaders/temporal.frag shaders/temporal_present.frag
    shaders/shadow.vert shaders/shadow_mask.vert shaders/shadow_mask.frag
    shaders/fullscreen.vert shaders/tone.frag shaders/antialias.frag shaders/cull.comp)

engine_compile_shaders(indexed_shaders "${shader_output}" INDEXED
    shaders/scene.vert shaders/scene.frag shaders/motion.vert shaders/motion.frag
    shaders/shadow_mask.vert shaders/shadow_mask.frag shaders/depth.vert shaders/transparency.frag)
engine_compile_shaders(probe_ray_shaders "${shader_output}" RAY_QUERY
    shaders/probe_rays.comp shaders/probe_skin.comp shaders/probe_place.comp
    shaders/probe_light.comp shaders/probe_blend.comp)
add_dependencies(shaders indexed_shaders probe_ray_shaders)

add_library(engine STATIC
    engine.cpp
    package.cpp
    vulkan/acceleration.cpp
    vulkan/asset_cache.cpp
    vulkan/clusters.cpp
    vulkan/context.cpp
    vulkan/environment.cpp
    vulkan/frame_graph.cpp
    vulkan/geometry.cpp
    vulkan/geometry_draw.cpp
    vulkan/geometry_table.cpp
    vulkan/instancing.cpp
    vulkan/local_shadows.cpp
    vulkan/passes.cpp
    vulkan/pipelines.cpp
    vulkan/probe_changes.cpp
    vulkan/probe_skin.cpp
    vulkan/probe_update.cpp
    vulkan/profiler.cpp
    vulkan/ray_queries.cpp
    vulkan/resources.cpp
    vulkan/swapchain.cpp
    vulkan/temporal.cpp
    vulkan/vk_renderer.cpp)
target_include_directories(engine PUBLIC include PRIVATE .)
target_compile_definitions(engine PRIVATE SHADER_DIR="${shader_output}")
target_link_libraries(engine PUBLIC engine_scene engine_probes engine_input engine_profiling engine_render_graph
    PRIVATE engine_asset_io engine_platform Vulkan::Vulkan)
add_dependencies(engine shaders)

# Low-level triangle and lifecycle tests opt into the backend API.
add_library(engine_vulkan INTERFACE)
target_include_directories(engine_vulkan INTERFACE .)
target_link_libraries(engine_vulkan INTERFACE engine engine_platform engine_assets)

if(TARGET imgui_vulkan)
    add_library(engine_overlay_renderer STATIC vulkan/overlay.cpp)
    target_include_directories(engine_overlay_renderer PUBLIC overlay)
    target_link_libraries(engine_overlay_renderer PRIVATE engine_vulkan imgui_vulkan)
endif()
