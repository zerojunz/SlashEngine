#include "slash/exporter/commands.hpp"

#include "slash/command/session.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/text.hpp"
#include "slash/exporter/data.hpp"
#include "slash/exporter/export.hpp"
#include "slash/exporter/forms.hpp"
#include "slash/exporter/gameplay.hpp"
#include "slash/exporter/publish.hpp"
#include "slash/exporter/sdk.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/library/library.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

using command::Capability;
using command::Reply;

using json::property;

Reply export_run(command::Session& session, const json::Value& params) {
    ExportOptions options;
    options.project = session.options().project_root;
    options.target = params.find("preset")->as_string();
    if (const json::Value* debug = params.find("debug"); debug != nullptr) {
        options.debug = debug->as_bool();
    }
    if (const json::Value* test = params.find("test"); test != nullptr) {
        options.test = test->as_bool();
    }
    ExportResult result = export_game(options);
    if (result.ok) {
        return Reply::success(std::move(result.json));
    }
    if (const json::Value* error = result.json.find("error"); error != nullptr) {
        const std::string& step = error->find("step")->as_string();
        const int code = step == "options" || step == "validate" ? command::code::kInvalidArgument
                                                                 : command::code::kPlatformFailure;
        json::Value data = *error;
        std::string message = data.find("message")->as_string();
        data.as_object().erase("message");
        return Reply::failure(code, std::move(message), std::move(data));
    }
    return Reply::failure(command::code::kPlatformFailure,
                          "the exported game failed its headless test", std::move(result.json));
}

bool face_data_stand_in_env() {
    return platform::environment_variable("SLASH_FACE_DATA") == "stand_in";
}

Reply data_list(command::Session& session, const json::Value& /*params*/) {
    const std::filesystem::path dir = data_dir();
    json::Array list;
    for (const DataPackage& pkg : data_packages()) {
        json::Value entry;
        entry["name"] = pkg.download.name;
        entry["version"] = pkg.download.version;
        entry["license"] = pkg.license;
        entry["installed"] = installed_data(pkg, dir).has_value();
        entry["size"] = static_cast<double>(pkg.size);
        list.push_back(std::move(entry));
    }
    json::Value result;
    result["packages"] = std::move(list);
    result["dir"] = dir.string();
    result["stand_in"] = session.options().face_data == "stand_in" || face_data_stand_in_env();
    return Reply::success(std::move(result));
}

Reply data_install(command::Session& /*session*/, const json::Value& params) {
    const auto& all = data_packages();
    std::vector<std::string_view> valid_names{"face"};
    for (const DataPackage& pkg : all) {
        valid_names.push_back(pkg.download.name);
    }
    std::vector<const DataPackage*> selected;
    const auto add_unique = [&](const DataPackage* pkg) {
        if (std::ranges::find(selected, pkg) == selected.end()) {
            selected.push_back(pkg);
        }
    };
    if (const json::Value* requested = params.find("packages"); requested != nullptr) {
        const auto& items = requested->as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string& name = items[i].as_string();
            if (name == "face") {
                for (const DataPackage& pkg : all) {
                    add_unique(&pkg);
                }
                continue;
            }
            const auto it = std::ranges::find_if(
                all, [&](const DataPackage& pkg) { return pkg.download.name == name; });
            if (it == all.end()) {
                std::string message = "unknown data package \"" + name + "\"";
                std::optional<std::string_view> match;
                for (const std::string_view candidate : valid_names) {
                    if (candidate.starts_with(name)) {
                        match = candidate;
                        break;
                    }
                }
                if (!match) {
                    match = closest_match(name, valid_names);
                }
                if (match) {
                    message += "; did you mean \"" + std::string(*match) + "\"?";
                }
                Reply reply = Reply::failure(command::code::kInvalidArgument, std::move(message));
                reply.data["path"] = "/packages/" + std::to_string(i);
                return reply;
            }
            add_unique(&*it);
        }
    } else {
        for (const DataPackage& pkg : all) {
            add_unique(&pkg);
        }
    }
    const bool force = params.find("force") != nullptr && params.find("force")->as_bool();
    const std::filesystem::path dir = data_dir();
    json::Array installed;
    json::Array already;
    for (const DataPackage* pkg : selected) {
        if (!force && installed_data(*pkg, dir).has_value()) {
            already.emplace_back(pkg->download.name);
            continue;
        }
        if (force) {
            std::error_code ec;
            const std::string folder_name =
                pkg->download.folder.empty() ? pkg->download.name : pkg->download.folder;
            std::filesystem::remove_all(dir / folder_name, ec);
        }
        auto done = install_data(*pkg, dir);
        if (!done) {
            return Reply::failure(done.error());
        }
        json::Value item;
        item["name"] = pkg->download.name;
        item["path"] = done.value().string();
        installed.push_back(std::move(item));
    }
    json::Value result;
    result["installed"] = std::move(installed);
    result["already"] = std::move(already);
    bool both_present = true;
    for (const DataPackage& pkg : all) {
        if ((pkg.download.name == "ict-facekit-light" ||
             pkg.download.name == "momentum-human-rig") &&
            !installed_data(pkg, dir).has_value()) {
            both_present = false;
            break;
        }
    }
    if (both_present && all.size() >= 2) {
        const auto source = installed_face_base_source(dir);
        const auto base = source();
        if (!base) {
            return Reply::failure(base.error());
        }
        json::Value base_info = json::Object{};
        base_info["key"] = base.value()->key;
        base_info["vertices"] = static_cast<std::int64_t>(base.value()->vertex_count());
        base_info["modes"] = static_cast<std::int64_t>(base.value()->identity.size() +
                                                       base.value()->expressions.size());
        result["base"] = std::move(base_info);
    }
    return Reply::success(std::move(result));
}

