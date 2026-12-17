// The prompt panel: text and images to a model, which edits the world through the engine's
// commands.
#include "colors.hpp"
#include "prompting.hpp"

#include "slash/ai/commands.hpp"
#include "slash/ai/config.hpp"
#include "slash/command/mcp.hpp"
#include "slash/editor/editor.hpp"
#include "slash/history/recorder.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace slash::editor {
namespace {

// The engine's commands a prompt may use: the ones agents use most, less those that run the game
// or replace the scene, which are the editor's to do; and the code.* commands and editor.select.
// The history is the person's too: undo, redo and restoring a snapshot are theirs.
constexpr std::array<std::string_view, 15> kLeftOut{
    "scene.new",     "scene.open",       "play",         "pause",        "step", "run.until",
    "input.inject",  "events.subscribe", "events.read",  "playtest.run", "undo", "redo",
    "world.restore", "world.snapshot",   "editor.prompt"};

constexpr std::string_view kInstructions =
    "You are the assistant in the SlashEngine editor, where a person edits a game's world as it "
    "runs. Make the change they ask for by calling the tools, which are the engine's commands: "
    "every call edits the open world at once and the person sees it. Read before you change what "
    "you haven't seen (entity.get, world.query, scene.get, schema.get). Prefer few calls: batch "
    "several edits, set only the fields that change. 2D positions are in pixels with y down; 3D "
    "is in meters with y up. When you are done, answer in one or two plain sentences that say "
    "what you changed. If you can't do it, say why without changing anything.";

// What a selected entity holds, cut to this many characters for the context.
constexpr std::size_t kSelectionChars = 4000;
// A command's params as the panel shows them.
constexpr std::size_t kCommandChars = 160;
// A tool's result as the model reads it, cut to this many characters (a whole scene.get can be
// megabytes), and the biggest image a prompt sends.
constexpr std::size_t kResultChars = 24000;
constexpr std::size_t kMaxImageBytes = std::size_t{20} << 20U;
// Frames to wait for the view before the prompt goes without it, as when the window is hidden.
constexpr int kViewFrames = 120;
// Messages the conversation keeps; older turns are dropped whole, and images sent with turns
// before the last are dropped too.
constexpr std::size_t kMaxMessages = 80;

std::string cut(std::string text, std::size_t length) {
    if (text.size() > length) {
        text.resize(length);
        text += "...";
    }
    return text;
}

std::string_view media_type(std::string_view path) {
    const auto ends = [&](std::string_view suffix) {
        if (path.size() < suffix.size()) {
            return false;
        }
        std::string end(path.substr(path.size() - suffix.size()));
        std::ranges::transform(end, end.begin(), [](char c) {
            return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        });
        return end == suffix;
    };
    if (ends(".png")) {
        return "image/png";
    }
    if (ends(".jpg") || ends(".jpeg")) {
        return "image/jpeg";
    }
    if (ends(".gif")) {
        return "image/gif";
    }
    if (ends(".webp")) {
        return "image/webp";
    }
    return {};
}

// What a line of the prompt panel starts with.
std::string_view prefix_of(PromptLine::Kind kind) {
    switch (kind) {
    case PromptLine::Kind::Person:
        return "> ";
    case PromptLine::Kind::Command:
        return "  - ";
    default:
        return "";
    }
}

// Keeps the conversation small: images only in the last turn the person sent, and at most
// kMaxMessages messages, dropping whole turns from the start (a turn starts with a User message).
void trim_conversation(std::vector<ai::Message>& messages) {
    std::size_t last_user = messages.size();
    for (std::size_t i = 0; i < messages.size(); ++i) {
        if (messages[i].role == ai::Role::User) {
            last_user = i;
        }
    }
    for (std::size_t i = 0; i < last_user; ++i) {
        if (!messages[i].images.empty()) {
            messages[i].images.clear();
            messages[i].text += " [an image was sent here]";
        }
    }
    while (messages.size() > kMaxMessages) {
        const auto next =
            std::find_if(messages.begin() + 1, messages.end(),
                         [](const ai::Message& m) { return m.role == ai::Role::User; });
        if (next == messages.end()) {
            break;
        }
        messages.erase(messages.begin(), next);
    }
}

} // namespace

