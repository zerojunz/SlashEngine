#include "slash/ui/virtual_views.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace slash::ui {
namespace {

constexpr float kMinItemExtent = 1.0F;

float sanitize_extent(float value, float fallback) noexcept {
    if (!std::isfinite(value) || value < kMinItemExtent) {
        return fallback;
    }
    return value;
}

float sanitize_non_negative(float value) noexcept {
    if (!std::isfinite(value) || value < 0.0F) {
        return 0.0F;
    }
    return value;
}

}

void VirtualListView::set_item_count(std::size_t count) {
    item_count_ = count;
    if (variable_heights_) {
        heights_.resize(count, uniform_height_);
        fenwick_.assign(count + 1U, 0.0);
        for (std::size_t i = 0; i < count; ++i) {
            fenwick_add(i, static_cast<double>(heights_[i]));
        }
    }
    if (selected_ && *selected_ >= item_count_) {
        selected_.reset();
    }
    clamp_scroll();
}

void VirtualListView::set_uniform_item_height(float height) {
    uniform_height_ = sanitize_extent(height, 32.0F);
    variable_heights_ = false;
    heights_.clear();
    fenwick_.clear();
    clamp_scroll();
}

void VirtualListView::ensure_variable_heights() {
    if (variable_heights_) {
        return;
    }
    variable_heights_ = true;
    heights_.assign(item_count_, uniform_height_);
    fenwick_.assign(item_count_ + 1U, 0.0);
    for (std::size_t i = 0; i < item_count_; ++i) {
        fenwick_add(i, static_cast<double>(heights_[i]));
    }
}

void VirtualListView::fenwick_add(std::size_t idx, double delta) {
    for (std::size_t i = idx + 1U; i < fenwick_.size(); i += i & (~i + 1U)) {
        fenwick_[i] += delta;
    }
}

double VirtualListView::fenwick_sum(std::size_t count) const noexcept {
    double sum = 0.0;
    for (std::size_t i = std::min(count, item_count_); i > 0U; i -= i & (~i + 1U)) {
        sum += fenwick_[i];
    }
    return sum;
}

std::size_t VirtualListView::fenwick_lower_bound(double target) const noexcept {
    if (target <= 0.0 || item_count_ == 0U) {
        return 0U;
    }
    std::size_t pos = 0U;
    double acc = 0.0;
    std::size_t bit = 1U;
    while ((bit << 1U) <= item_count_) {
        bit <<= 1U;
    }
    while (bit > 0U) {
        const std::size_t next = pos + bit;
        if (next <= item_count_ && acc + fenwick_[next] <= target) {
            acc += fenwick_[next];
            pos = next;
        }
        bit >>= 1U;
    }
    return std::min(pos, item_count_);
}

void VirtualListView::set_item_height(std::size_t index, float height) {
    if (index >= item_count_) {
        return;
    }
    ensure_variable_heights();
    const float clamped = sanitize_extent(height, uniform_height_);
    const double delta = static_cast<double>(clamped) - static_cast<double>(heights_[index]);
    heights_[index] = clamped;
    fenwick_add(index, delta);
    clamp_scroll();
}

void VirtualListView::set_viewport_height(float height) {
    viewport_height_ = sanitize_non_negative(height);
    clamp_scroll();
}

void VirtualListView::set_overscan(std::size_t count) {
    overscan_ = count;
}

void VirtualListView::set_scroll_y(float y) {
    scroll_y_ = sanitize_non_negative(y);
    clamp_scroll();
}

void VirtualListView::scroll_by(float delta) {
    if (!std::isfinite(delta)) {
        return;
    }
    set_scroll_y(scroll_y_ + delta);
}

void VirtualListView::scroll_into_view(std::size_t index) {
    if (index >= item_count_ || viewport_height_ <= 0.0F) {
        return;
    }
    const float top = item_offset(index);
    const float bottom = top + item_height(index);
    if (top < scroll_y_) {
        set_scroll_y(top);
    } else if (bottom > scroll_y_ + viewport_height_) {
        set_scroll_y(bottom - viewport_height_);
    }
}

void VirtualListView::select(std::optional<std::size_t> index) {
    if (index && *index >= item_count_) {
        selected_.reset();
        return;
    }
    selected_ = index;
}

