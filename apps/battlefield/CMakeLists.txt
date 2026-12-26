add_library(battlefield_playback STATIC playback.cpp)
target_include_directories(battlefield_playback PUBLIC .)
target_link_libraries(battlefield_playback PUBLIC siege_simulation engine_scene)

if(TARGET engine)
    add_executable(battlefield main.cpp)
    target_link_libraries(battlefield PRIVATE battlefield_playback engine sandbox_styles)
    target_compile_definitions(battlefield PRIVATE ASSET_DIR="${PROJECT_SOURCE_DIR}/assets/"
        BUILD_CONFIG="$<CONFIG>" BUILD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
endif()