Editor::~Editor() {
    forget_snapshot_pictures();
    // A prompt still running holds its history change open; closing the editor lets go of it, so
    // the session's later edits make changes of their own.
    if (prompting()) {
        if (history::Recorder* recorder = session_->options().history; recorder != nullptr) {
            recorder->release();
        }
    }
}

void Editor::prompt_note(PromptLine::Kind kind, std::string text) {
    prompt_log_.push_back({.kind = kind, .text = std::move(text)});
    ++prompt_serial_;
    while (prompt_log_.size() > kConsoleLines) {
        prompt_log_.pop_front();
    }
}

void Editor::set_assistant(std::shared_ptr<ai::Provider> provider, std::string model) {
    if (!prompting_) {
        prompting_ = std::make_unique<Prompting>();
    }
    prompting_->provider = std::move(provider);
    prompting_->model = std::move(model);
}

Result<std::shared_ptr<ai::Provider>> Editor::assistant() {
    if (!prompting_) {
        prompting_ = std::make_unique<Prompting>();
    }
    Prompting& p = *prompting_;
    if (!p.provider) {
        const std::string& root = session_->options().project_root;
        auto config = ai::load_config(root);
        if (!config) {
            return make_error(ErrorCode::InvalidArgument,
                              "no model to prompt: " + config.error().message +
                                  " (providers.json names one, see docs/reference/providers.md)");
        }
        const ai::OpenOptions options{.project_root = root,
                                      .write_replays = session_->options().write_files};
        const bool has_role = config.value().roles.contains("assistant");
        auto opened = ai::open(config.value(), has_role ? "assistant" : "", options);
        if (!opened) {
            return make_error(ErrorCode::InvalidArgument,
                              "no model to prompt: " + opened.error().message);
        }
        p.provider = opened.value().provider;
        p.model = opened.value().provider_name + "/" + opened.value().model;
    }
    if (p.tools.empty()) {
        std::vector<std::string> names;
        for (const std::string_view name : command::mcp::core_commands()) {
            if (std::ranges::find(kLeftOut, name) == kLeftOut.end() &&
                session_->commands().find(name) != nullptr) {
                names.emplace_back(name);
            }
        }
        // The game's code too, so a prompt can write it, and the selection.
        for (const std::string_view name :
             {"code.list", "code.read", "code.edit", "code.write", "editor.select"}) {
            if (session_->commands().find(name) != nullptr) {
                names.emplace_back(name);
            }
        }
        auto tools = ai::command_tools(session_->commands(), names);
        if (!tools) {
            return tools.error();
        }
        p.tools = std::move(tools).value();
    }
    return p.provider;
}

bool Editor::prompting() const noexcept {
    return prompting_ && prompting_->running;
}

bool Editor::wants_view() const noexcept {
    return prompting_ && prompting_->running && prompting_->waiting_for_view;
}

