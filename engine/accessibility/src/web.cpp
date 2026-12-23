#ifdef __EMSCRIPTEN__

#include "slash/accessibility/web.hpp"

#include "changes.hpp"

#include "slash/core/log.hpp"
#include "slash/ui/ui.hpp"

#include <SDL3/SDL_events.h>

#include <cstdlib>
#include <emscripten/em_js.h>
#include <string>
#include <utility>

namespace {

// clang-format off

EM_JS(int, slash_a11y_start, (), {
    if (typeof document === "undefined" || !Module["canvas"]) {
        return 0;
    }
    const canvas = Module["canvas"];
    const root = document.createElement("div");
    root.id = "slash-accessibility";
    root.style.cssText = "position:absolute;overflow:hidden;pointer-events:none;" +
                         "color:transparent;background:transparent;margin:0;padding:0;";
    const triggerHiddenStyle = "position:absolute;width:1px;height:1px;overflow:hidden;" +
                               "clip:rect(0 0 0 0);clip-path:inset(50%);border:0;padding:0;" +
                               "margin:0;pointer-events:none;opacity:0;";
    const triggerFocusStyle = "position:fixed;left:8px;top:8px;width:auto;height:auto;" +
                              "overflow:visible;clip:auto;clip-path:none;padding:6px 10px;" +
                              "margin:0;border:2px solid #fff;border-radius:4px;" +
                              "background:#111;color:#fff;font:14px/1.2 sans-serif;" +
                              "pointer-events:auto;opacity:1;z-index:2147483647;";
    const trigger = document.createElement("button");
    trigger.id = "slash-a11y-activate";
    trigger.type = "button";
    trigger.tabIndex = 0;
    trigger.textContent = "Enable screen reader support";
    trigger.setAttribute("aria-label", "Enable screen reader support");
    trigger.style.cssText = triggerHiddenStyle;
    root.appendChild(trigger);
    canvas.insertAdjacentElement("afterend", root);
    const state = {root, canvas, trigger, triggerHiddenStyle, elements: new Map(), queue: [],
                   viewport: [1, 1], focusing: false, active: false, cleanup: null};
    const activate = () => {
        state.active = true;
    };
    const isTriggerArmed = () => !state.active && !trigger.hidden && trigger.tabIndex >= 0;
    const isTabKey = (event) => event.key === "Tab" || event.code === "Tab";
    const isActivationKey = (event) =>
        event.key === "Enter" || event.code === "Enter" ||
        event.key === " " || event.key === "Spacebar" || event.code === "Space";
    const isPageTarget = (target) =>
        !target || target === window || target === document ||
        target === document.body || target === document.documentElement ||
        target === canvas;
    const keyToken = (event) => {
        if (event.code) {
            return event.code;
        }
        if (event.key === " " || event.key === "Spacebar") {
            return "Space";
        }
        return event.key || "";
    };
    const swallowedKeys = new Set();
    const keyEvents = ["keydown", "keypress", "keyup"];
    const onKey = (event) => {
        const token = keyToken(event);
        const type = event.type;
        if (type === "keyup") {
            if (token && swallowedKeys.delete(token)) {
                event.stopPropagation();
            }
            return;
        }
        if (type === "keypress") {
            if (token && swallowedKeys.has(token)) {
                event.stopPropagation();
            }
            return;
        }
        if (type !== "keydown") {
            return;
        }
        if (event.repeat) {
            if (token && swallowedKeys.has(token)) {
                event.stopPropagation();
            }
            return;
        }
        if (token) {
            swallowedKeys.delete(token);
        }
        if (!isTriggerArmed() || event.ctrlKey || event.altKey || event.metaKey) {
            return;
        }
        const tab = isTabKey(event);
        const activateKey = isActivationKey(event);
        const swallow = (event.target === trigger && (tab || activateKey)) ||
                        (tab && isPageTarget(event.target));
        if (swallow) {
            if (token) {
                swallowedKeys.add(token);
            }
            event.stopPropagation();
        }
    };
    const onWindowBlur = () => {
        swallowedKeys.clear();
    };
    const onTriggerFocus = () => {
        trigger.style.cssText = triggerFocusStyle;
        root.style.overflow = "visible";
    };
    const onTriggerBlur = () => {
        trigger.style.cssText = triggerHiddenStyle;
        root.style.overflow = "hidden";
    };
    const onTriggerClick = (event) => {
        event.preventDefault();
        activate();
    };
    const onRootFocusIn = (event) => {
        if (!state.focusing && event.target !== trigger) {
            activate();
        }
    };
    const onRootClick = (event) => {
        if (event.target !== trigger) {
            activate();
        }
    };
    for (const type of keyEvents) {
        window.addEventListener(type, onKey, true);
    }
    window.addEventListener("blur", onWindowBlur);
    trigger.addEventListener("focus", onTriggerFocus);
    trigger.addEventListener("blur", onTriggerBlur);
    trigger.addEventListener("click", onTriggerClick);
    root.addEventListener("focusin", onRootFocusIn);
    root.addEventListener("click", onRootClick);
    state.cleanup = () => {
        swallowedKeys.clear();
        for (const type of keyEvents) {
            window.removeEventListener(type, onKey, true);
        }
        window.removeEventListener("blur", onWindowBlur);
        trigger.removeEventListener("focus", onTriggerFocus);
        trigger.removeEventListener("blur", onTriggerBlur);
        trigger.removeEventListener("click", onTriggerClick);
        root.removeEventListener("focusin", onRootFocusIn);
        root.removeEventListener("click", onRootClick);
    };
    const request = (event, action) => {
        state.active = true;
        const actions = (event.currentTarget.dataset.actions || "").split(" ");
        if (actions.includes(action)) {
            state.queue.push({node: event.currentTarget.dataset.node, action});
        }
    };
    state.listen = (element) => {
        element.addEventListener("click", (event) => {
            event.preventDefault();
            request(event, "click");
        });
        element.addEventListener("focus", (event) => {
            if (!state.focusing) {
                request(event, "focus");
            }
        });
    };
    Module["slashAccessibility"] = state;
    return 1;
});

EM_JS_DEPS(slash_a11y, "$UTF8ToString,$stringToNewUTF8");

EM_JS(void, slash_a11y_apply, (const char* text, double width, double height), {
    const state = Module["slashAccessibility"];
    if (!state) {
        return;
    }
    const changes = JSON.parse(UTF8ToString(text));
    state.viewport = [width, height];
    const elementOf = (id) => {
        let element = state.elements.get(id);
        if (!element) {
            element = document.createElement("div");
            element.id = "slash-a11y-" + id;
            element.dataset.node = id;
            element.tabIndex = -1;
            element.style.cssText = "position:absolute;margin:0;padding:0;border:0;" +
                                    "overflow:hidden;white-space:nowrap;";
            element.slashText = document.createTextNode("");
            element.appendChild(element.slashText);
            element.slashBounds = [0, 0, 0, 0];
            state.listen(element);
            state.elements.set(id, element);
        }
        return element;
    };
    for (const id of changes.remove || []) {
        const element = state.elements.get(id);
        if (element) {
            element.remove();
            state.elements.delete(id);
        }
    }
    const set = changes.set || [];
    for (const node of set) {
        const element = elementOf(node.id);
        for (const name of element.getAttributeNames()) {
            const ours = name === "role" || name === "title" || name.startsWith("aria-") ||
                         name === "data-actions";
            if (ours && !(name in node.attributes) && !(name === "role" && node.role)) {
                element.removeAttribute(name);
            }
        }
        if (node.role) {
            element.setAttribute("role", node.role);
        }
        for (const name in node.attributes) {
            element.setAttribute(name, node.attributes[name]);
        }
        element.slashText.data = node.text;
        if (node.bounds.length === 4) {
            element.slashBounds = node.bounds;
        }
    }
    for (const node of set) {
        const element = elementOf(node.id);
        for (const child of node.children) {
            element.appendChild(elementOf(child));
        }
    }
    const top = state.elements.get("1");
    if (top && top.parentNode !== state.root) {
        state.root.appendChild(top);
    }
    if (top) {
        top.slashBounds = [0, 0, width, height];
    }
    const canvas = state.canvas;
    state.root.style.left = canvas.offsetLeft + "px";
    state.root.style.top = canvas.offsetTop + "px";
    state.root.style.width = canvas.offsetWidth + "px";
    state.root.style.height = canvas.offsetHeight + "px";
    const sx = canvas.clientWidth / Math.max(1, state.viewport[0]);
    const sy = canvas.clientHeight / Math.max(1, state.viewport[1]);
    for (const element of state.elements.values()) {
        const parent = element.parentNode;
        const from = parent && parent.slashBounds ? parent.slashBounds : [0, 0, 0, 0];
        const [x0, y0, x1, y1] = element.slashBounds;
        element.style.left = (x0 - from[0]) * sx + "px";
        element.style.top = (y0 - from[1]) * sy + "px";
        element.style.width = Math.max(0, x1 - x0) * sx + "px";
        element.style.height = Math.max(0, y1 - y0) * sy + "px";
    }
    const active = document.activeElement;
    const replacingTrigger = Boolean(top) && active === state.trigger;
    const targetId = "focus" in changes ? changes.focus : undefined;
    const focusTarget = targetId !== undefined ? state.elements.get(targetId) : undefined;
    if (focusTarget && targetId !== "1" &&
        (!active || active === document.body || active === canvas || state.root.contains(active))) {
        state.focusing = true;
        focusTarget.focus({preventScroll: true});
        state.focusing = false;
    } else if (replacingTrigger && top) {
        state.focusing = true;
        top.focus({preventScroll: true});
        state.focusing = false;
    }
    if (top) {
        state.trigger.style.cssText = state.triggerHiddenStyle;
        state.root.style.overflow = "hidden";
        state.trigger.hidden = true;
        state.trigger.tabIndex = -1;
    }
});

EM_JS(int, slash_a11y_active, (), {
    const state = Module["slashAccessibility"];
    return state && state.active ? 1 : 0;
});

EM_JS(void, slash_a11y_reset, (int allow_activate), {
    const state = Module["slashAccessibility"];
    if (!state) {
        return;
    }
    for (const element of state.elements.values()) {
        element.remove();
    }
    state.elements.clear();
    const keep = allow_activate !== 0;
    state.trigger.style.cssText = state.triggerHiddenStyle;
    state.root.style.overflow = "hidden";
    if (!keep && document.activeElement === state.trigger &&
        typeof state.trigger.blur === "function") {
        state.trigger.blur();
    }
    state.trigger.hidden = !keep;
    state.trigger.tabIndex = keep ? 0 : -1;
    if (!keep) {
        state.active = false;
        state.queue.length = 0;
    }
});

EM_JS(char*, slash_a11y_take, (), {
    const state = Module["slashAccessibility"];
    if (!state || state.queue.length === 0) {
        return 0;
    }
    const text = JSON.stringify(state.queue);
    state.queue.length = 0;
    return stringToNewUTF8(text);
});

EM_JS(void, slash_a11y_stop, (), {
    const state = Module["slashAccessibility"];
    if (state) {
        if (state.cleanup) {
            state.cleanup();
        }
        state.root.remove();
        delete Module["slashAccessibility"];
    }
});

// clang-format on

}