Reply gameplay_build(command::Session& session, const json::Value& /*params*/) {
    const GameplayBuild built = build_gameplay(session.options().project_root);
    json::Value result = built.to_json();
    if (!built.ok) {
        const int code = built.step == "options" || !built.errors.empty()
                             ? command::code::kInvalidArgument
                             : command::code::kPlatformFailure;
        return Reply::failure(code, built.message, std::move(result));
    }
    if (const std::optional<gameplay::Load> load = session.poll_gameplay(); load) {
        if (!load->error.empty()) {
            result["error"] = load->error;
            return Reply::failure(command::code::kInvalidArgument,
                                  "the game's code built but did not load: " + load->error,
                                  std::move(result));
        }
        result["reload"] = load->to_json();
    }
    return Reply::success(std::move(result));
}

Reply build_check(command::Session& session, const json::Value& /*params*/) {
    const GameplayCheck checked = check_gameplay(session.options().project_root);
    json::Value result = checked.to_json();
    if (!checked.ran) {
        const int code = checked.step == "options" ? command::code::kInvalidArgument
                                                   : command::code::kPlatformFailure;
        return Reply::failure(code, checked.message, std::move(result));
    }
    return Reply::success(std::move(result));
}

std::vector<std::string> strings(const json::Value* value) {
    std::vector<std::string> out;
    if (value != nullptr) {
        for (const json::Value& item : value->as_array()) {
            out.push_back(item.as_string());
        }
    }
    return out;
}

Reply texture_forms(command::Session& session, const json::Value& params) {
    const std::vector<std::string> platforms = strings(params.find("platforms"));
    const std::vector<std::string> paths = strings(params.find("paths"));
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const std::string& path = paths[i];
        if (!is_project_path(path.ends_with('/') ? path.substr(0, path.size() - 1) : path)) {
            Reply reply = Reply::failure(command::code::kInvalidArgument,
                                         "expected a file or a folder ending in '/' inside the "
                                         "project, separated by '/', with no \".\" or \"..\" "
                                         "parts");
            reply.data["path"] = "/paths/" + std::to_string(i);
            return reply;
        }
    }
    std::string library_dir;
    if (session.options().write_files) {
        library_dir = session.options().library_dir.empty() ? library::default_dir()
                                                            : session.options().library_dir;
    }
    auto result =
        describe_texture_forms(session.options().project_root, platforms, paths, library_dir);
    if (!result) {
        return Reply::failure(result.error());
    }
    return Reply::success(std::move(result).value());
}