Result<void> Editor::prompt(const std::string& text, PromptOptions options) {
    if (prompting()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a prompt is running: wait for its reply, or stop it");
    }
    if (mode_ == Mode::Play) {
        return make_error(ErrorCode::InvalidArgument,
                          "the game is playing: stop it first, so the prompt edits the world as "
                          "authored");
    }
    // Images mentioned as @path go with the prompt too.
    for (std::size_t at = text.find('@'); at != std::string::npos; at = text.find('@', at + 1)) {
        const std::size_t end = text.find_first_of(" \t\n,;()", at);
        const std::string path =
            text.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
        if (!media_type(path).empty() &&
            std::ranges::find(options.images, path) == options.images.end()) {
            options.images.push_back(path);
        }
    }
    auto provider = assistant();
    if (!provider) {
        return provider.error();
    }
    Prompting& p = *prompting_;
    ai::Message asked{.role = ai::Role::User, .text = text};
    for (std::size_t i = 0; i < options.images.size(); ++i) {
        const std::string& path = options.images[i];
        const std::string_view type = media_type(path);
        if (type.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "/images/" + std::to_string(i) + ": \"" + path +
                                  "\" is not a .png, .jpg, .gif or .webp file");
        }
        // Only the project's own files go to the model.
        auto resolved = session_->resolve_path(path);
        if (!resolved) {
            return make_error(ErrorCode::InvalidArgument,
                              "/images/" + std::to_string(i) + ": " + resolved.error().message);
        }
        auto bytes = platform::read_file_in(session_->options().project_root, resolved.value());
        if (!bytes) {
            return make_error(ErrorCode::NotFound,
                              "/images/" + std::to_string(i) + ": " + bytes.error().message);
        }
        if (bytes.value().size() > kMaxImageBytes) {
            return make_error(ErrorCode::InvalidArgument,
                              "/images/" + std::to_string(i) + ": \"" + path + "\" is over 20 MB");
        }
        asked.images.push_back({.media_type = std::string(type), .data = std::move(bytes).value()});
    }
    const bool needs_vision = !asked.images.empty() || options.view;
    if (needs_vision && !p.provider->capabilities().vision) {
        return make_error(ErrorCode::InvalidArgument,
                          "the assistant's model takes no images: send the text alone, or name a "
                          "model that sees in providers.json");
    }

    std::string shown = text;
    for (const std::string& path : options.images) {
        if (shown.find("@" + path) == std::string::npos) {
            shown += " [" + path + "]";
        }
    }
    if (options.view) {
        shown += " [the view]";
    }
    prompt_note(PromptLine::Kind::Person, std::move(shown));
    p.asked = std::move(asked);
    p.running = true;
    p.rounds = 0;
    p.steps_before = session_->recorded_steps();
    p.history_before = session_->history_changes();
    p.view_frames = 0;
    p.label = "prompt: " + cut(text, 60);
    // Every round's edits are one history change, however long the model takes between them.
    if (history::Recorder* recorder = session_->options().history; recorder != nullptr) {
        recorder->hold(session_->history_client());
    }
    // The view is drawn by the window: in Headless Mode there is none.
    p.waiting_for_view = options.view && drawn_;
    if (options.view && !drawn_) {
        prompt_note(PromptLine::Kind::Note, "no view to send in Headless Mode; sending the text");
    }
    if (!p.waiting_for_view) {
        p.messages.push_back(std::move(p.asked));
        start_round();
    }
    return {};
}

void Editor::view_drawn(std::string png) {
    if (!wants_view()) {
        return;
    }
    Prompting& p = *prompting_;
    p.waiting_for_view = false;
    if (png.empty()) {
        prompt_note(PromptLine::Kind::Note, "the view couldn't be read; sending the text");
    } else {
        p.asked.images.push_back({.media_type = "image/png", .data = std::move(png)});
    }
    p.messages.push_back(std::move(p.asked));
    start_round();
}

std::string Editor::prompt_context() const {
    std::string context(kInstructions);
    const world::World& game = session_->world();
    context += "\n\nThe open scene has " + std::to_string(game.size()) + " entities";
    if (const std::string& scene = session_->scene_path(); !scene.empty()) {
        context += ", from " + scene;
    }
    context += ". The viewport is " + std::to_string(static_cast<int>(viewport_.size.x)) + "x" +
               std::to_string(static_cast<int>(viewport_.size.y)) + " pixels.";
    if (selection_.empty()) {
        context += " Nothing is selected.";
        return context;
    }
    context += R"( Selected, first is the one meant by "this" or "it":)";
    for (const std::string& id : selection_) {
        json::Value params;
        params["id"] = id;
        const command::Reply got = session_->call("entity.get", params);
        context +=
            "\n" +
            (got.ok ? cut(json::write(got.value, json::Style::Compact), kSelectionChars) : id);
    }
    return context;
}

