#ifdef __ANDROID__

#include "changes.hpp"

#include "slash/accessibility/mobile.hpp"
#include "slash/core/log.hpp"
#include "slash/ui/ui.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_system.h>

#include <jni.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::accessibility {
namespace {

constexpr const char* kBridgeClass = "org.slashengine.accessibility.Bridge";

JNIEnv* env() {
    return static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
}

bool failed(JNIEnv* jni, std::string_view what) {
    if (jni->ExceptionCheck() == JNI_FALSE) {
        return false;
    }
    jni->ExceptionDescribe();
    jni->ExceptionClear();
    log::error("the screen reader bridge threw", {{"call", std::string(what)}});
    return true;
}

jclass load_bridge(JNIEnv* jni, jobject activity) {
    jclass activity_class = jni->GetObjectClass(activity);
    jmethodID get_loader =
        jni->GetMethodID(activity_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = jni->CallObjectMethod(activity, get_loader);
    jclass loader_class = jni->FindClass("java/lang/ClassLoader");
    jmethodID load =
        jni->GetMethodID(loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring name = jni->NewStringUTF(kBridgeClass);
    auto* found = static_cast<jclass>(jni->CallObjectMethod(loader, load, name));
    jclass out = nullptr;
    if (!failed(jni, "loading the bridge") && found != nullptr) {
        out = static_cast<jclass>(jni->NewGlobalRef(found));
        jni->DeleteLocalRef(found);
    }
    jni->DeleteLocalRef(name);
    jni->DeleteLocalRef(loader_class);
    jni->DeleteLocalRef(loader);
    jni->DeleteLocalRef(activity_class);
    return out;
}

class AndroidBackend final : public Backend {
public:
    AndroidBackend(jclass bridge, std::string name) : bridge_(bridge), name_(std::move(name)) {
        JNIEnv* jni = env();
        const auto method = [&](const char* method_name, const char* signature) {
            jmethodID found = jni->GetStaticMethodID(bridge_, method_name, signature);
            return failed(jni, method_name) ? nullptr : found;
        };
        apply_ = method("apply", "(Ljava/lang/String;DD)V");
        clear_ = method("clear", "(Ljava/lang/String;DD)Ljava/lang/String;");
        take_ = method("take", "()Ljava/lang/String;");
        active_ = method("active", "()Z");
        stop_ = method("stop", "()V");
    }
    AndroidBackend(const AndroidBackend&) = delete;
    AndroidBackend& operator=(const AndroidBackend&) = delete;
    AndroidBackend(AndroidBackend&&) = delete;
    AndroidBackend& operator=(AndroidBackend&&) = delete;
    ~AndroidBackend() override {
        JNIEnv* jni = env();
        if (stop_ != nullptr) {
            jni->CallStaticVoidMethod(bridge_, stop_);
            (void)failed(jni, "stop");
        }
        jni->DeleteGlobalRef(bridge_);
    }

    void update(world::World& world) override {
        JNIEnv* jni = env();
        if (apply_ == nullptr || take_ == nullptr || active_ == nullptr) {
            return;
        }
        const auto send = [&](const json::Value& changes, Vec2 viewport) {
            const std::string text = json::write(changes, json::Style::Compact);
            const std::u16string units = detail::utf8_to_utf16(text);
            const std::vector<jchar> chars(units.begin(), units.end());
            jstring java_text = jni->NewString(chars.data(), static_cast<jsize>(chars.size()));
            jni->CallStaticVoidMethod(bridge_, apply_, java_text, static_cast<jdouble>(viewport.x),
                                      static_cast<jdouble>(viewport.y));
            (void)failed(jni, "apply");
            jni->DeleteLocalRef(java_text);
        };
        const auto drain_text = [&](jstring queued, const Snapshot& against) {
            if (queued == nullptr) {
                return;
            }
            std::string text;
            if (const jchar* chars = jni->GetStringChars(queued, nullptr); chars != nullptr) {
                const std::u16string units(chars, chars + jni->GetStringLength(queued));
                text = detail::utf16_to_utf8(units);
                jni->ReleaseStringChars(queued, chars);
            }
            jni->DeleteLocalRef(queued);
            if (auto parsed = json::parse(text); parsed) {
                for (const Request& request : android_requests(parsed.value(), against)) {
                    if (const Result<void> done = perform(world, request); !done) {
                        log::warn("a screen reader's request failed",
                                  {{"action", request.action}, {"error", done.error().message}});
                    }
                }
            }
        };
        const auto drain = [&] {
            if (auto* queued = static_cast<jstring>(jni->CallStaticObjectMethod(bridge_, take_));
                !failed(jni, "take") && queued != nullptr) {
                drain_text(queued, state_.sent);
            }
        };
        const auto is_active = [&] {
            const jboolean asked = jni->CallStaticBooleanMethod(bridge_, active_);
            const bool os_reading = !failed(jni, "active") && asked == JNI_TRUE;
            const detail::SupportDecision decision =
                detail::mobile_support_decision(ui::settings(world), os_reading);
            screen_reader_active_ = decision.screen_reader_active;
            detail::sync_screen_reader_active(world, decision.screen_reader_active);
            return decision.publish;
        };
        const auto make_snapshot = [&] { return snapshot(world, name_); };
        const auto apply = [&](const Snapshot& before, const Snapshot& now) {
            const json::Value changes = android_changes(before, now);
            const Vec2 viewport = ui::settings(world).viewport;
            if (changes.size() > 0 || viewport != state_.viewport) {
                send(changes, viewport);
                state_.viewport = viewport;
            }
        };
        const auto clear = [&](const Snapshot& before) {
            if (before.nodes.empty()) {
                return;
            }
            const json::Value changes = android_changes(before, {});
            if (clear_ != nullptr) {
                const std::string text = json::write(changes, json::Style::Compact);
                const std::u16string units = detail::utf8_to_utf16(text);
                const std::vector<jchar> chars(units.begin(), units.end());
                jstring java_text = jni->NewString(chars.data(), static_cast<jsize>(chars.size()));
                auto* final_queued = static_cast<jstring>(jni->CallStaticObjectMethod(
                    bridge_, clear_, java_text, static_cast<jdouble>(state_.viewport.x),
                    static_cast<jdouble>(state_.viewport.y)));
                jni->DeleteLocalRef(java_text);
                if (failed(jni, "clear")) {
                    if (final_queued != nullptr) {
                        jni->DeleteLocalRef(final_queued);
                    }
                } else {
                    drain_text(final_queued, before);
                }
            } else {
                send(changes, state_.viewport);
            }
        };
        (void)detail::update_guarded(state_, drain, is_active, make_snapshot, apply, clear);
    }

    void handle_event(const SDL_Event& /*event*/) override {}

    [[nodiscard]] bool active() const override { return screen_reader_active_; }

private:
    jclass bridge_;
    std::string name_;
    jmethodID apply_ = nullptr;
    jmethodID clear_ = nullptr;
    jmethodID take_ = nullptr;
    jmethodID active_ = nullptr;
    jmethodID stop_ = nullptr;
    detail::GuardState state_;
    bool screen_reader_active_ = false;
};

}

bool available() {
    return false;
}

std::unique_ptr<Backend> Backend::attach(SDL_Window* /*window*/, std::string name) {
    JNIEnv* jni = env();
    auto* activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (jni == nullptr || activity == nullptr) {
        return nullptr;
    }
    jclass bridge = load_bridge(jni, activity);
    bool started = false;
    if (bridge != nullptr) {
        jmethodID start = jni->GetStaticMethodID(bridge, "start", "(Landroid/app/Activity;)Z");
        if (!failed(jni, "finding start") && start != nullptr) {
            const jboolean done = jni->CallStaticBooleanMethod(bridge, start, activity);
            started = !failed(jni, "start") && done == JNI_TRUE;
        }
    }
    jni->DeleteLocalRef(activity);
    if (!started) {
        if (bridge != nullptr) {
            jni->DeleteGlobalRef(bridge);
        }
        log::warn("no screen reader bridge", {{"class", kBridgeClass}});
        return nullptr;
    }
    return std::make_unique<AndroidBackend>(bridge, std::move(name));
}

}

#endif
