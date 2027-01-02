#pragma once

#include "slash/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace slash::ui {

enum class NavDirection : std::uint8_t { Up, Down, Left, Right, PageUp, PageDown, Home, End };

struct VirtualListSlot {
    std::size_t slot_index = 0;
    std::size_t item_index = 0;
    float y = 0.0F;
    float height = 0.0F;
    bool selected = false;
    bool focused = false;
    bool recycled = false;
};

class VirtualListView {
public:
    VirtualListView() = default;

    void set_item_count(std::size_t count);
    void set_uniform_item_height(float height);
    void set_item_height(std::size_t index, float height);
    void set_viewport_height(float height);
    void set_overscan(std::size_t count);
    void set_scroll_y(float y);
    void scroll_by(float delta);
    void scroll_into_view(std::size_t index);

    void select(std::optional<std::size_t> index);
    bool move_selection(NavDirection direction);

    [[nodiscard]] std::size_t item_count() const noexcept { return item_count_; }
    [[nodiscard]] float viewport_height() const noexcept { return viewport_height_; }
    [[nodiscard]] float scroll_y() const noexcept { return scroll_y_; }
    [[nodiscard]] float total_height() const noexcept;
    [[nodiscard]] float max_scroll() const noexcept;
    [[nodiscard]] std::optional<std::size_t> selected() const noexcept { return selected_; }
    [[nodiscard]] std::size_t pool_capacity() const noexcept { return next_slot_; }
    [[nodiscard]] float item_offset(std::size_t index) const noexcept;
    [[nodiscard]] float item_height(std::size_t index) const noexcept;

    [[nodiscard]] const std::vector<VirtualListSlot>& update();
    [[nodiscard]] const std::vector<VirtualListSlot>& visible_slots() const noexcept {
        return active_slots_;
    }

private:
    void fenwick_add(std::size_t idx, double delta);
    [[nodiscard]] double fenwick_sum(std::size_t count) const noexcept;
    [[nodiscard]] std::size_t fenwick_lower_bound(double target) const noexcept;
    void ensure_variable_heights();
    void clamp_scroll();

    std::size_t item_count_ = 0;
    float uniform_height_ = 32.0F;
    bool variable_heights_ = false;
    std::vector<float> heights_;
    std::vector<double> fenwick_;
    float viewport_height_ = 0.0F;
    std::size_t overscan_ = 2;
    float scroll_y_ = 0.0F;
    std::optional<std::size_t> selected_;
    std::size_t next_slot_ = 0;
    std::vector<std::size_t> free_slots_;
    std::vector<VirtualListSlot> active_slots_;
};

struct VirtualGridSlot {
    std::size_t slot_index = 0;
    std::size_t item_index = 0;
    std::size_t row = 0;
    std::size_t column = 0;
    Vec2 position;
    Vec2 size;
    bool selected = false;
    bool recycled = false;
};

class VirtualGridView {
public:
    VirtualGridView() = default;

    void set_item_count(std::size_t count);
    void set_cell_size(Vec2 size);
    void set_spacing(Vec2 spacing);
    void set_viewport_size(Vec2 size);
    void set_overscan_rows(std::size_t rows);
    void set_scroll_y(float y);
    void scroll_into_view(std::size_t index);

    void select(std::optional<std::size_t> index);
    bool move_selection(NavDirection direction);

    [[nodiscard]] std::size_t item_count() const noexcept { return item_count_; }
    [[nodiscard]] std::size_t columns() const noexcept;
    [[nodiscard]] std::size_t rows() const noexcept;
    [[nodiscard]] float total_height() const noexcept;
    [[nodiscard]] float max_scroll() const noexcept;
    [[nodiscard]] float scroll_y() const noexcept { return scroll_y_; }
    [[nodiscard]] std::optional<std::size_t> selected() const noexcept { return selected_; }
    [[nodiscard]] std::size_t pool_capacity() const noexcept { return next_slot_; }

    [[nodiscard]] const std::vector<VirtualGridSlot>& update();
    [[nodiscard]] const std::vector<VirtualGridSlot>& visible_slots() const noexcept {
        return active_slots_;
    }

private:
    void clamp_scroll();

    std::size_t item_count_ = 0;
    Vec2 cell_size_{96.0F, 96.0F};
    Vec2 spacing_{8.0F, 8.0F};
    Vec2 viewport_size_{0.0F, 0.0F};
    std::size_t overscan_rows_ = 1;
    float scroll_y_ = 0.0F;
    std::optional<std::size_t> selected_;
    std::size_t next_slot_ = 0;
    std::vector<std::size_t> free_slots_;
    std::vector<VirtualGridSlot> active_slots_;
};

using TreeNodeId = std::uint64_t;
inline constexpr TreeNodeId kInvalidTreeNode = 0;

struct VirtualTreeRow {
    std::size_t slot_index = 0;
    std::size_t flat_index = 0;
    TreeNodeId id = kInvalidTreeNode;
    std::string label;
    std::size_t depth = 0;
    bool has_children = false;
    bool expanded = false;
    bool selected = false;
    float y = 0.0F;
    float height = 0.0F;
    bool recycled = false;
};

class VirtualTreeView {
public:
    VirtualTreeView() = default;

    TreeNodeId add_node(TreeNodeId parent, std::string label, bool expanded = false);
    bool remove_node(TreeNodeId id);
    void clear();

    bool set_expanded(TreeNodeId id, bool expanded);
    bool toggle_expanded(TreeNodeId id);
    [[nodiscard]] bool is_expanded(TreeNodeId id) const noexcept;

    void set_row_height(float height);
    void set_viewport_height(float height);
    void set_overscan(std::size_t count);
    void set_scroll_y(float y);
    void select(TreeNodeId id);
    bool move_selection(NavDirection direction);

    [[nodiscard]] std::size_t visible_row_count() const;
    [[nodiscard]] TreeNodeId selected_id() const noexcept { return selected_id_; }
    [[nodiscard]] float scroll_y() const noexcept { return list_.scroll_y(); }
    [[nodiscard]] std::size_t pool_capacity() const noexcept { return list_.pool_capacity(); }

    [[nodiscard]] const std::vector<VirtualTreeRow>& update();
    [[nodiscard]] const std::vector<VirtualTreeRow>& visible_rows() const noexcept {
        return visible_rows_;
    }

private:
    struct Node {
        TreeNodeId id = kInvalidTreeNode;
        TreeNodeId parent = kInvalidTreeNode;
        std::string label;
        bool expanded = false;
        std::vector<TreeNodeId> children;
    };
    struct FlatEntry {
        TreeNodeId id = kInvalidTreeNode;
        std::size_t depth = 0;
    };

    void rebuild_flat() const;
    [[nodiscard]] std::optional<std::size_t> find_node_index(TreeNodeId id) const noexcept;
    void erase_subtree(TreeNodeId id);

    TreeNodeId next_id_ = 1;
    std::vector<Node> nodes_;
    std::unordered_map<TreeNodeId, std::size_t> id_to_index_;
    std::vector<TreeNodeId> roots_;
    mutable bool dirty_ = true;
    mutable std::vector<FlatEntry> flat_;
    VirtualListView list_;
    TreeNodeId selected_id_ = kInvalidTreeNode;
    std::vector<VirtualTreeRow> visible_rows_;
};

}