bool VirtualListView::move_selection(NavDirection direction) {
    if (item_count_ == 0U) {
        return false;
    }
    const std::size_t page_rows =
        std::max<std::size_t>(1U, static_cast<std::size_t>(viewport_height_ / uniform_height_));
    const std::size_t cur = selected_.value_or(0U);
    std::size_t next{};
    switch (direction) {
    case NavDirection::Up:
        if (selected_ && cur > 0U) {
            next = cur - 1U;
        } else {
            next = 0U;
        }
        break;
    case NavDirection::Down:
        next = selected_ ? std::min(cur + 1U, item_count_ - 1U) : 0U;
        break;
    case NavDirection::PageUp:
        next = cur > page_rows ? cur - page_rows : 0U;
        break;
    case NavDirection::PageDown:
        next = std::min(cur + page_rows, item_count_ - 1U);
        break;
    case NavDirection::Home:
        next = 0U;
        break;
    case NavDirection::End:
        next = item_count_ - 1U;
        break;
    case NavDirection::Left:
    case NavDirection::Right:
        return false;
    }
    const bool changed = !selected_ || *selected_ != next;
    selected_ = next;
    scroll_into_view(next);
    return changed;
}

float VirtualListView::total_height() const noexcept {
    if (item_count_ == 0U) {
        return 0.0F;
    }
    if (variable_heights_) {
        return static_cast<float>(fenwick_sum(item_count_));
    }
    return static_cast<float>(static_cast<double>(item_count_) *
                              static_cast<double>(uniform_height_));
}

float VirtualListView::max_scroll() const noexcept {
    return std::max(0.0F, total_height() - viewport_height_);
}

float VirtualListView::item_offset(std::size_t index) const noexcept {
    const std::size_t clamped = std::min(index, item_count_);
    if (variable_heights_) {
        return static_cast<float>(fenwick_sum(clamped));
    }
    return static_cast<float>(static_cast<double>(clamped) * static_cast<double>(uniform_height_));
}

float VirtualListView::item_height(std::size_t index) const noexcept {
    if (index >= item_count_) {
        return 0.0F;
    }
    return variable_heights_ ? heights_[index] : uniform_height_;
}

void VirtualListView::clamp_scroll() {
    scroll_y_ = std::clamp(scroll_y_, 0.0F, max_scroll());
}

const std::vector<VirtualListSlot>& VirtualListView::update() {
    if (item_count_ == 0U || viewport_height_ <= 0.0F) {
        for (const VirtualListSlot& slot : active_slots_) {
            free_slots_.push_back(slot.slot_index);
        }
        active_slots_.clear();
        return active_slots_;
    }

    std::size_t first = 0U;
    std::size_t last_exclusive = 0U;
    const auto view_top = static_cast<double>(scroll_y_);
    const double view_bottom = view_top + static_cast<double>(viewport_height_);
    if (variable_heights_) {
        first = fenwick_lower_bound(view_top);
        last_exclusive = fenwick_lower_bound(view_bottom);
        if (last_exclusive < item_count_) {
            ++last_exclusive;
        }
    } else {
        const auto item_h = static_cast<double>(uniform_height_);
        first = static_cast<std::size_t>(std::floor(view_top / item_h));
        last_exclusive = static_cast<std::size_t>(std::ceil(view_bottom / item_h));
    }
    first = std::min(first, item_count_);
    first = first > overscan_ ? first - overscan_ : 0U;
    last_exclusive = std::min(item_count_, last_exclusive + overscan_);
    if (first >= last_exclusive) {
        for (const VirtualListSlot& slot : active_slots_) {
            free_slots_.push_back(slot.slot_index);
        }
        active_slots_.clear();
        return active_slots_;
    }

    std::unordered_map<std::size_t, std::size_t> retained;
    retained.reserve(active_slots_.size());
    for (const VirtualListSlot& slot : active_slots_) {
        if (slot.item_index >= first && slot.item_index < last_exclusive) {
            retained.emplace(slot.item_index, slot.slot_index);
        } else {
            free_slots_.push_back(slot.slot_index);
        }
    }

    std::vector<VirtualListSlot> next_slots;
    next_slots.reserve(last_exclusive - first);
    auto y_cursor = static_cast<double>(item_offset(first));
    for (std::size_t idx = first; idx < last_exclusive; ++idx) {
        const float h = item_height(idx);
        VirtualListSlot slot;
        slot.item_index = idx;
        slot.y = static_cast<float>(y_cursor);
        slot.height = h;
        slot.selected = selected_.has_value() && *selected_ == idx;
        slot.focused = slot.selected;
        if (const auto it = retained.find(idx); it != retained.end()) {
            slot.slot_index = it->second;
            slot.recycled = false;
        } else if (!free_slots_.empty()) {
            slot.slot_index = free_slots_.back();
            free_slots_.pop_back();
            slot.recycled = true;
        } else {
            slot.slot_index = next_slot_++;
            slot.recycled = false;
        }
        next_slots.push_back(slot);
        y_cursor += static_cast<double>(h);
    }

    active_slots_ = std::move(next_slots);
    return active_slots_;
}

