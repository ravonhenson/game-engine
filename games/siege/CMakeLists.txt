add_library(siege_simulation STATIC world.cpp replay.cpp prediction.cpp)
target_include_directories(siege_simulation PUBLIC include)
target_compile_features(siege_simulation PUBLIC cxx_std_20)
target_link_libraries(siege_simulation PUBLIC engine_ecs engine_simulation)

add_library(siege_match STATIC match.cpp)
target_link_libraries(siege_match PUBLIC siege_simulation)

add_library(siege_protocol STATIC protocol.cpp replication.cpp)
target_link_libraries(siege_protocol PUBLIC siege_simulation)
