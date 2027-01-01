add_library(slash_ai
    src/anthropic.cpp
    src/config.cpp
    src/gemini.cpp
    src/http_provider.cpp
    src/openai.cpp
    src/openai_responses.cpp
    src/provider.cpp
    src/replay.cpp
    src/transport.cpp
    src/world.cpp)
add_library(slash::ai ALIAS slash_ai)

target_include_directories(slash_ai PUBLIC include)
target_link_libraries(slash_ai
    PUBLIC slash::core
    PRIVATE slash::platform slash::world)
if(NOT EMSCRIPTEN)
    target_link_libraries(slash_ai PRIVATE slash_httplib)
endif()
if(APPLE)
    target_link_libraries(slash_ai PRIVATE "-framework CoreFoundation" "-framework Security")
endif()
slash_engine_target(slash_ai)

add_library(slash_ai_commands src/character_draft.cpp src/commands.cpp src/face_review.cpp
    src/npc_draft.cpp src/paint_draft.cpp src/prop_draft.cpp src/review.cpp src/translate.cpp)
add_library(slash::ai_commands ALIAS slash_ai_commands)

target_link_libraries(slash_ai_commands
    PUBLIC slash::ai slash::command
    PRIVATE slash::l10n slash::npc slash::platform slash::procedural slash::render slash::scene3d
            slash::storyboard slash::world)
slash_engine_target(slash_ai_commands)