void VirtualGridView::set_item_count(std::size_t count) {
    item_count_ = count;
    if (selected_ && *selected_ >= item_count_) {
        selected_.reset();
    }
    clamp_scroll();
}

void VirtualGridView::set_cell_size(Vec2 size) {
    cell_size_ = {sanitize_extent(size.x, 96.0F), sanitize_extent(size.y, 96.0F)};
    clamp_scroll();
}

void VirtualGridView::set_spacing(Vec2 spacing) {
    spacing_ = {sanitize_non_negative(spacing.x), sanitize_non_negative(spacing.y)};
    clamp_scroll();
}

void VirtualGridView::set_viewport_size(Vec2 size) {
    viewport_size_ = {sanitize_non_negative(size.x), sanitize_non_negative(size.y)};
    clamp_scroll();
}

void VirtualGridView::set_overscan_rows(std::size_t rows) {
    overscan_rows_ = rows;
}

void VirtualGridView::set_scroll_y(float y) {
    scroll_y_ = sanitize_non_negative(y);
    clamp_scroll();
}

std::size_t VirtualGridView::columns() const noexcept {
    if (viewport_size_.x <= cell_size_.x) {
        return 1U;
    }
    const double pitch = static_cast<double>(cell_size_.x) + static_cast<double>(spacing_.x);
    const double fit =
        std::floor((static_cast<double>(viewport_size_.x) + static_cast<double>(spacing_.x)) /
                   std::max(1.0, pitch));
    return std::max<std::size_t>(1U, static_cast<std::size_t>(fit));
}

std::size_t VirtualGridView::rows() const noexcept {
    if (item_count_ == 0U) {
        return 0U;
    }
    const std::size_t cols = columns();
    return (item_count_ + cols - 1U) / cols;
}

float VirtualGridView::total_height() const noexcept {
    const std::size_t r = rows();
    if (r == 0U) {
        return 0.0F;
    }
    return static_cast<float>((static_cast<double>(r) * static_cast<double>(cell_size_.y)) +
                              (static_cast<double>(r - 1U) * static_cast<double>(spacing_.y)));
}

float VirtualGridView::max_scroll() const noexcept {
    return std::max(0.0F, total_height() - viewport_size_.y);
}

void VirtualGridView::clamp_scroll() {
    scroll_y_ = std::clamp(scroll_y_, 0.0F, max_scroll());
}

void VirtualGridView::scroll_into_view(std::size_t index) {
    if (index >= item_count_ || viewport_size_.y <= 0.0F) {
        return;
    }
    const std::size_t row = index / columns();
    const float row_stride = cell_size_.y + spacing_.y;
    const float top = static_cast<float>(row) * row_stride;
    const float bottom = top + cell_size_.y;
    if (top < scroll_y_) {
        set_scroll_y(top);
    } else if (bottom > scroll_y_ + viewport_size_.y) {
        set_scroll_y(bottom - viewport_size_.y);
    }
}

void VirtualGridView::select(std::optional<std::size_t> index) {
    if (index && *index >= item_count_) {
        selected_.reset();
        return;
    }
    selected_ = index;
}