void Editor::start_round() {
    Prompting& p = *prompting_;
    ai::Request request;
    request.messages.push_back({.role = ai::Role::System, .text = prompt_context()});
    request.messages.insert(request.messages.end(), p.messages.begin(), p.messages.end());
    request.tools = p.tools;
    p.call = std::make_unique<ai::Call>(p.provider, std::move(request), true);
}

void Editor::advance_prompt() {
    // A view that never comes, as from a hidden window, doesn't hold the prompt.
    if (wants_view() && ++prompting_->view_frames > kViewFrames) {
        view_drawn({});
    }
    if (!prompting() || !prompting_->call || !prompting_->call->done()) {
        return;
    }
    Prompting& p = *prompting_;
    const Result<ai::Response> result = *p.call->result();
    p.call.reset();
    if (!result) {
        prompt_note(PromptLine::Kind::Error, result.error().message);
        finish_prompt({});
        return;
    }
    const ai::Message& reply = result.value().message;
    p.messages.push_back(reply);
    if (reply.tool_calls.empty()) {
        if (!reply.text.empty()) {
            prompt_note(PromptLine::Kind::Reply, reply.text);
        }
        finish_prompt({});
        return;
    }
    if (!reply.text.empty()) {
        prompt_note(PromptLine::Kind::Reply, reply.text);
    }
    for (const ai::ToolCall& call : reply.tool_calls) {
        std::string name = call.name;
        std::ranges::replace(name, '_', '.');
        // A command's own underscores (engine_describe aside) come back as dots: name the
        // command as the session knows it.
        if (session_->commands().find(name) == nullptr) {
            name = call.name;
        }
        prompt_note(PromptLine::Kind::Command,
                    name + " " +
                        cut(json::write(call.arguments, json::Style::Compact), kCommandChars));
    }
    // Only the tools offered run: a model may name any command.
    ai::Message offered = reply;
    std::erase_if(offered.tool_calls, [&](const ai::ToolCall& call) {
        return std::ranges::none_of(
            p.tools, [&](const ai::ToolSpec& tool) { return tool.name == call.name; });
    });
    std::vector<ai::Message> ran = ai::run_tool_calls(*session_, offered);
    std::vector<ai::Message> results;
    for (const ai::ToolCall& call : reply.tool_calls) {
        const auto done = std::ranges::find(ran, call.id, &ai::Message::tool_call_id);
        if (done != ran.end()) {
            results.push_back(std::move(*done));
            if (results.back().text.size() > kResultChars) {
                results.back().text = cut(std::move(results.back().text), kResultChars) +
                                      " (cut: ask for less, such as fields or one entity)";
            }
        } else {
            results.push_back({.role = ai::Role::Tool,
                               .text = call.name + " is not a tool here: the editor does that "
                                                   "itself (play, undo, open a scene)",
                               .tool_call_id = call.id,
                               .is_error = true});
        }
    }
    for (const ai::Message& done : results) {
        if (done.is_error) {
            prompt_note(PromptLine::Kind::Error, cut(done.text, kCommandChars * 2));
        }
    }
    std::ranges::move(results, std::back_inserter(p.messages));
    if (++p.rounds >= kMaxPromptRounds) {
        finish_prompt("stopped after " + std::to_string(kMaxPromptRounds) +
                      " rounds of commands; say what is left to carry on");
        return;
    }
    start_round();
}

