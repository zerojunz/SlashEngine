#pragma once

#include "slash/command/generators.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/library/generator.hpp"
#include "slash/library/library.hpp"
#include "slash/library/team.hpp"
#include "slash/scene3d/model.hpp"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::library::detail {

class Libraries {
public:
    Libraries(command::Session& session, Library local);

    [[nodiscard]] const Library& local() const noexcept { return local_; }

    Team* team();

    void fail(const Error& error);

    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    [[nodiscard]] command::Reply noted(command::Reply reply) const;

private:
    command::Session* session_;
    Library local_;
    std::unique_ptr<Team> team_;
    bool opened_ = false;
    std::string error_;
};

struct Asked {
    GenerateRequest request;
    json::Value keyed;
    std::string description;
    std::vector<std::string> tags;
    std::string path;
};

struct NewPart {
    Record record;
    std::string data;
    std::string path;
    bool stored = false;
};

struct PartWork {
    const Record* recipe = nullptr;
    std::vector<NewPart> added;
    std::map<std::string, std::string> refs;
    std::vector<std::string> loading;
};

[[nodiscard]] Result<void> check_writes(const command::Session& session);
[[nodiscard]] Result<Libraries> open_libraries(command::Session& session);
[[nodiscard]] Result<Record> find_asset(const command::Session& session, Libraries& libs,
                                        std::string_view id);
[[nodiscard]] Result<std::string> read_asset(Libraries& libs, const Record& record);
void share(Libraries& libs, const Record& record, std::string_view data, std::string_view request);
[[nodiscard]] std::string trimmed(std::string description);
[[nodiscard]] std::string stem_of(std::string_view path);
[[nodiscard]] scene3d::ModelReader parts_reader(command::Session& session, Libraries& libs,
                                                const std::vector<NewPart>& added);
[[nodiscard]] Result<std::string> library_form(command::Session& session, Libraries& libs,
                                               std::string data, const std::string& path,
                                               PartWork& work);
[[nodiscard]] command::Reply run_generator(command::Session& session, const json::Value& params,
                                           Asked asked, const Record* parent);
[[nodiscard]] command::Reply generate_model(command::Session& session, const json::Value& params,
                                            Asked asked);

[[nodiscard]] command::Generators make_generators();

}
