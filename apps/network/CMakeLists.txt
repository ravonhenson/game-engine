add_library(siege_session STATIC session.cpp player.cpp)
target_include_directories(siege_session PUBLIC .)
target_link_libraries(siege_session PUBLIC engine_udp siege_protocol)

add_library(siege_clients STATIC client.cpp)
target_link_libraries(siege_clients PUBLIC siege_session)

add_executable(siege_server siege_server.cpp)
target_link_libraries(siege_server PRIVATE engine_udp siege_protocol Threads::Threads)
add_executable(siege_client siege_client.cpp)
target_link_libraries(siege_client PRIVATE siege_clients)
