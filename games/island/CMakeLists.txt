add_library(island_world STATIC world.cpp)
target_include_directories(island_world PUBLIC include)
target_link_libraries(island_world PUBLIC engine_terrain)

add_library(island_storage STATIC storage/storage.cpp)
target_include_directories(island_storage PUBLIC storage/include)
target_link_libraries(island_storage PUBLIC island_world)