Reply publish_run(command::Session& session, const json::Value& params) {
    PublishOptions options;
    options.project = session.options().project_root;
    options.store = params.find("store")->as_string();
    options.targets = strings(params.find("presets"));
    if (const json::Value* upload = params.find("upload"); upload != nullptr) {
        options.upload = upload->as_bool();
    }
    if (const json::Value* build = params.find("build"); build != nullptr) {
        options.build = build->as_bool();
    }
    if (const json::Value* version = params.find("version"); version != nullptr) {
        options.version = version->as_string();
    }
    if (options.upload) {
        for (const Capability needed : {Capability::Build, Capability::Network}) {
            if (!session.allowed(needed)) {
                Reply reply = Reply::failure(
                    command::code::kPermissionDenied,
                    "uploading needs the \"" + std::string(command::to_string(needed)) +
                        "\" capability, which this session does not grant");
                reply.data["path"] = "/upload";
                reply.data["capability"] = command::to_string(needed);
                return reply;
            }
        }
    }
    PublishResult result = publish_game(options);
    if (result.ok) {
        return Reply::success(std::move(result.json));
    }
    json::Value data = std::move(result.json);
    json::Value error = std::move(data["error"]);
    data.as_object().erase("error");
    const std::string& step = error.find("step")->as_string();
    const int code = step == "options" || step == "setup" ? command::code::kInvalidArgument
                                                          : command::code::kPlatformFailure;
    std::string message = error.find("message")->as_string();
    for (auto& [key, value] : error.as_object()) {
        if (key != "message") {
            data[key] = std::move(value);
        }
    }
    return Reply::failure(code, std::move(message), std::move(data));
}

Reply needs_build(std::string_view what, std::string_view pointer) {
    Reply reply = Reply::failure(command::code::kPermissionDenied,
                                 std::string(what) + " needs the \"build\" capability, which "
                                                     "this session does not grant");
    reply.data["path"] = pointer;
    reply.data["capability"] = "build";
    return reply;
}

Reply sdk_check(command::Session& session, const json::Value& params) {
    std::string platform;
    if (const json::Value* value = params.find("platform"); value != nullptr) {
        platform = value->as_string();
    }
    const json::Value* fetch = params.find("fetch");
    const bool fetching = fetch != nullptr && fetch->as_bool();
    if (fetching && !session.allowed(Capability::Build)) {
        return needs_build("downloading SDKs", "/fetch");
    }
    json::Value result = check_sdks(session.options().project_root, platform, fetching);
    result["ok"] = result.find("problems")->as_array().empty();
    return Reply::success(std::move(result));
}

Reply sdk_add(command::Session& session, const json::Value& params) {
    AddSdkOptions options;
    options.project = session.options().project_root;
    options.source = params.find("source")->as_string();
    const bool remote =
        options.source.find("://") != std::string::npos || options.source.starts_with("git@");
    const bool builtin = std::ranges::find(kBuiltinSdks, options.source) != kBuiltinSdks.end();
    if (remote) {
        if (!session.allowed(Capability::Build)) {
            return needs_build("adding an SDK from a URL", "/source");
        }
    } else if (!builtin) {
        auto folder = session.resolve_path(options.source);
        if (!folder) {
            Reply reply = Reply::failure(folder.error());
            reply.data["path"] = "/source";
            return reply;
        }
        options.source = folder.value();
    }
    if (const json::Value* name = params.find("name"); name != nullptr) {
        options.name = name->as_string();
    }
    if (const json::Value* ref = params.find("ref"); ref != nullptr) {
        options.ref = ref->as_string();
    }
    if (const json::Value* sha256 = params.find("sha256"); sha256 != nullptr) {
        options.sha256 = sha256->as_string();
    }
    const json::Value* dry_run = params.find("dry_run");
    options.dry_run = (dry_run != nullptr && dry_run->as_bool()) || !session.options().write_files;
    auto added = add_sdk(options);
    if (!added) {
        Reply reply = Reply::failure(added.error());
        reply.data["path"] = "/source";
        return reply;
    }
    return Reply::success(std::move(added).value());
}

Reply sdk_lock(command::Session& session, const json::Value& params) {
    LockSdksOptions options;
    options.project = session.options().project_root;
    if (const json::Value* name = params.find("sdk"); name != nullptr) {
        options.name = name->as_string();
    }
    const json::Value* dry_run = params.find("dry_run");
    options.dry_run = (dry_run != nullptr && dry_run->as_bool()) || !session.options().write_files;
    auto locked = lock_sdks(options);
    if (!locked) {
        Reply reply = Reply::failure(locked.error());
        if (!options.name.empty()) {
            reply.data["path"] = "/sdk";
        }
        return reply;
    }
    return Reply::success(std::move(locked).value());
}

}

