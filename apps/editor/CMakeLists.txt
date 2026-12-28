add_library(editor_picking STATIC picking.cpp)
target_include_directories(editor_picking PUBLIC .)
target_link_libraries(editor_picking PUBLIC engine_project engine_assets)
if(NOT TARGET engine_tools)
    return()
endif()

add_library(editor_workspace STATIC workspace.cpp ui.cpp panels.cpp scenes.cpp viewport.cpp
    surface.cpp)
target_include_directories(editor_workspace PUBLIC .)
target_link_libraries(editor_workspace PUBLIC engine_tools engine_runtime project_view editor_picking
    PRIVATE project_shader_compiler)
add_executable(editor main.cpp)
target_link_libraries(editor PRIVATE editor_workspace project_module engine_dialog)