bool VirtualGridView::move_selection(NavDirection direction) {
    if (item_count_ == 0U) {
        return false;
    }
    const std::size_t cols = columns();
    const std::size_t cur = selected_.value_or(0U);
    std::size_t next{};
    switch (direction) {
    case NavDirection::Left:
        next = cur > 0U ? cur - 1U : 0U;
        break;
    case NavDirection::Right:
        next = std::min(cur + 1U, item_count_ - 1U);
        break;
    case NavDirection::Up:
        next = cur >= cols ? cur - cols : cur;
        break;
    case NavDirection::Down:
        next = std::min(cur + cols, item_count_ - 1U);
        break;
    case NavDirection::PageUp: {
        const std::size_t step =
            cols * std::max<std::size_t>(1U, static_cast<std::size_t>(viewport_size_.y /
                                                                      (cell_size_.y + spacing_.y)));
        next = cur > step ? cur - step : 0U;
        break;
    }
    case NavDirection::PageDown: {
        const std::size_t step =
            cols * std::max<std::size_t>(1U, static_cast<std::size_t>(viewport_size_.y /
                                                                      (cell_size_.y + spacing_.y)));
        next = std::min(cur + step, item_count_ - 1U);
        break;
    }
    case NavDirection::Home:
        next = 0U;
        break;
    case NavDirection::End:
        next = item_count_ - 1U;
        break;
    }
    const bool changed = !selected_ || *selected_ != next;
    selected_ = next;
    scroll_into_view(next);
    return changed;
}

const std::vector<VirtualGridSlot>& VirtualGridView::update() {
    const std::size_t total_rows = rows();
    if (total_rows == 0U || viewport_size_.y <= 0.0F) {
        for (const VirtualGridSlot& slot : active_slots_) {
            free_slots_.push_back(slot.slot_index);
        }
        active_slots_.clear();
        return active_slots_;
    }

    const std::size_t cols = columns();
    const double row_stride = static_cast<double>(cell_size_.y) + static_cast<double>(spacing_.y);
    const double col_stride = static_cast<double>(cell_size_.x) + static_cast<double>(spacing_.x);
    const auto view_top = static_cast<double>(scroll_y_);
    const double view_bottom = view_top + static_cast<double>(viewport_size_.y);
    auto first_row = static_cast<std::size_t>(std::floor(view_top / row_stride));
    auto last_row_excl = static_cast<std::size_t>(std::ceil(view_bottom / row_stride));
    first_row = std::min(first_row, total_rows);
    first_row = first_row > overscan_rows_ ? first_row - overscan_rows_ : 0U;
    last_row_excl = std::min(total_rows, last_row_excl + overscan_rows_);

    const std::size_t first_item = std::min(item_count_, first_row * cols);
    const std::size_t last_item_excl = std::min(item_count_, last_row_excl * cols);
    if (first_item >= last_item_excl) {
        for (const VirtualGridSlot& slot : active_slots_) {
            free_slots_.push_back(slot.slot_index);
        }
        active_slots_.clear();
        return active_slots_;
    }

    std::unordered_map<std::size_t, std::size_t> retained;
    retained.reserve(active_slots_.size());
    for (const VirtualGridSlot& slot : active_slots_) {
        if (slot.item_index >= first_item && slot.item_index < last_item_excl) {
            retained.emplace(slot.item_index, slot.slot_index);
        } else {
            free_slots_.push_back(slot.slot_index);
        }
    }

    std::vector<VirtualGridSlot> next_slots;
    next_slots.reserve(last_item_excl - first_item);
    for (std::size_t idx = first_item; idx < last_item_excl; ++idx) {
        const std::size_t r = idx / cols;
        const std::size_t c = idx % cols;
        VirtualGridSlot slot;
        slot.item_index = idx;
        slot.row = r;
        slot.column = c;
        slot.position = {static_cast<float>(static_cast<double>(c) * col_stride),
                         static_cast<float>(static_cast<double>(r) * row_stride)};
        slot.size = cell_size_;
        slot.selected = selected_.has_value() && *selected_ == idx;
        if (const auto it = retained.find(idx); it != retained.end()) {
            slot.slot_index = it->second;
            slot.recycled = false;
        } else if (!free_slots_.empty()) {
            slot.slot_index = free_slots_.back();
            free_slots_.pop_back();
            slot.recycled = true;
        } else {
            slot.slot_index = next_slot_++;
            slot.recycled = false;
        }
        next_slots.push_back(slot);
    }

    active_slots_ = std::move(next_slots);
    return active_slots_;
}