void register_export_commands(command::Registry& registry) {
    json::Value params;
    params["type"] = "object";
    params["additionalProperties"] = false;
    params["required"] = json::Array{"preset"};
    params["properties"]["preset"] =
        property("string", "Preset from export_presets.json, or macos, windows, linux, web, "
                           "android or ios for that platform's defaults.");
    params["properties"]["debug"] = property("boolean", "Debug build instead of Release.");
    params["properties"]["test"] =
        property("boolean", "Run the exported game headless afterwards, where this machine can.");

    registry.add({
        .name = "export.run",
        .description = "Builds the project for a platform into its output folder, signs it as the "
                       "preset says, and returns the output path. Takes minutes the first time.",
        .capabilities = {Capability::Filesystem, Capability::Build},
        .effect = command::Effect::Read,
        .params = std::move(params),
        .handler = export_run,
    });

    json::Value no_params;
    no_params["type"] = "object";
    no_params["additionalProperties"] = false;
    no_params["properties"] = json::Object{};
    registry.add({
        .name = "gameplay.build",
        .description = "Compiles the project's gameplay C++ (project.json gameplay.sources) and "
                       "swaps it into the world, keeping entities and the fields still in the "
                       "code. Returns compiler errors with file and line.",
        .capabilities = {Capability::Filesystem, Capability::Build},
        .effect = command::Effect::Read,
        .params = no_params,
        .handler = gameplay_build,
    });
    registry.add({
        .name = "build.check",
        .description = "Compiles the gameplay C++ files changed since the last check or build, "
                       "without linking or loading. Returns the files checked and each error "
                       "and warning: file, line, column, message, notes and the compiler's fix.",
        .capabilities = {Capability::Filesystem, Capability::Build},
        .effect = command::Effect::Read,
        .params = std::move(no_params),
        .handler = build_check,
    });

    json::Value forms_params;
    forms_params["type"] = "object";
    forms_params["additionalProperties"] = false;
    forms_params["properties"]["platforms"]["type"] = "array";
    forms_params["properties"]["platforms"]["items"]["enum"] =
        json::Array{"macos", "windows", "linux", "web", "android", "ios"};
    forms_params["properties"]["platforms"]["description"] = "Platforms to ship for; default all.";
    forms_params["properties"]["paths"]["type"] = "array";
    forms_params["properties"]["paths"]["items"]["type"] = "string";
    forms_params["properties"]["paths"]["description"] =
        "Textures, or folders ending in '/', to report; default every texture.";
    registry.add({
        .name = "texture.forms",
        .description = "Makes the forms exports ship each texture as (project.json "
                       "rendering.textures): BC7 or ASTC 4x4 blocks, or RGBA8, cached in the "
                       "asset library. Returns each texture's forms with file and GPU bytes and "
                       "PSNR, and each platform's totals.",
        .capabilities = {Capability::Read, Capability::Filesystem},
        .effect = command::Effect::Read,
        .params = std::move(forms_params),
        .handler = texture_forms,
    });

    json::Value check_params;
    check_params["type"] = "object";
    check_params["additionalProperties"] = false;
    check_params["properties"]["platform"] = property(
        "string", "Check only this platform's builds: macos, windows, linux, web, android or ios.");
    check_params["properties"]["platform"]["enum"] =
        json::Array{"macos", "windows", "linux", "web", "android", "ios"};
    check_params["properties"]["fetch"] =
        property("boolean", "Download the packages' files not fetched yet, so they are checked "
                            "too (needs the build capability).");
    registry.add({
        .name = "sdk.check",
        .description = "Checks the project's SDK packages (project.json sdks): each sdk.json, "
                       "the presets' sdks, keys in the environment and that every file a "
                       "platform links exists. Returns the packages and every problem.",
        .capabilities = {Capability::Read, Capability::Filesystem},
        .effect = command::Effect::Read,
        .params = std::move(check_params),
        .handler = sdk_check,
    });

    json::Value add_params;
    add_params["type"] = "object";
    add_params["additionalProperties"] = false;
    add_params["required"] = json::Array{"source"};
    add_params["properties"]["source"] =
        property("string", "A package folder in the project (added where it is), a built-in "
                           "store's package (storekit, play-billing, steamworks, eos, galaxy), a "
                           "git "
                           "repository URL, or the https:// URL of a .zip or .tar archive "
                           "(copied into sdks/; URLs need the build capability).");
    add_params["properties"]["name"] =
        property("string", "Folder under sdks/ for a copied package; default its name.");
    add_params["properties"]["ref"] = property("string", "Git branch or tag to clone.");
    add_params["properties"]["sha256"] =
        property("string", "The archive's expected SHA-256; a mismatch adds nothing.");
    add_params["properties"]["dry_run"] =
        property("boolean", "Check the package and return what would be added; change nothing.");
    registry.add({
        .name = "sdk.add",
        .description = "Adds a closed vendor SDK package (a folder with sdk.json) to "
                       "project.json's sdks, so exports link it. Returns its name, platforms "
                       "and the keys to set in the environment.",
        .capabilities = {Capability::Read, Capability::Filesystem},
        .effect = command::Effect::Read,
        .params = std::move(add_params),
        .handler = sdk_add,
    });

    json::Value lock_params;
    lock_params["type"] = "object";
    lock_params["additionalProperties"] = false;
    lock_params["properties"]["sdk"] =
        property("string", "Lock only this package; default every package with Maven "
                           "dependencies.");
    lock_params["properties"]["dry_run"] =
        property("boolean", "Resolve and return what would be written; change nothing.");
    registry.add({
        .name = "sdk.lock",
        .description = "Resolves SDK packages' Maven dependencies (android maven in sdk.json) and "
                       "pins every file by SHA-256 in each package's sdk.lock.json, which "
                       "Android exports need. Downloads POMs and files.",
        .capabilities = {Capability::Read, Capability::Filesystem, Capability::Build},
        .effect = command::Effect::Read,
        .params = std::move(lock_params),
        .handler = sdk_lock,
    });

    json::Value publish_params;
    publish_params["type"] = "object";
    publish_params["additionalProperties"] = false;
    publish_params["required"] = json::Array{"store"};
    publish_params["properties"]["store"] =
        property("string", "The store: itch (itch.io), steam, epic (the Epic Games Store) or gog.");
    json::Array stores;
    for (const std::string_view store : kStores) {
        stores.emplace_back(store);
    }
    publish_params["properties"]["store"]["enum"] = std::move(stores);
    publish_params["properties"]["presets"] =
        property("array", "Presets, or platforms for their defaults, to publish; default the "
                          "store's channels, depots, artifacts or presets in export_presets.json.");
    publish_params["properties"]["presets"]["items"]["type"] = "string";
    publish_params["properties"]["upload"] =
        property("boolean", "Export and upload the builds (needs the build and network "
                            "capabilities). Players can see an upload, so ask the user first. "
                            "Default false: return the plan only.");
    publish_params["properties"]["build"] =
        property("boolean", "Export each preset before uploading it. false uploads what an "
                            "earlier export left. Default true.");
    publish_params["properties"]["version"] =
        property("string", "The version the store shows; default project.json's.");
    registry.add({
        .name = "publish.run",
        .description = "Publishes exports to a store (itch.io through butler, Steam through "
                       "steamcmd, the Epic Games Store through BuildPatchTool, GOG through its "
                       "Pipeline Builder): returns the plan, "
                       "each build's preset, channel, depot or artifact and output with the "
                       "upload command, and with upload exports and uploads them. Credentials "
                       "come from the environment.",
        .capabilities = {Capability::Read, Capability::Filesystem},
        .effect = command::Effect::Read,
        .params = std::move(publish_params),
        .handler = publish_run,
    });

    json::Value data_list_params;
    data_list_params["type"] = "object";
    data_list_params["additionalProperties"] = false;
    registry.add({
        .name = "data.list",
        .description = "Lists the pinned optional data packages (such as scan-based face models), "
                       "whether each is installed in SLASH_DATA_DIR (default ~/.slash/data), and "
                       "whether SLASH_FACE_DATA=stand_in is active.",
        .capabilities = {Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(data_list_params),
        .handler = data_list,
    });

    json::Value data_install_params;
    data_install_params["type"] = "object";
    data_install_params["additionalProperties"] = false;
    data_install_params["properties"]["packages"] =
        property("array", "Data package names to install, or \"face\" for both face packages; "
                          "omitting this installs every pinned package.");
    data_install_params["properties"]["packages"]["items"] =
        property("string", "A pinned package name (such as ict-facekit-light or "
                           "momentum-human-rig) or \"face\".");
    data_install_params["properties"]["force"] =
        property("boolean", "Re-download and re-install packages that are already present. "
                            "Default false.");
    registry.add({
        .name = "data.install",
        .description = "Downloads, verifies (archive and license SHA-256), and installs pinned "
                       "optional data packages into SLASH_DATA_DIR (default ~/.slash/data).",
        .capabilities = {Capability::Read, Capability::Network, Capability::Build},
        .effect = command::Effect::Read,
        .params = std::move(data_install_params),
        .handler = data_install,
    });
}

}