namespace slash::accessibility {
namespace {

class WebBackend final : public Backend {
public:
    explicit WebBackend(std::string name) : name_(std::move(name)) {}
    WebBackend(const WebBackend&) = delete;
    WebBackend& operator=(const WebBackend&) = delete;
    WebBackend(WebBackend&&) = delete;
    WebBackend& operator=(WebBackend&&) = delete;
    ~WebBackend() override { slash_a11y_stop(); }

    void update(world::World& world) override {
        const auto drain = [&] {
            if (char* queued = slash_a11y_take(); queued != nullptr) {
                auto parsed = json::parse(queued);
                std::free(queued); // NOLINT(cppcoreguidelines-no-malloc)
                if (parsed) {
                    for (const Request& request : dom_requests(parsed.value())) {
                        state_.activated = true;
                        if (const Result<void> done = perform(world, request); !done) {
                            log::warn(
                                "a screen reader's request failed",
                                {{"action", request.action}, {"error", done.error().message}});
                        }
                    }
                }
            }
            if (slash_a11y_active() != 0) {
                state_.activated = true;
            }
        };
        const auto read_settings = [&] { return ui::settings(world); };
        const auto make_snapshot = [&] { return snapshot(world, name_); };
        const auto apply = [&](const Snapshot& before, const Snapshot& now) {
            const json::Value changes = dom_changes(before, now);
            const Vec2 viewport = ui::settings(world).viewport;
            if (changes.size() > 0 || state_.moved || viewport != state_.guard.viewport) {
                const std::string text = json::write(changes, json::Style::Compact);
                slash_a11y_apply(text.c_str(), viewport.x, viewport.y);
                state_.moved = false;
                state_.guard.viewport = viewport;
            }
        };
        const auto reset = [&](bool allow_activate) { slash_a11y_reset(allow_activate ? 1 : 0); };
        const auto sync_active = [&](bool active) {
            detail::sync_screen_reader_active(world, active);
        };
        (void)detail::update_web(state_, drain, read_settings, make_snapshot, apply, reset,
                                 sync_active);
    }

    void handle_event(const SDL_Event& event) override {
        if (event.type == SDL_EVENT_WINDOW_RESIZED ||
            event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
            event.type == SDL_EVENT_WINDOW_MOVED) {
            state_.moved = true;
        }
    }

    [[nodiscard]] bool active() const override { return state_.activated; }

private:
    std::string name_;
    detail::WebState state_;
};

}

bool available() {
    return false;
}

std::unique_ptr<Backend> Backend::attach(SDL_Window* /*window*/, std::string name) {
    if (slash_a11y_start() == 0) {
        return nullptr;
    }
    return std::make_unique<WebBackend>(std::move(name));
}

}

#endif
