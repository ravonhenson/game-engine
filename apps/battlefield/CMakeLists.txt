add_library(battlefield_playback STATIC playback.cpp)
target_include_directories(battlefield_playback PUBLIC .)
target_link_libraries(battlefield_playback PUBLIC siege_simulation engine_scene)
if(TARGET engine_gltf_animation)
    target_link_libraries(battlefield_playback PRIVATE engine_gltf_animation)
    target_compile_definitions(battlefield_playback PRIVATE BATTLEFIELD_ANIMATION=1
        BATTLEFIELD_CONTENT_ROOT="${PROJECT_SOURCE_DIR}/assets")
endif()

if(TARGET siege_session)
    add_library(battlefield_feed STATIC live_feed.cpp)
    target_link_libraries(battlefield_feed PUBLIC battlefield_playback siege_session)
endif()

if(TARGET engine AND TARGET battlefield_feed)
    set(live_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    engine_compile_shaders(battlefield_shaders "${live_dir}"
        shaders/live.frag shaders/dusk.frag shaders/dusk_resolve.frag)
    add_executable(battlefield main.cpp live.cpp play.cpp)
    add_dependencies(battlefield battlefield_shaders)
    target_link_libraries(battlefield PRIVATE battlefield_feed siege_clients siege_match
        engine_runtime sandbox_styles)
    if(TARGET engine_tools)
        target_link_libraries(battlefield PRIVATE engine_tools)
        target_compile_definitions(battlefield PRIVATE ENGINE_TOOLS=1)
    else()
        target_link_libraries(battlefield PRIVATE engine)
    endif()
    target_compile_definitions(battlefield PRIVATE LIVE_SHADER_DIR="${live_dir}/")
    target_compile_definitions(battlefield PRIVATE ASSET_DIR="${PROJECT_SOURCE_DIR}/assets/"
        BUILD_CONFIG="$<CONFIG>" BUILD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
endif()