void Editor::finish_prompt(std::string note) {
    Prompting& p = *prompting_;
    p.call.reset();
    p.running = false;
    p.waiting_for_view = false;
    if (!note.empty()) {
        prompt_note(PromptLine::Kind::Note, std::move(note));
    }
    // Everything the prompt changed is one undo step, unless the history moved meanwhile, when
    // the last steps may not be the prompt's.
    const std::uint64_t steps = session_->recorded_steps() - p.steps_before;
    if (steps > 0 && session_->history_changes() == p.history_before) {
        session_->merge_undo(static_cast<std::size_t>(steps), p.label);
    } else if (steps > 0) {
        prompt_note(PromptLine::Kind::Note,
                    "the history changed while the prompt ran: its edits stay separate steps");
    }
    if (history::Recorder* recorder = session_->options().history; recorder != nullptr) {
        recorder->release();
    }
    // A conversation cut off mid-call can't go on: the model's calls have no results. It ends
    // with the model's turn, so the next prompt follows the person's last one.
    if (!p.messages.empty() && !p.messages.back().tool_calls.empty()) {
        p.messages.pop_back();
    }
    if (!p.messages.empty() && p.messages.back().role != ai::Role::Assistant) {
        p.messages.push_back({.role = ai::Role::Assistant, .text = "(stopped before answering)"});
    }
    trim_conversation(p.messages);
}

void Editor::stop_prompt() {
    if (prompting()) {
        finish_prompt("stopped");
    }
}

void Editor::new_chat() {
    stop_prompt();
    if (prompting_) {
        prompting_->messages.clear();
    }
    prompt_log_.clear();
    ++prompt_serial_;
}

void Editor::sync_prompt() {
    auto& ecs = world_.ecs();
    const bool running = prompting();
    std::string streamed = running && prompting_->call ? prompting_->call->text() : std::string();
    if (prompt_shown_ == prompt_serial_ && streamed == prompt_streamed_) {
        ecs.get<world::Button>(world_.find("prompt_send")).disabled = running;
        ecs.get<world::Button>(world_.find("prompt_stop")).disabled = !running;
        return;
    }
    prompt_shown_ = prompt_serial_;
    prompt_streamed_ = std::move(streamed);
    std::vector<entt::entity> shown;
    const auto line = [&](std::size_t i, const std::string& text, PromptLine::Kind kind) {
        json::Value row;
        row["Label"]["text"] = text;
        row["Label"]["wrap"] = "word_smart";
        Vec4 color = kNoteColor;
        switch (kind) {
        case PromptLine::Kind::Person:
            color = {1.0F, 1.0F, 1.0F, 1.0F};
            break;
        case PromptLine::Kind::Reply:
            color = {0.6F, 0.85F, 0.65F, 1.0F};
            break;
        case PromptLine::Kind::Command:
            color = {0.55F, 0.75F, 1.0F, 1.0F};
            break;
        case PromptLine::Kind::Error:
            color = kErrorColor;
            break;
        case PromptLine::Kind::Note:
            break;
        }
        row["Widget"]["theme_colors"]["font_color"] = json::Array{color.x, color.y, color.z, 1.0};
        row["Widget"]["sizing_horizontal"] = "expand_fill";
        shown.push_back(make("prompt_line_" + std::to_string(i), row));
    };
    for (std::size_t i = 0; i < prompt_log_.size(); ++i) {
        const PromptLine& entry = prompt_log_[i];
        line(i, std::string(prefix_of(entry.kind)) + entry.text, entry.kind);
    }
    if (running) {
        line(prompt_log_.size(), prompt_streamed_.empty() ? "..." : prompt_streamed_ + " ...",
             PromptLine::Kind::Reply);
    }
    drop_from("prompt_line_", shown.size());
    set_children(world_.find("prompt_list"), shown);
    ecs.get<world::ScrollBox>(world_.find("prompt_scroll")).scroll_vertical = 1 << 30;
    ecs.get<world::Button>(world_.find("prompt_send")).disabled = running;
    ecs.get<world::Button>(world_.find("prompt_stop")).disabled = !running;
}

} // namespace slash::editor
