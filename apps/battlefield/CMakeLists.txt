add_library(battlefield_playback STATIC playback.cpp)
target_include_directories(battlefield_playback PUBLIC .)
target_link_libraries(battlefield_playback PUBLIC siege_simulation engine_scene)

if(TARGET siege_session)
    add_library(battlefield_feed STATIC live_feed.cpp)
    target_link_libraries(battlefield_feed PUBLIC battlefield_playback siege_session)
endif()

if(TARGET engine)
    set(live_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    engine_compile_shaders(battlefield_shaders "${live_dir}"
        shaders/live.frag shaders/dusk.frag shaders/dusk_resolve.frag)
    add_executable(battlefield main.cpp live.cpp)
    add_dependencies(battlefield battlefield_shaders)
    target_link_libraries(battlefield PRIVATE battlefield_feed siege_clients engine sandbox_styles)
    target_compile_definitions(battlefield PRIVATE LIVE_SHADER_DIR="${live_dir}/")
    target_compile_definitions(battlefield PRIVATE ASSET_DIR="${PROJECT_SOURCE_DIR}/assets/"
        BUILD_CONFIG="$<CONFIG>" BUILD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
endif()