std::optional<std::size_t> VirtualTreeView::find_node_index(TreeNodeId id) const noexcept {
    if (const auto it = id_to_index_.find(id); it != id_to_index_.end()) {
        return it->second;
    }
    return std::nullopt;
}

TreeNodeId VirtualTreeView::add_node(TreeNodeId parent, std::string label, bool expanded) {
    if (parent != kInvalidTreeNode && !find_node_index(parent).has_value()) {
        return kInvalidTreeNode;
    }
    const TreeNodeId id = next_id_++;
    Node node;
    node.id = id;
    node.parent = parent;
    node.label = std::move(label);
    node.expanded = expanded;
    const std::size_t new_index = nodes_.size();
    nodes_.push_back(std::move(node));
    id_to_index_.emplace(id, new_index);
    if (parent == kInvalidTreeNode) {
        roots_.push_back(id);
    } else if (const auto pidx = find_node_index(parent)) {
        nodes_[*pidx].children.push_back(id);
    }
    dirty_ = true;
    return id;
}

void VirtualTreeView::erase_subtree(TreeNodeId id) {
    std::vector<TreeNodeId> stack{id};
    while (!stack.empty()) {
        const TreeNodeId cur = stack.back();
        stack.pop_back();
        const auto idx = find_node_index(cur);
        if (!idx.has_value()) {
            continue;
        }
        const std::size_t pos = *idx;
        for (const TreeNodeId child : nodes_[pos].children) {
            stack.push_back(child);
        }
        if (selected_id_ == cur) {
            selected_id_ = kInvalidTreeNode;
        }
        const std::size_t last = nodes_.size() - 1U;
        if (pos != last) {
            nodes_[pos] = std::move(nodes_[last]);
            id_to_index_[nodes_[pos].id] = pos;
        }
        nodes_.pop_back();
        id_to_index_.erase(cur);
    }
}

bool VirtualTreeView::remove_node(TreeNodeId id) {
    const auto idx = find_node_index(id);
    if (!idx) {
        return false;
    }
    const TreeNodeId parent = nodes_[*idx].parent;
    if (parent == kInvalidTreeNode) {
        std::erase(roots_, id);
    } else if (const auto pidx = find_node_index(parent)) {
        std::erase(nodes_[*pidx].children, id);
    }
    erase_subtree(id);
    dirty_ = true;
    return true;
}

void VirtualTreeView::clear() {
    nodes_.clear();
    id_to_index_.clear();
    roots_.clear();
    flat_.clear();
    visible_rows_.clear();
    selected_id_ = kInvalidTreeNode;
    list_.set_item_count(0U);
    dirty_ = false;
}

bool VirtualTreeView::set_expanded(TreeNodeId id, bool expanded) {
    const auto idx = find_node_index(id);
    if (!idx) {
        return false;
    }
    if (nodes_[*idx].expanded != expanded) {
        nodes_[*idx].expanded = expanded;
        dirty_ = true;
    }
    return true;
}

bool VirtualTreeView::toggle_expanded(TreeNodeId id) {
    const auto idx = find_node_index(id);
    if (!idx) {
        return false;
    }
    nodes_[*idx].expanded = !nodes_[*idx].expanded;
    dirty_ = true;
    return true;
}

bool VirtualTreeView::is_expanded(TreeNodeId id) const noexcept {
    const auto idx = find_node_index(id);
    return idx.has_value() && nodes_[*idx].expanded;
}

void VirtualTreeView::set_row_height(float height) {
    list_.set_uniform_item_height(height);
}

void VirtualTreeView::set_viewport_height(float height) {
    list_.set_viewport_height(height);
}

void VirtualTreeView::set_overscan(std::size_t count) {
    list_.set_overscan(count);
}

void VirtualTreeView::set_scroll_y(float y) {
    rebuild_flat();
    list_.set_item_count(flat_.size());
    list_.set_scroll_y(y);
}

