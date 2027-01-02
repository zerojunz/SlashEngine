add_library(slash_net
    src/binary_protocol.cpp
    src/enet.cpp
    src/http.cpp
    src/local.cpp
    src/multiplayer.cpp
    src/prediction.cpp
    src/peer.cpp
    src/replication.cpp
    src/webrtc.cpp
    src/webrtc_native.cpp
    src/webrtc_web.cpp
    src/websocket.cpp)
add_library(slash::net ALIAS slash_net)

target_include_directories(slash_net PUBLIC include)
target_link_libraries(slash_net PUBLIC slash::core slash::world)
slash_engine_target(slash_net)

if(TARGET slash_enet)
    target_link_libraries(slash_net PRIVATE slash_enet)
    target_compile_definitions(slash_net PRIVATE SLASH_NET_ENET=1)
else()
    target_compile_definitions(slash_net PRIVATE SLASH_NET_ENET=0)
endif()
if(TARGET slash_wslay AND TARGET slash_enet AND TARGET slash_mbedtls)
    target_link_libraries(slash_net PRIVATE slash_wslay slash_mbedtls slash::platform)
    target_compile_definitions(slash_net PRIVATE SLASH_NET_WEBSOCKET=1)
else()
    target_compile_definitions(slash_net PRIVATE SLASH_NET_WEBSOCKET=0)
endif()
if(TARGET usrsctp AND TARGET slash_enet AND TARGET slash_mbedtls AND TARGET slash_wslay)
    target_sources(slash_net PRIVATE src/stun.cpp)
    target_link_libraries(slash_net PRIVATE usrsctp)
    target_compile_definitions(slash_net PRIVATE SLASH_NET_WEBRTC=1)
else()
    target_compile_definitions(slash_net PRIVATE SLASH_NET_WEBRTC=0)
endif()
if(WIN32)
    target_compile_definitions(slash_net PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
