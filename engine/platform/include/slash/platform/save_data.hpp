#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::platform {

inline constexpr std::int64_t kSaveFormat = 1;

struct SaveFile {
    std::string game_version;
    std::string saved;
    json::Value data;
};

struct SaveSlot {
    std::string name;
    std::string game_version;
    std::string saved;
    std::uint64_t bytes = 0;
};

struct SaveStore {
    std::string folder;
    std::string game_version;
};

void set_save_folder(std::string folder, std::string game_version);
[[nodiscard]] SaveStore save_store();
[[nodiscard]] std::string user_save_folder(std::string_view game_name);
[[nodiscard]] std::string project_save_folder(std::string_view project_folder);
[[nodiscard]] bool save_data_ready();

[[nodiscard]] bool valid_save_slot(std::string_view slot);

[[nodiscard]] Result<void> save_game(std::string_view slot, const json::Value& data);
[[nodiscard]] Result<SaveFile> load_game(std::string_view slot);
[[nodiscard]] bool has_save(std::string_view slot);
[[nodiscard]] Result<void> delete_save(std::string_view slot);
[[nodiscard]] std::vector<SaveSlot> save_slots();

[[nodiscard]] Result<void> save_game(const SaveStore& store, std::string_view slot,
                                     const json::Value& data);
[[nodiscard]] Result<SaveFile> load_game(const SaveStore& store, std::string_view slot);
[[nodiscard]] bool has_save(const SaveStore& store, std::string_view slot);
[[nodiscard]] Result<void> delete_save(const SaveStore& store, std::string_view slot);
[[nodiscard]] std::vector<SaveSlot> save_slots(const SaveStore& store);

}
