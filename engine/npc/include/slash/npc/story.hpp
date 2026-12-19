#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/npc/npc.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::npc {

inline constexpr std::string_view kQuestSuffix = ".quest.json";
inline constexpr std::string_view kDialogueSuffix = ".dialogue.json";
inline constexpr std::string_view kSelfPrefix = "self.";

struct NamedCondition {
    std::string fact;
    Compare compare = Compare::Equal;
    int value = 0;

    friend bool operator==(const NamedCondition&, const NamedCondition&) = default;
};
struct NamedEffect {
    std::string fact;
    bool add = false;
    int value = 0;

    friend bool operator==(const NamedEffect&, const NamedEffect&) = default;
};

struct Branch {
    std::vector<NamedCondition> when;
    std::string to;

    friend bool operator==(const Branch&, const Branch&) = default;
};


struct Objective {
    std::string id;
    std::string text;
    std::vector<NamedCondition> when;
    bool optional = false;

    friend bool operator==(const Objective&, const Objective&) = default;
};

struct Stage {
    std::string id;
    std::string journal;
    std::vector<Objective> objectives;
    std::vector<NamedCondition> fail_when;
    std::vector<NamedEffect> rewards;
    std::vector<Branch> next;
    enum class End : std::uint8_t { None, Success, Failure };
    End end = End::None;

    friend bool operator==(const Stage&, const Stage&) = default;
};

struct Quest {
    std::string title;
    std::string summary;
    std::vector<NamedCondition> start_when;
    std::vector<std::string> external;
    std::vector<Stage> stages;

    [[nodiscard]] const Stage* stage(std::string_view id) const;

    friend bool operator==(const Quest&, const Quest&) = default;
};

[[nodiscard]] json::Value quest_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_quest(const json::Value& doc);
[[nodiscard]] Result<Quest> parse_quest(const json::Value& doc);


struct DialogueChoice {
    std::string text;
    std::vector<NamedCondition> when;
    std::vector<NamedEffect> effects;
    std::string start_quest;
    std::vector<Branch> next;

    friend bool operator==(const DialogueChoice&, const DialogueChoice&) = default;
};

struct Line {
    std::string id;
    std::string speaker;
    std::string text;
    std::vector<NamedEffect> effects;
    std::string start_quest;
    std::vector<DialogueChoice> choices;
    std::vector<Branch> next;

    friend bool operator==(const Line&, const Line&) = default;
};

struct Dialogue {
    std::vector<Branch> start;
    std::vector<Line> lines;

    [[nodiscard]] const Line* line(std::string_view id) const;

    friend bool operator==(const Dialogue&, const Dialogue&) = default;
};

[[nodiscard]] json::Value dialogue_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_dialogue(const json::Value& doc);
[[nodiscard]] Result<Dialogue> parse_dialogue(const json::Value& doc);


[[nodiscard]] int story_fact(const world::World& world, entt::entity log, std::string_view fact);
void set_story_fact(world::World& world, entt::entity log, std::string_view fact, int value);
[[nodiscard]] entt::entity story_log(const world::World& world, entt::entity npc);

Result<void> start_quest(world::World& world, entt::entity log, std::string_view path);
void update_quests(world::World& world, entt::entity log);

struct QuestView {
    std::string quest;
    std::string title;
    std::string state;
    std::string stage;
    std::vector<std::string> journal;
    struct ObjectiveView {
        std::string id;
        std::string text;
        bool done = false;
        bool optional = false;
    };
    std::vector<ObjectiveView> objectives;
};
[[nodiscard]] Result<std::vector<QuestView>> quests_of(world::World& world, entt::entity log);

Result<void> start_dialogue(world::World& world, entt::entity listener, entt::entity speaker,
                            std::string_view path, std::string_view line = {});
Result<void> advance_dialogue(world::World& world, entt::entity listener,
                              std::optional<std::size_t> choice = std::nullopt);

struct LineView {
    bool talking = false;
    std::string dialogue;
    std::string line;
    std::string speaker;
    std::string entity;
    std::string text;
    std::vector<std::string> choices;
};
[[nodiscard]] Result<LineView> current_line(world::World& world, entt::entity listener);


struct StoryProblem {
    std::string file;
    std::string path;
    std::string message;
    bool error = true;
};
struct StoryFiles {
    std::map<std::string, json::Value, std::less<>> quests;
    std::map<std::string, json::Value, std::less<>> dialogues;
    std::map<std::string, json::Value, std::less<>> brains;
};
[[nodiscard]] std::vector<StoryProblem> check_story(const StoryFiles& files,
                                                    const world::FileReader& reader = {});

}