void VirtualTreeView::rebuild_flat() const {
    if (!dirty_) {
        return;
    }
    flat_.clear();

    struct StackItem {
        TreeNodeId id;
        std::size_t depth;
    };
    std::vector<StackItem> stack;
    for (std::size_t i = roots_.size(); i > 0U; --i) {
        stack.push_back({roots_[i - 1U], 0U});
    }
    while (!stack.empty()) {
        const StackItem cur = stack.back();
        stack.pop_back();
        const auto it = id_to_index_.find(cur.id);
        if (it == id_to_index_.end()) {
            continue;
        }
        flat_.push_back({cur.id, cur.depth});
        const Node& node = nodes_[it->second];
        if (node.expanded) {
            for (std::size_t i = node.children.size(); i > 0U; --i) {
                stack.push_back({node.children[i - 1U], cur.depth + 1U});
            }
        }
    }
    dirty_ = false;
}

std::size_t VirtualTreeView::visible_row_count() const {
    rebuild_flat();
    return flat_.size();
}

void VirtualTreeView::select(TreeNodeId id) {
    selected_id_ = find_node_index(id).has_value() ? id : kInvalidTreeNode;
    rebuild_flat();
    list_.set_item_count(flat_.size());
    for (std::size_t i = 0; i < flat_.size(); ++i) {
        if (flat_[i].id == selected_id_) {
            list_.select(i);
            list_.scroll_into_view(i);
            return;
        }
    }
    list_.select(std::nullopt);
}

bool VirtualTreeView::move_selection(NavDirection direction) {
    rebuild_flat();
    list_.set_item_count(flat_.size());
    if (flat_.empty()) {
        return false;
    }
    std::optional<std::size_t> cur_flat;
    for (std::size_t i = 0; i < flat_.size(); ++i) {
        if (flat_[i].id == selected_id_) {
            cur_flat = i;
            break;
        }
    }
    if (direction == NavDirection::Right && cur_flat) {
        if (const auto nidx = find_node_index(flat_[*cur_flat].id)) {
            Node& node = nodes_[*nidx];
            if (!node.children.empty()) {
                if (!node.expanded) {
                    node.expanded = true;
                    dirty_ = true;
                    rebuild_flat();
                    list_.set_item_count(flat_.size());
                    return true;
                }
                select(node.children.front());
                return true;
            }
        }
        return false;
    }
    if (direction == NavDirection::Left && cur_flat) {
        if (const auto nidx = find_node_index(flat_[*cur_flat].id)) {
            Node& node = nodes_[*nidx];
            if (node.expanded && !node.children.empty()) {
                node.expanded = false;
                dirty_ = true;
                rebuild_flat();
                list_.set_item_count(flat_.size());
                return true;
            }
            if (node.parent != kInvalidTreeNode) {
                select(node.parent);
                return true;
            }
        }
        return false;
    }
    list_.select(cur_flat);
    const bool moved = list_.move_selection(direction);
    if (const auto sel = list_.selected(); sel && *sel < flat_.size()) {
        selected_id_ = flat_[*sel].id;
    }
    return moved;
}

const std::vector<VirtualTreeRow>& VirtualTreeView::update() {
    rebuild_flat();
    list_.set_item_count(flat_.size());
    std::optional<std::size_t> sel_flat;
    for (std::size_t i = 0; i < flat_.size(); ++i) {
        if (flat_[i].id == selected_id_) {
            sel_flat = i;
            break;
        }
    }
    list_.select(sel_flat);
    const auto& slots = list_.update();

    visible_rows_.clear();
    visible_rows_.reserve(slots.size());
    for (const VirtualListSlot& slot : slots) {
        if (slot.item_index >= flat_.size()) {
            continue;
        }
        const FlatEntry& entry = flat_[slot.item_index];
        const auto it = id_to_index_.find(entry.id);
        if (it == id_to_index_.end()) {
            continue;
        }
        const Node& node = nodes_[it->second];
        VirtualTreeRow row;
        row.slot_index = slot.slot_index;
        row.flat_index = slot.item_index;
        row.id = node.id;
        row.label = node.label;
        row.depth = entry.depth;
        row.has_children = !node.children.empty();
        row.expanded = node.expanded;
        row.selected = node.id == selected_id_;
        row.y = slot.y;
        row.height = slot.height;
        row.recycled = slot.recycled;
        visible_rows_.push_back(std::move(row));
    }
    return visible_rows_;
}

}
