add_library(slash_ui
    src/accessibility.cpp
    src/draw.cpp
    src/gui.cpp
    src/icons.cpp
    src/layout.cpp
    src/line_edit.cpp
    src/rich_text.cpp
    src/scaling.cpp
    src/style.cpp
    src/syntax_highlighter.cpp
    src/text_edit.cpp
    src/text_editor.cpp
    src/theme.cpp
    src/ui.cpp
    src/virtual_views.cpp)
add_library(slash::ui ALIAS slash_ui)

target_include_directories(slash_ui PUBLIC include)
target_link_libraries(slash_ui
    PUBLIC slash::asset slash::core slash::input slash::l10n slash::render slash::text slash::video
           slash::world
    PRIVATE slash::procedural)
slash_engine_target(slash_ui)
target_compile_options(slash_ui PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
