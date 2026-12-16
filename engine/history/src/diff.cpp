#include "slash/history/diff.hpp"

#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace slash::history {
namespace {

using Fields = json::Object;

const json::Value* member(const json::Object& object, std::string_view key) {
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

void record(Fields& fields, std::string_view pointer, const json::Value* before,
            const json::Value* after) {
    json::Object entry;
    if (before != nullptr) {
        entry["before"] = *before;
    }
    if (after != nullptr) {
        entry["after"] = *after;
    }
    fields[std::string(pointer)] = json::Value(std::move(entry));
}

// Diffs two objects key by key, recursing when both sides hold an object. A key missing on one
// side is absent from that side's value (the default), so only the other side is recorded.
void diff_objects(const json::Object& before, const json::Object& after, const std::string& prefix,
                  Fields& fields) {
    std::set<std::string, std::less<>> keys;
    for (const auto& [key, value] : before) {
        keys.insert(key);
    }
    for (const auto& [key, value] : after) {
        keys.insert(key);
    }
    for (const std::string& key : keys) {
        const json::Value* before_value = member(before, key);
        const json::Value* after_value = member(after, key);
        const std::string pointer = prefix + "/" + json::pointer_escape(key);
        if (before_value == nullptr) {
            record(fields, pointer, nullptr, after_value);
        } else if (after_value == nullptr) {
            record(fields, pointer, before_value, nullptr);
        } else if (before_value->is_object() && after_value->is_object()) {
            diff_objects(before_value->as_object(), after_value->as_object(), pointer, fields);
        } else if (!(*before_value == *after_value)) {
            record(fields, pointer, before_value, after_value);
        }
    }
}

void diff_component(const json::Value& before, const json::Value& after, Fields& fields) {
    if (before.is_object() && after.is_object()) {
        diff_objects(before.as_object(), after.as_object(), "", fields);
    } else if (!(before == after)) {
        record(fields, "", &before, &after);
    }
}

const json::Object& object_or_empty(const json::Value* value) {
    static const json::Object kEmpty;
    return value != nullptr && value->is_object() ? value->as_object() : kEmpty;
}

void diff_entity(const json::Value& before_entity, const json::Value& after_entity,
                 json::Object& components) {
    const json::Object& before_components = object_or_empty(before_entity.find("components"));
    const json::Object& after_components = object_or_empty(after_entity.find("components"));

    std::set<std::string, std::less<>> names;
    for (const auto& [name, value] : before_components) {
        names.insert(name);
    }
    for (const auto& [name, value] : after_components) {
        names.insert(name);
    }
    for (const std::string& name : names) {
        const json::Value* before_component = member(before_components, name);
        const json::Value* after_component = member(after_components, name);
        Fields fields;
        if (before_component == nullptr) {
            record(fields, "", nullptr, after_component);
        } else if (after_component == nullptr) {
            record(fields, "", before_component, nullptr);
        } else {
            diff_component(*before_component, *after_component, fields);
        }
        if (!fields.empty()) {
            json::Value& slot = components[name]; // inserts null if missing
            if (!slot.is_object()) {
                slot = json::Object{};
            }
            for (auto& [pointer, value] : fields) {
                slot.as_object()[std::move(pointer)] = std::move(value);
            }
        }
    }

    // The entity's keys other than "components" (such as "extends") diff under "$entity".
    json::Object before_other;
    json::Object after_other;
    for (const auto& [key, value] : before_entity.as_object()) {
        if (key != "components") {
            before_other.emplace(key, value);
        }
    }
    for (const auto& [key, value] : after_entity.as_object()) {
        if (key != "components") {
            after_other.emplace(key, value);
        }
    }
    Fields other_fields;
    diff_objects(before_other, after_other, "", other_fields);
    if (!other_fields.empty()) {
        json::Value& slot = components["$entity"];
        if (!slot.is_object()) {
            slot = json::Object{};
        }
        for (auto& [pointer, value] : other_fields) {
            slot.as_object()[std::move(pointer)] = std::move(value);
        }
    }
}

const json::Object& entities_of(const json::Value& scene) {
    return object_or_empty(scene.find("entities"));
}

const json::Value* entity_of(const json::Value& scene, const std::string& id) {
    const json::Object& entities = entities_of(scene);
    const json::Value* entity = member(entities, id);
    return entity != nullptr && entity->is_object() ? entity : nullptr;
}

} // namespace

bool WorldChange::empty() const {
    return changed.size() == 0 && added.size() == 0 && removed.size() == 0;
}

json::Value WorldChange::to_json() const {
    json::Object out;
    if (!scene.empty()) {
        out["scene"] = scene;
    }
    if (changed.size() != 0) {
        out["changed"] = changed;
    }
    if (added.size() != 0) {
        out["added"] = added;
    }
    if (removed.size() != 0) {
        out["removed"] = removed;
    }
    return json::Value(std::move(out));
}

WorldChange diff_worlds(const json::Value& before, const json::Value& after,
                        const json::Value& touched) {
    WorldChange change;
    std::set<std::string, std::less<>> added_ids;
    std::set<std::string, std::less<>> removed_ids;
    std::set<std::string, std::less<>> changed_ids;

    if (touched.is_object()) {
        if (const json::Value* added = touched.find("added");
            added != nullptr && added->is_array()) {
            for (const json::Value& id : added->as_array()) {
                if (id.is_string()) {
                    added_ids.insert(id.as_string());
                }
            }
        }
        if (const json::Value* removed = touched.find("removed");
            removed != nullptr && removed->is_array()) {
            for (const json::Value& id : removed->as_array()) {
                if (id.is_string()) {
                    removed_ids.insert(id.as_string());
                }
            }
        }
        if (const json::Value* touched_changed = touched.find("changed");
            touched_changed != nullptr && touched_changed->is_object()) {
            for (const auto& [id, value] : touched_changed->as_object()) {
                changed_ids.insert(id);
            }
        }
    } else {
        // Null compares every entity in either scene.
        for (const auto& [id, value] : entities_of(before)) {
            changed_ids.insert(id);
        }
        for (const auto& [id, value] : entities_of(after)) {
            changed_ids.insert(id);
        }
    }

    json::Object added;
    for (const std::string& id : added_ids) {
        if (const json::Value* entity = entity_of(after, id); entity != nullptr) {
            added[id] = *entity;
        }
    }
    json::Object removed;
    for (const std::string& id : removed_ids) {
        if (const json::Value* entity = entity_of(before, id); entity != nullptr) {
            removed[id] = *entity;
        }
    }

    json::Object changed;
    for (const std::string& id : changed_ids) {
        if (added_ids.contains(id) || removed_ids.contains(id)) {
            continue;
        }
        const json::Value* before_entity = entity_of(before, id);
        const json::Value* after_entity = entity_of(after, id);
        if (before_entity == nullptr && after_entity != nullptr) {
            added[id] = *after_entity;
        } else if (before_entity != nullptr && after_entity == nullptr) {
            removed[id] = *before_entity;
        } else if (before_entity != nullptr && after_entity != nullptr) {
            json::Object components;
            diff_entity(*before_entity, *after_entity, components);
            if (!components.empty()) {
                changed[id] = json::Value(std::move(components));
            }
        }
    }

    change.changed = json::Value(std::move(changed));
    change.added = json::Value(std::move(added));
    change.removed = json::Value(std::move(removed));
    return change;
}

} // namespace slash::history
