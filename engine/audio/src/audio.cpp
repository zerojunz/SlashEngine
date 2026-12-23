// A world's sound: the "audio" system plays each SoundPlayer, SoundPlayer2D and
// SoundPlayer3D through the world's Server, and each Video's sound, then mixes the tick's share
// of samples.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/audio/audio.hpp"

#include "video_audio_stream.hpp"

#include "slash/audio/effects.hpp"
#include "slash/audio/subtitles.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/ui/ui.hpp"
#include "slash/video/video.hpp"
#include "slash/world/audio_tracks.hpp"
#include "slash/world/camera2d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace slash::audio {

namespace {

constexpr std::string_view kPlayer = "SoundPlayer";
constexpr std::string_view kPlayer2D = "SoundPlayer2D";
constexpr std::string_view kPlayer3D = "SoundPlayer3D";

struct PlayerState {
    std::string kind;
    std::string id;
    entt::entity entity = entt::null;
    std::string stream_path;
    std::vector<std::uint64_t> stream_versions;
    std::string error;
    std::vector<Server::PlaybackId> voices;
    std::vector<Server::PlaybackId> pre_ended;
    std::vector<std::pair<Server::PlaybackId, ClipChange>> pending_changes;
    struct PendingReload {
        std::string originating_path;
        std::uint64_t server_gen = 0;
        Server::PlaybackId prior_voice_id = 0;
        Server::PlaybackId candidate_id = 0;
        std::optional<LoadedStream> loaded;
        std::vector<std::uint64_t> versions;
    };
    std::optional<PendingReload> pending_reload;
    bool known = false;
    bool playing = false;
    bool paused = false;
    bool seen = false;
    std::string bus;
    Volumes volume{};
    std::vector<BusVolume> mix;
    float pitch = 1.0F;
    float highshelf = 0.0F;
    float cutoff_hz = 0.0F;
    float occlusion = 0.0F;
    std::uint32_t plays = 0;
    std::map<std::string, json::Value> parameters;
    std::string clip;
    std::optional<Server::PlaybackId> track_voice;
    std::shared_ptr<const Stream> track_stream;
    int track_polyphony = 0;

    template <typename F>
    void each_voice(F&& f) const {
        for (const Server::PlaybackId voice : voices) {
            f(voice);
        }
        if (track_voice) {
            f(*track_voice);
        }
    }
};

struct TrackStream {
    std::string player;
    PolyphonicPlayback::StreamId stream = PolyphonicPlayback::kInvalidId;
};

using Request = Snapshot::Request;

constexpr std::string_view kVideoPlayer = "Video";
constexpr double kVideoResync = 0.1;

struct VideoSound {
    std::string id;
    std::string stream;
    std::uint64_t source_id = 0;
    std::uint64_t version = 0;
    std::uint64_t seek_serial = 0;
    std::uint64_t pending_seek_serial = 0;
    std::optional<double> pending_seek_position;
    int track = -1;
    std::shared_ptr<const Sound> sound;
    std::shared_ptr<const Stream> playable;
    std::string error;
    std::optional<Server::PlaybackId> playback;
    std::string bus;
    Volumes volume{};
    float volume_db = 0.0F;
    float pitch = 1.0F;
    bool paused = false;
    bool finished = false;
    bool failed = false;
    bool seen = false;
};

constexpr std::string_view kSwitchToClip = "switch_to_clip";

double level_db(float linear) {
    return linear > 0.0F ? std::max(static_cast<double>(linear_to_db(linear)), -200.0) : -200.0;
}

bool is_microphone(const LoadedStream& loaded) {
    return loaded.sounds.empty() && loaded.files.size() == 1 &&
           loaded.files.front()->kind == StreamFile::Kind::Microphone;
}

struct History {
    std::vector<Frame> frames;
    std::size_t next = 0;
    std::size_t filled = 0;

    void push(std::span<const Frame> in, std::size_t silent) {
        if (frames.empty()) {
            return;
        }
        const std::size_t count = in.empty() ? silent : in.size();
        for (std::size_t i = 0; i < count; ++i) {
            frames[next] = in.empty() ? Frame{} : in[i];
            next = (next + 1) % frames.size();
        }
        filled = std::min(frames.size(), filled + count);
    }

    [[nodiscard]] std::vector<Frame> last(std::size_t count) const {
        count = std::min(count, filled);
        std::vector<Frame> out(count);
        const std::size_t start =
            (next + frames.size() - count) % std::max<std::size_t>(frames.size(), 1);
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = frames[(start + i) % frames.size()];
        }
        return out;
    }
};

struct VelocityTracker {
    struct Position {
        Vec3 position;
        std::uint64_t tick = 0;
    };
    std::array<Position, 4> history{};
    std::size_t length = 0;
    std::string mode;
    world::Affine3D transform;
    bool seen = false;

    void reset(Vec3 position, std::uint64_t tick) {
        history[0] = {position, tick};
        length = 1;
    }

    void update(Vec3 position, std::uint64_t tick) {
        if (length == 0 || history[0].tick != tick) {
            length = std::min(history.size(), length + 1);
            for (std::size_t i = length - 1; i > 0; --i) {
                history[i] = history[i - 1];
            }
        }
        history[0] = {position, tick};
    }

    [[nodiscard]] Vec3 velocity(std::uint64_t now, double tick_seconds) const {
        constexpr double kMaxTime = 1 / 5.0;
        Vec3 distance_accum;
        double time_accum = 0.0;
        const double base_time =
            length > 0 ? static_cast<double>(now - history[0].tick) * tick_seconds : 0.0;
        for (std::size_t i = 0; i + 1 < length; ++i) {
            const double delta =
                static_cast<double>(history[i].tick - history[i + 1].tick) * tick_seconds;
            if (base_time + time_accum + delta > kMaxTime) {
                break;
            }
            distance_accum = distance_accum + (history[i].position - history[i + 1].position);
            time_accum += delta;
        }
        if (time_accum == 0.0) {
            return {};
        }
        const auto time = static_cast<float>(time_accum);
        return {distance_accum.x / time, distance_accum.y / time, distance_accum.z / time};
    }
};

struct State {
    Settings settings;
    asset::Assets* assets = nullptr;
    std::unique_ptr<Server> server;
    asset::Handle<BusLayout> layout;
    std::uint64_t layout_version = 0;
    std::string layout_error;
    std::map<std::string, PlayerState, std::less<>> players;
    std::map<std::string, VideoSound, std::less<>> videos;
    std::map<std::string, VelocityTracker, std::less<>> trackers;
    std::uint64_t ticks = 0;
    std::map<std::string, LoadedStream, std::less<>> streams;
    std::map<std::string, LoadedStream, std::less<>> played;
    std::vector<Request> requests;
    std::vector<Snapshot::Recording> recordings;
    std::map<std::int64_t, TrackStream> track_streams;
    std::int64_t next_track = 1;
    Sink sink;
    OutputBinding output_binding;
    SpeakerMode device_speakers = SpeakerMode::Stereo;
    double carry = 0.0;
    std::vector<Frame> out;
    mutable std::vector<std::vector<History>> history;
    bool speaker_dirty = false;
    bool channel_disable_dirty = false;
    bool history_dirty = false;
    bool default_layout_dirty = false;
    std::uint64_t server_replace_gen = 0;
    std::optional<float> applied_output_latency;
    struct PendingBusRestore {
        struct PendingFloat {
            float value = 0.0F;
            std::uint64_t rev = 0;
        };
        struct PendingBool {
            bool value = false;
            std::uint64_t rev = 0;
        };
        struct PendingEffect {
            int effect = 0;
            bool enabled = false;
            std::uint64_t rev = 0;
        };
        int bus = 0;
        std::uint64_t layout_gen = 0;
        std::optional<PendingFloat> volume_db;
        std::optional<PendingBool> mute;
        std::optional<PendingBool> solo;
        std::optional<PendingBool> bypass_effects;
        std::vector<PendingEffect> effects_enabled;
    };
    std::vector<PendingBusRestore> pending_bus_restore;

    InputDevice* input_device = nullptr;
    bool device_tried = false;
    bool device_started = false;
    std::string device_error;
    std::optional<std::string> input_ask;
    std::string input_stream;
    LoadedStream input_loaded;
    std::unique_ptr<Playback> input_playback;
    std::vector<Frame> input_frames;
    float input_peak_db = -200.0F;

    void stop_device() {
        if (device_started) {
            input_device->stop();
        }
        device_tried = false;
        device_started = false;
    }

    [[nodiscard]] SpeakerMode speakers() const {
        return settings.speaker_mode.value_or(device_speakers);
    }

    [[nodiscard]] world::MemoryPart memory() const {
        world::MemoryPart part{"audio", 0, {}, {}};
        for (std::size_t i = 0; i < history.size(); ++i) {
            std::uint64_t bytes = 0;
            std::size_t frames = 0;
            for (const History& channel : history[i]) {
                bytes += channel.frames.capacity() * sizeof(Frame);
                frames += channel.frames.size();
            }
            const std::string name = server != nullptr && i < server->layout().buses.size()
                                         ? server->layout().buses[i].name
                                         : std::to_string(i);
            part.items.push_back({"history " + name, bytes, frames});
            part.bytes += bytes;
        }
        part.bytes += (out.capacity() + input_frames.capacity()) * sizeof(Frame);
        std::uint64_t video_ring_bytes = 0;
        std::size_t video_stream_voices = 0;
        if (!videos.empty()) {
            std::uint64_t bytes = 0;
            for (const auto& [key, video] : videos) {
                if (video.sound) {
                    bytes += (video.sound->samples.capacity() * sizeof(float)) +
                             video.sound->data.capacity() + video.sound->opener_bytes;
                }
                if (video.playable) {
                    bytes += video.playable->buffer_bytes();
                }
                if (server != nullptr && video.playback) {
                    const std::size_t vb = server->voice_buffer_bytes(*video.playback);
                    if (vb > 0) {
                        video_ring_bytes += vb;
                        ++video_stream_voices;
                    }
                }
            }
            bytes += video_ring_bytes;
            part.items.push_back({"video sound", bytes, videos.size()});
            part.bytes += bytes;
        }
        if (server != nullptr) {
            const std::uint64_t total_ring_bytes = server->streaming_buffer_bytes();
            const std::size_t total_stream_voices = server->streaming_voice_count();
            const std::uint64_t other_ring_bytes =
                total_ring_bytes > video_ring_bytes ? total_ring_bytes - video_ring_bytes : 0;
            const std::size_t other_voices = total_stream_voices > video_stream_voices
                                                 ? total_stream_voices - video_stream_voices
                                                 : 0;
            if (other_ring_bytes > 0) {
                part.items.push_back({"stream buffers", other_ring_bytes, other_voices});
                part.bytes += other_ring_bytes;
            }
        }
        part.counts = {{"buses", history.size()},
                       {"players", players.size()},
                       {"streams", streams.size() + played.size()}};
        return part;
    }

    void reset_history() {
        history.assign(server->layout().buses.size(),
                       std::vector<History>(static_cast<std::size_t>(server->channel_count())));
        const auto frames = static_cast<std::size_t>(settings.history_seconds * server->mix_rate());
        for (std::vector<History>& bus : history) {
            for (History& channel : bus) {
                channel.frames.resize(frames);
            }
        }
    }

    [[nodiscard]] bool has_pending_settings() const noexcept {
        return speaker_dirty || channel_disable_dirty || history_dirty || default_layout_dirty ||
               !pending_bus_restore.empty();
    }

    void retry_pending_settings() {
        if (!server) {
            return;
        }
        if (speaker_dirty) {
            if (server->set_speaker_mode(speakers())) {
                speaker_dirty = false;
                reset_history();
            }
        }
        if (channel_disable_dirty) {
            if (server->set_channel_disable(settings.channel_disable_threshold_db,
                                            settings.channel_disable_time)) {
                channel_disable_dirty = false;
            }
        }
        if (history_dirty) {
            if (server->set_history_seconds(settings.history_seconds)) {
                history_dirty = false;
                reset_history();
            }
        }
        if (default_layout_dirty && !layout) {
            if (server->set_layout(default_bus_layout())) {
                default_layout_dirty = false;
                pending_bus_restore.clear();
                reset_history();
            }
        }
        if (!pending_bus_restore.empty()) {
            const std::uint64_t cur_layout_gen = server->layout_generation();
            const std::vector<BusSettings>& now = server->layout().buses;
            std::erase_if(pending_bus_restore, [&](PendingBusRestore& item) {
                if (item.layout_gen != cur_layout_gen || item.bus < 0 ||
                    static_cast<std::size_t>(item.bus) >= now.size()) {
                    return true;
                }
                const auto bi = static_cast<std::size_t>(item.bus);
                if (item.volume_db) {
                    if (server->bus_field_revision(item.bus, Server::BusField::VolumeDb) !=
                            item.volume_db->rev ||
                        now[bi].volume_db == item.volume_db->value ||
                        server->set_bus_volume_db(item.bus, item.volume_db->value)) {
                        item.volume_db.reset();
                    }
                }
                if (item.mute) {
                    if (server->bus_field_revision(item.bus, Server::BusField::Mute) !=
                            item.mute->rev ||
                        now[bi].mute == item.mute->value ||
                        server->set_bus_mute(item.bus, item.mute->value)) {
                        item.mute.reset();
                    }
                }
                if (item.solo) {
                    if (server->bus_field_revision(item.bus, Server::BusField::Solo) !=
                            item.solo->rev ||
                        now[bi].solo == item.solo->value ||
                        server->set_bus_solo(item.bus, item.solo->value)) {
                        item.solo.reset();
                    }
                }
                if (item.bypass_effects) {
                    if (server->bus_field_revision(item.bus, Server::BusField::BypassEffects) !=
                            item.bypass_effects->rev ||
                        now[bi].bypass_effects == item.bypass_effects->value ||
                        server->set_bus_bypass_effects(item.bus, item.bypass_effects->value)) {
                        item.bypass_effects.reset();
                    }
                }
                std::erase_if(item.effects_enabled, [&](const PendingBusRestore::PendingEffect& e) {
                    if (e.effect < 0 ||
                        static_cast<std::size_t>(e.effect) >= now[bi].effects.size()) {
                        return true;
                    }
                    const auto ei = static_cast<std::size_t>(e.effect);
                    return server->bus_field_revision(item.bus, Server::BusField::EffectEnabled,
                                                      e.effect) != e.rev ||
                           now[bi].effects[ei].enabled == e.enabled ||
                           server->set_bus_effect_enabled(item.bus, e.effect, e.enabled);
                });
                return !item.volume_db && !item.mute && !item.solo && !item.bypass_effects &&
                       item.effects_enabled.empty();
            });
        }
    }

    void apply_settings() {
        const bool replace_server = !server || server->mix_rate() != settings.mix_rate;
        const bool reopen_output =
            replace_server || (applied_output_latency.has_value() &&
                               *applied_output_latency != settings.output_latency);
        if (reopen_output && server && output_binding.before_replace) {
            output_binding.before_replace();
        }
        if (replace_server) {
            server = std::make_unique<Server>(std::max(settings.mix_rate, 8000), speakers());
            ++server_replace_gen;
            for (auto& [key, player] : players) {
                player.voices.clear();
                player.pre_ended.clear();
                player.pending_changes.clear();
                player.pending_reload.reset();
                player.track_voice.reset();
            }
            track_streams.clear();
            for (auto& [key, video] : videos) {
                video.playback.reset();
                video.finished = false;
                video.pending_seek_serial = 0;
                video.pending_seek_position.reset();
            }
            carry = 0.0;
            pending_bus_restore.clear();
        }
        speaker_dirty = !server->set_speaker_mode(speakers());
        layout = {};
        layout_version = 0;
        layout_error.clear();
        server->set_input_enabled(settings.enable_input);
        channel_disable_dirty = !server->set_channel_disable(settings.channel_disable_threshold_db,
                                                             settings.channel_disable_time);
        history_dirty = !server->set_history_seconds(settings.history_seconds);
        default_layout_dirty = !server->set_layout(default_bus_layout());
        if (!default_layout_dirty) {
            pending_bus_restore.clear();
        }
        refresh_layout();
        if (!speaker_dirty && !history_dirty && !default_layout_dirty) {
            reset_history();
        }
        server->set_bus_listener(
            settings.history_seconds > 0
                ? Server::BusListener([this](int bus, int channel, std::span<const Frame> frames) {
                      if (bus >= 0 && static_cast<std::size_t>(bus) < history.size() &&
                          channel >= 0 &&
                          static_cast<std::size_t>(channel) <
                              history[static_cast<std::size_t>(bus)].size()) {
                          history[static_cast<std::size_t>(bus)][static_cast<std::size_t>(channel)]
                              .push(frames, Server::kMixStep);
                      }
                  })
                : Server::BusListener{});
        applied_output_latency = settings.output_latency;
        if (reopen_output && output_binding.after_replace) {
            output_binding.after_replace(*server);
        }
    }

    void drain_history() const {
        if (settings.history_seconds <= 0.0 || !server || !server->real_time()) {
            return;
        }
        std::array<Frame, static_cast<std::size_t>(kMaxChannels) * Server::kMixStep> block{};
        for (std::size_t b = 0; b < history.size(); ++b) {
            for (;;) {
                const Server::HistoryBlockResult res =
                    server->drain_bus_history_block(static_cast<int>(b), block);
                if (res.gap) {
                    for (History& ch : history[b]) {
                        ch.next = 0;
                        ch.filled = 0;
                    }
                }
                if (res.frames == 0 || res.channels <= 0) {
                    break;
                }
                const auto ch_count = std::min<std::size_t>(static_cast<std::size_t>(res.channels),
                                                            history[b].size());
                for (std::size_t ch = 0; ch < ch_count; ++ch) {
                    const Frame* src =
                        block.data() + (ch * static_cast<std::size_t>(Server::kMixStep));
                    history[b][ch].push(std::span<const Frame>(src, res.frames), 0);
                }
            }
        }
    }

    void refresh_layout() {
        if (settings.bus_layout.empty()) {
            return;
        }
        if (!layout) {
            auto loaded = assets->load<BusLayout>(settings.bus_layout);
            if (!loaded) {
                if (layout_error != loaded.error().message) {
                    layout_error = loaded.error().message;
                    log::warn("the bus layout can't load; playing through Master alone",
                              {{"path", settings.bus_layout}, {"error", layout_error}});
                }
                return;
            }
            layout = std::move(loaded).value();
            layout_error.clear();
        }
        if (layout.version() != layout_version) {
            if (server->set_layout(*layout)) {
                layout_version = layout.version();
                default_layout_dirty = false;
                pending_bus_restore.clear();
                reset_history();
            }
        }
    }

    std::shared_ptr<const Stream>
    stream_for(const std::string& path, std::string& error,
               std::map<std::string, LoadedStream, std::less<>>& in) const {
        const auto found = in.find(path);
        if (found != in.end() && !found->second.stale()) {
            return found->second.stream;
        }
        auto loaded = load_stream(*assets, path);
        if (!loaded) {
            error = loaded.error().message;
            return found != in.end() ? found->second.stream : nullptr;
        }
        auto& entry = in[path];
        entry = std::move(loaded).value();
        return entry.stream;
    }
    std::shared_ptr<const Stream> stream_for(const std::string& path, std::string& error) {
        return stream_for(path, error, streams);
    }
};

void discard_voice(Server& server, PlayerState& player, Server::PlaybackId id) {
    server.stop(id);
    server.discard_clip_changes(id);
    std::erase_if(player.pending_changes, [id](const auto& entry) { return entry.first == id; });
    std::erase(player.pre_ended, id);
}

void clear_pending_reload(State& state, PlayerState& player) {
    if (!player.pending_reload) {
        return;
    }
    const PlayerState::PendingReload pending = std::move(*player.pending_reload);
    player.pending_reload.reset();
    if (pending.server_gen == state.server_replace_gen && pending.candidate_id != 0 &&
        state.server != nullptr) {
        state.server->stop(pending.candidate_id);
        state.server->discard_clip_changes(pending.candidate_id);
    }
}

void stop_all(State& state, PlayerState& player) {
    clear_pending_reload(state, player);
    for (const Server::PlaybackId id : player.voices) {
        state.server->stop(id);
        state.server->discard_clip_changes(id);
    }
    player.voices.clear();
    player.pending_changes.clear();
    player.pre_ended.clear();
}

void drain_player_clips(Server& server, PlayerState& player) {
    std::vector<ClipChange> buf;
    for (const Server::PlaybackId id : player.voices) {
        buf.clear();
        server.take_clip_changes(id, buf);
        for (ClipChange& change : buf) {
            player.pending_changes.emplace_back(id, std::move(change));
        }
    }
}

using Handle = std::shared_ptr<State>;

State* state_of(world::World& world) {
    auto* found = world.ecs().ctx().find<Handle>();
    return found != nullptr ? found->get() : nullptr;
}

const State* state_of(const world::World& world) {
    const auto* found = world.ecs().ctx().find<Handle>();
    return found != nullptr ? found->get() : nullptr;
}

std::string key_of(const world::World& world, std::string_view kind, entt::entity entity) {
    const std::string_view id = world.id_of(entity);
    return std::string(kind) + "/" +
           (id.empty() ? "#" + std::to_string(entt::to_integral(entity)) : std::string(id));
}

std::uint32_t seed_of(std::string_view key, std::uint32_t plays) {
    std::uint32_t h = 2166136261U;
    for (const char c : key) {
        h = (h ^ static_cast<unsigned char>(c)) * 16777619U;
    }
    h ^= plays * 0x9E3779B9U;
    h ^= h >> 16U;
    h *= 0x7feb352dU;
    h ^= h >> 15U;
    return h;
}

template <typename T>
PolyphonicPlayback* track_voice(State& state, PlayerState& player, const T& component,
                                std::string_view key, int polyphony) {
    polyphony = std::clamp(polyphony, 1, 128);
    if (player.track_voice) {
        Playback* playback = state.server->playback(*player.track_voice);
        PolyphonicPlayback* voice = playback != nullptr ? playback->polyphonic() : nullptr;
        if (voice != nullptr && (voice->polyphony() == polyphony || voice->streams_playing() > 0)) {
            return voice;
        }
    }
    const bool had_old_track = player.track_voice.has_value();
    const Server::PlaybackId old_track_id = player.track_voice.value_or(0);
    if (player.track_stream == nullptr || player.track_polyphony != polyphony) {
        StreamFile settings;
        settings.kind = StreamFile::Kind::Polyphonic;
        settings.polyphony = polyphony;
        player.track_polyphony = polyphony;
        player.track_stream = polyphonic_stream(settings);
    }
    auto playback =
        player.track_stream->instantiate(state.server->mix_rate(), seed_of(key, ++player.plays));
    const Server::PlaybackId id = state.server->start(
        std::move(playback), player.bus, player.volume, 0.0, player.pitch, component.stream_paused);
    if (id == 0) {
        if (had_old_track) {
            if (Playback* old_pb = state.server->playback(old_track_id); old_pb != nullptr) {
                return old_pb->polyphonic();
            }
        }
        return nullptr;
    }
    if (had_old_track) {
        state.server->stop(old_track_id);
        state.server->discard_clip_changes(old_track_id);
    }
    state.server->set_bus_volumes(id, player.mix);
    if (player.highshelf != 0.0F) {
        state.server->set_highshelf(id, player.highshelf, player.cutoff_hz);
    }
    player.track_voice = id;
    Playback* started = state.server->playback(id);
    return started != nullptr ? started->polyphonic() : nullptr;
}

template <typename T>
void track_request(State& state, PlayerState& player, const T& component, std::string_view key,
                   const Request& request) {
    if (!request.play || request.stream.empty()) {
        const auto found = state.track_streams.find(request.track);
        if (found == state.track_streams.end() || !player.track_voice) {
            return;
        }
        Playback* playback = state.server->playback(*player.track_voice);
        PolyphonicPlayback* polyphonic = playback != nullptr ? playback->polyphonic() : nullptr;
        if (polyphonic == nullptr) {
            return;
        }
        if (!request.play) {
            polyphonic->stop_stream(found->second.stream);
            state.track_streams.erase(found);
        } else {
            polyphonic->set_stream_volume(found->second.stream, request.volume_db);
        }
        return;
    }
    std::string error;
    std::shared_ptr<const Stream> stream = state.stream_for(request.stream, error, state.played);
    if (stream == nullptr) {
        log::warn("an audio track's stream can't load",
                  {{"player", std::string(key)}, {"stream", request.stream}, {"error", error}});
        return;
    }
    PolyphonicPlayback* polyphonic = track_voice(state, player, component, key, request.polyphony);
    if (polyphonic == nullptr) {
        return;
    }
    const PolyphonicPlayback::StreamId id = polyphonic->play_stream(
        std::move(stream), request.from_seconds, request.volume_db, request.pitch_scale);
    if (id == PolyphonicPlayback::kInvalidId) {
        log::warn("an audio player is playing as many audio tracks' streams as it can",
                  {{"player", std::string(key)}, {"polyphony", polyphonic->polyphony()}});
        return;
    }
    state.track_streams[request.track] = {std::string(key), id};
}

struct Listener {
    bool found = false;
    Vec2 position;
    float rotation = 0.0F;
    world::Affine2D canvas;
    Vec2 scale{1.0F, 1.0F};
};

Listener find_listener(const world::World& world, const world::Tree2D& tree, Vec2 screen) {
    Listener listener;
    if (const world::CameraView view = world::camera_view(world, tree, screen);
        view.camera != entt::null) {
        listener.canvas = view.canvas;
        listener.scale = world::parts(view.canvas).scale;
    }
    std::string best;
    const auto& ecs = world.ecs();
    for (const entt::entity entity : ecs.view<world::Listener2D>()) {
        if (!ecs.get<world::Listener2D>(entity).current) {
            continue;
        }
        const std::string key = key_of(world, "", entity);
        if (listener.found && key >= best) {
            continue;
        }
        best = key;
        listener.found = true;
        const world::Transform2D placed = tree.global(entity);
        listener.position = placed.position;
        listener.rotation = placed.rotation;
    }
    return listener;
}

Frame volume_2d(const world::SoundPlayer2D& player, Vec2 global_pos, const Listener& listener,
                Vec2 screen_size, float global_panning_strength) {
    Vec2 listener_in_global;
    Vec2 relative_to_listener;
    if (listener.found) {
        listener_in_global = listener.position;
        const Vec2 d{global_pos.x - listener.position.x, global_pos.y - listener.position.y};
        const Vec2 cs = cos_sin(-listener.rotation);
        relative_to_listener = {d.x * cs.x - d.y * cs.y, d.x * cs.y + d.y * cs.x};
        relative_to_listener = {relative_to_listener.x * listener.scale.x,
                                relative_to_listener.y * listener.scale.y};
    } else {
        const Vec2 middle{screen_size.x * 0.5F, screen_size.y * 0.5F};
        listener_in_global = listener.canvas.inverse().apply(middle);
        const Vec2 on_screen = listener.canvas.apply(global_pos);
        relative_to_listener = {on_screen.x - middle.x, on_screen.y - middle.y};
    }
    const float dx = global_pos.x - listener_in_global.x;
    const float dy = global_pos.y - listener_in_global.y;
    const float dist = std::sqrt(dx * dx + dy * dy);
    const float max_distance = std::max(player.max_distance, 0.01F);
    if (dist > max_distance) {
        return {};
    }
    float multiplier = std::pow(1.0F - dist / max_distance, player.attenuation);
    multiplier *= db_to_linear(player.volume_db);
    float pan = screen_size.x > 0.0F ? relative_to_listener.x / screen_size.x : 0.0F;
    pan = std::clamp(pan, -1.0F, 1.0F);
    pan *= player.panning_strength * global_panning_strength * 0.5F;
    pan = static_cast<float>(std::clamp(pan + 0.5, 0.0, 1.0));
    const auto l = static_cast<float>(1.0 - pan);
    const float r = pan;
    return {l * multiplier, r * multiplier};
}

struct ListenerSpot {
    bool found = false;
    entt::entity entity = entt::null;
    world::Affine3D transform;
    Vec3 velocity;
};

struct Hearing {
    const world::Tree2D* tree2d = nullptr;
    Listener listener2d;
    Vec2 screen;
    const world::Tree3D* tree3d = nullptr;
    ListenerSpot listener3d;
    bool areas3d = false;
    double tick_seconds = 0.0;
};

ListenerSpot find_listener_3d(const State& state, const world::World& world,
                              const world::Tree3D& tree, double tick_seconds) {
    const auto& ecs = world.ecs();
    std::vector<std::pair<std::string, entt::entity>> listeners;
    for (const entt::entity entity : ecs.view<world::Listener3D>()) {
        listeners.emplace_back(key_of(world, "", entity), entity);
    }
    std::ranges::sort(listeners);
    entt::entity node = entt::null;
    for (const auto& [key, entity] : listeners) {
        if (ecs.get<world::Listener3D>(entity).current) {
            node = entity;
            break;
        }
    }
    if (node == entt::null && !listeners.empty()) {
        node = listeners.front().second;
    }
    std::string_view kind = "Listener3D";
    if (node == entt::null) {
        node = world::current_camera(world, tree);
        kind = "Camera3D";
    }
    ListenerSpot listener;
    if (node == entt::null) {
        return listener;
    }
    listener.found = true;
    listener.entity = node;
    listener.transform = tree.global(node);
    if (const auto tracker = state.trackers.find(key_of(world, kind, node));
        tracker != state.trackers.end()) {
        listener.velocity = tracker->second.velocity(state.ticks, tick_seconds);
    }
    return listener;
}

template <typename T>
void track(State& state, const world::World& world, const world::Tree3D& tree,
           std::string_view kind) {
    const auto& ecs = world.ecs();
    for (const entt::entity entity : ecs.view<T>()) {
        const std::string& mode = ecs.get<T>(entity).doppler_tracking;
        if (mode != "idle_step" && mode != "physics_step") {
            continue;
        }
        const world::Affine3D global = tree.global(entity);
        auto [found, added] = state.trackers.try_emplace(key_of(world, kind, entity));
        VelocityTracker& tracker = found->second;
        tracker.seen = true;
        if (added || tracker.mode != mode) {
            tracker.mode = mode;
            tracker.reset(global.origin, state.ticks);
        } else if (!(global == tracker.transform)) {
            tracker.update(global.origin, state.ticks);
        }
        tracker.transform = global;
    }
}

std::string known_bus(const Server& server, const std::string& name) {
    return server.bus_index(name) >= 0 ? name : std::string("Master");
}

float dot3(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

float length3(Vec3 v) {
    return std::sqrt(dot3(v, v));
}

Vec3 unit(Vec3 v) {
    const float length_sq = dot3(v, v);
    if (length_sq == 0.0F) {
        return {};
    }
    const float length = std::sqrt(length_sq);
    return {v.x / length, v.y / length, v.z / length};
}

Frame scaled(Frame frame, float s) {
    return {frame.left * s, frame.right * s};
}

Frame lerp(Frame a, Frame b, float t) {
    return {a.left + (t * (b.left - a.left)), a.right + (t * (b.right - a.right))};
}

float attenuation_db(const world::SoundPlayer3D& player, float distance) {
    constexpr double kCmpEpsilon = 0.00001;
    const auto to_db = [](double linear) {
        return std::log(linear) * 8.6858896380650365530225783783321;
    };
    float att = 0.0F;
    if (player.attenuation_model == "inverse_distance") {
        att =
            static_cast<float>(to_db(1.0 / ((distance / player.reference_distance) + kCmpEpsilon)));
    } else if (player.attenuation_model == "inverse_square_distance") {
        float d = distance / player.reference_distance;
        d *= d;
        att = static_cast<float>(to_db(1.0 / (d + kCmpEpsilon)));
    } else if (player.attenuation_model == "logarithmic") {
        att = static_cast<float>(-20 *
                                 std::log((distance / player.reference_distance) + kCmpEpsilon));
    }
    att += player.volume_db;
    if (att > player.max_volume_db) {
        att = player.max_volume_db;
    }
    return att;
}

Frame output_vol_stereo(Vec3 source_dir, float panning_strength) {
    const double flatrad = std::sqrt(
        static_cast<double>((source_dir.x * source_dir.x) + (source_dir.z * source_dir.z)));
    const double g = std::clamp((1.0 - panning_strength) * (1.0 - panning_strength), 0.0, 1.0);
    const double f = (1.0 - g) / (1.0 + g);
    const double cosx = std::clamp(source_dir.x / (flatrad == 0.0 ? 1.0 : flatrad), -1.0, 1.0);
    const double fcosx = cosx * f;
    return {static_cast<float>(std::sqrt((-fcosx + 1.0) / 2.0)),
            static_cast<float>(std::sqrt((fcosx + 1.0) / 2.0))};
}

Volumes output_vol(Vec3 source_dir, float tightness, SpeakerMode speakers) {
    const std::array<Vec3, 7> directions{unit({-1.0F, 0.0F, -1.0F}), unit({1.0F, 0.0F, -1.0F}),
                                         unit({0.0F, 0.0F, -1.0F}),  unit({-1.0F, 0.0F, 1.0F}),
                                         unit({1.0F, 0.0F, 1.0F}),   unit({-1.0F, 0.0F, 0.0F}),
                                         unit({1.0F, 0.0F, 0.0F})};
    std::size_t speaker_count = 2;
    if (speakers == SpeakerMode::Surround31) {
        speaker_count = 3;
    } else if (speakers == SpeakerMode::Surround51) {
        speaker_count = 5;
    } else if (speakers == SpeakerMode::Surround71) {
        speaker_count = 7;
    }
    std::array<float, 7> effective_number_of_speakers{};
    for (std::size_t i = 0; i < speaker_count; ++i) {
        for (std::size_t j = 0; j < speaker_count; ++j) {
            effective_number_of_speakers.at(i) =
                static_cast<float>(effective_number_of_speakers.at(i) +
                                   (0.5 * (1.0 + dot3(directions.at(i), directions.at(j)))));
        }
    }
    std::array<float, 7> squared_gains{};
    float sum_squared_gains = 0.0F;
    for (std::size_t i = 0; i < speaker_count; ++i) {
        const auto initial_gain =
            static_cast<float>(0.5 * std::pow(1.0 + dot3(directions.at(i), source_dir), tightness) /
                               effective_number_of_speakers.at(i));
        squared_gains.at(i) = initial_gain * initial_gain;
        sum_squared_gains += squared_gains.at(i);
    }
    std::array<float, 7> volumes{};
    for (std::size_t i = 0; i < speaker_count; ++i) {
        volumes.at(i) = std::sqrt(squared_gains.at(i) / sum_squared_gains);
    }
    Volumes output{};
    output[0] = {volumes[0], volumes[1]};
    if (speaker_count >= 3) {
        output[1] = {volumes[2], 1.0F};
    }
    if (speaker_count >= 5) {
        output[2] = {volumes[3], volumes[4]};
    }
    if (speaker_count >= 7) {
        output[3] = {volumes[5], volumes[6]};
    }
    return output;
}

Volumes scaled(const Volumes& volumes, float s) {
    Volumes out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out.at(i) = scaled(volumes.at(i), s);
    }
    return out;
}

Volumes reverb_vol(const world::SoundPlayer3D& player, const world::Zone3D& area,
                   Vec3 listener_area_pos, const Volumes& direct_path_vol, int channel_count) {
    const float uniformity = area.reverb_bus_uniformity;
    const float area_send = area.reverb_bus_amount;
    if (uniformity <= 0.0F) {
        return scaled(direct_path_vol, area_send);
    }
    const auto channels = static_cast<std::size_t>(std::clamp(channel_count, 1, kMaxChannels));
    const float distance = length3(listener_area_pos);
    const float attenuation = db_to_linear(attenuation_db(player, distance));
    constexpr std::array<float, kMaxChannels> kCenterVal{0.5F, 0.25F, 0.16666F, 0.125F};
    const Frame center_frame{kCenterVal.at(channels - 1), kCenterVal.at(channels - 1)};
    Volumes reverb{};
    if (attenuation < 1.0F) {
        Vec3 rev_pos = listener_area_pos;
        rev_pos.y = 0;
        rev_pos = unit(rev_pos);
        const auto c = static_cast<float>((rev_pos.x * 0.5) + 0.5);
        reverb[0] = {1.0F - c, c};
        if (channels >= 3) {
            const auto xl =
                static_cast<float>((dot3(unit({-1.0F, 0.0F, -1.0F}), rev_pos) * 0.5) + 0.5);
            const auto xr =
                static_cast<float>((dot3(unit({1.0F, 0.0F, -1.0F}), rev_pos) * 0.5) + 0.5);
            reverb[1] = {xl, xr};
            reverb[2] = {1.0F - xr, 1.0F - xl};
        }
        if (channels >= 4) {
            reverb[3] = {1.0F - c, c};
        }
        for (std::size_t i = 0; i < channels; ++i) {
            reverb.at(i) = lerp(reverb.at(i), center_frame, attenuation);
        }
    } else {
        for (std::size_t i = 0; i < channels; ++i) {
            reverb.at(i) = center_frame;
        }
    }
    for (std::size_t i = 0; i < channels; ++i) {
        reverb.at(i) = scaled(
            lerp(direct_path_vol.at(i), scaled(reverb.at(i), attenuation), uniformity), area_send);
    }
    return reverb;
}

entt::entity overriding_area(world::World& world, const world::SoundPlayer3D& player,
                             Vec3 position) {
    constexpr std::size_t kMaxIntersectAreas = 32;
    const physics3d::QueryFilter filter{.collision_mask = player.zone_mask,
                                        .collide_with_bodies = false,
                                        .collide_with_areas = true,
                                        .exclude = {}};
    for (const entt::entity found :
         physics3d::overlap_point(world, position, filter, kMaxIntersectAreas)) {
        const auto* area = world.ecs().try_get<world::Zone3D>(found);
        if (area != nullptr && (area->bus_override || area->reverb_bus_enabled)) {
            return found;
        }
    }
    return entt::null;
}

float pitch_of(float pitch_scale) {
    return pitch_scale > 0.0F ? pitch_scale : 1.0F;
}

void place(State& state, world::World& /*world*/, const Hearing& /*hearing*/,
           const world::SoundPlayer& player, entt::entity /*entity*/, PlayerState& out) {
    const float volume = db_to_linear(player.volume_db);
    out.bus = player.bus;
    out.volume = {};
    const Frame both{volume, volume};
    if (state.server->speaker_mode() == SpeakerMode::Stereo || player.mix_target == "stereo") {
        out.volume[0] = both;
    } else if (player.mix_target == "surround") {
        out.volume = {both, both, both, both};
    } else if (player.mix_target == "center") {
        out.volume[1] = both;
    }
    out.mix.assign(1, {out.bus, out.volume});
    out.pitch = pitch_of(player.pitch);
}

void place(State& state, world::World& world, const Hearing& hearing,
           const world::SoundPlayer2D& player, entt::entity entity, PlayerState& out) {
    const Vec2 position = hearing.tree2d->global(entity).position;
    out.volume = {volume_2d(player, position, hearing.listener2d, hearing.screen,
                            state.settings.panning_strength_2d)};
    out.bus = player.bus;
    if (player.zone_mask != 0) {
        constexpr std::size_t kMaxIntersectAreas = 32;
        const physics2d::QueryFilter filter{.collision_mask = player.zone_mask,
                                            .collide_with_bodies = false,
                                            .collide_with_areas = true,
                                            .exclude = {}};
        for (const entt::entity found :
             physics2d::overlap_point(world, position, filter, kMaxIntersectAreas)) {
            const auto* area = world.ecs().try_get<world::Zone2D>(found);
            if (area != nullptr && area->bus_override) {
                out.bus = area->audio_bus_name;
                break;
            }
        }
    }
    out.mix.assign(1, {out.bus, out.volume});
    out.pitch = pitch_of(player.pitch);
}

float occlusion_of(world::World& world, const Hearing& hearing, const world::SoundPlayer3D& player,
                   entt::entity entity, float was) {
    physics3d::QueryFilter filter;
    filter.collision_mask = player.occlusion_mask;
    for (const entt::entity start : {entity, hearing.listener3d.entity}) {
        for (entt::entity node = start; node != entt::null; node = hearing.tree3d->parent(node)) {
            filter.exclude.push_back(node);
        }
    }
    const Vec3 from = hearing.listener3d.transform.origin;
    const Vec3 to = hearing.tree3d->global(entity).origin;
    const float blocked =
        player.occlusion_mask != 0 && physics3d::raycast(world, from, to, filter) ? 1.0F : 0.0F;
    if (player.occlusion_fade_seconds <= 0.0F) {
        return blocked;
    }
    const auto step = static_cast<float>(hearing.tick_seconds / player.occlusion_fade_seconds);
    return blocked > was ? std::min(blocked, was + step) : std::max(blocked, was - step);
}

void place(State& state, world::World& world, const Hearing& hearing,
           const world::SoundPlayer3D& player, entt::entity entity, PlayerState& out) {
    const float pitch_scale = pitch_of(player.pitch);
    if (!out.known) {
        out.pitch = pitch_scale;
    }
    const world::Affine3D global = hearing.tree3d->global(entity);
    const Vec3 global_pos = global.origin;
    const entt::entity area_entity = hearing.areas3d && player.zone_mask != 0
                                         ? overriding_area(world, player, global_pos)
                                         : entt::entity{entt::null};
    const world::Zone3D* area =
        area_entity != entt::null ? &world.ecs().get<world::Zone3D>(area_entity) : nullptr;
    out.bus = area != nullptr && area->bus_override && !area->reverb_bus_enabled
                  ? known_bus(*state.server, area->audio_bus_name)
                  : player.bus;
    out.volume = {};
    out.mix.clear();
    const ListenerSpot& listener = hearing.listener3d;
    if (!listener.found) {
        out.pitch = pitch_scale;
        return;
    }
    const world::Affine3D listener_basis = world::orthonormalized(listener.transform);
    const Vec3 local_pos = listener_basis.inverse().apply(global_pos);
    const float dist = length3(local_pos);

    Vec3 listener_area_pos;
    const bool uniform_reverb =
        area != nullptr && area->reverb_bus_enabled && area->reverb_bus_uniformity > 0.0F;
    if (uniform_reverb) {
        const Vec3 area_sound_pos =
            physics3d::closest_point(world, area_entity, listener.transform.origin)
                .value_or(listener.transform.origin);
        listener_area_pos = listener.transform.inverse().apply(area_sound_pos);
    }
    if (player.max_distance > 0.0F) {
        float total_max = player.max_distance;
        if (uniform_reverb) {
            total_max = std::max(total_max, length3(listener_area_pos));
        }
        if (dist > total_max || total_max > player.max_distance) {
            return;
        }
    }

    float multiplier = db_to_linear(attenuation_db(player, dist));
    if (player.max_distance > 0.0F) {
        multiplier =
            static_cast<float>(multiplier * std::max(0.0, 1.0 - (dist / player.max_distance)));
    }
    auto db_att = static_cast<float>((1.0 - std::min(1.0F, multiplier)) *
                                     static_cast<double>(player.attenuation_filter_db));
    if (player.emission_angle_enabled) {
        const Vec3 listener_to_pos = global_pos - listener.transform.origin;
        const float c = dot3(unit(listener_to_pos), unit(global.z));
        const float angle = std::acos(std::clamp(c, -1.0F, 1.0F)) * 57.29577951308232F;
        if (angle > player.emission_angle_degrees) {
            db_att -= -player.emission_angle_filter_attenuation_db;
        }
    }
    if (player.occlusion_enabled) {
        out.occlusion = occlusion_of(world, hearing, player, entity, out.occlusion);
        multiplier *= db_to_linear(out.occlusion * player.occlusion_volume_db);
        db_att += out.occlusion * player.occlusion_filter_db;
    } else {
        out.occlusion = 0.0F;
    }
    out.highshelf = db_to_linear(db_att);
    out.cutoff_hz = player.attenuation_filter_cutoff_hz;

    Volumes output{};
    const SpeakerMode speakers = state.server->speaker_mode();
    if (speakers == SpeakerMode::Stereo) {
        output[0] = output_vol_stereo(local_pos,
                                      state.settings.panning_strength_3d * player.panning_strength);
    } else {
        float tightness = state.settings.panning_strength_3d * 2.0F;
        tightness *= player.panning_strength;
        output = output_vol(unit(local_pos), tightness, speakers);
    }
    output = scaled(output, multiplier);
    out.volume = output;
    const auto set_bus = [&](const std::string& bus, const Volumes& volume) {
        const auto found = std::ranges::find(out.mix, bus, &BusVolume::bus);
        if (found != out.mix.end()) {
            found->volume = volume;
        } else {
            out.mix.push_back({bus, volume});
        }
    };
    if (area != nullptr) {
        if (area->bus_override) {
            set_bus(known_bus(*state.server, area->audio_bus_name), output);
        }
        if (area->reverb_bus_enabled) {
            set_bus(known_bus(*state.server, area->reverb_bus_name),
                    reverb_vol(player, *area, listener_area_pos, output,
                               state.server->channel_count()));
        }
    } else {
        set_bus(player.bus, output);
    }

    out.pitch = pitch_scale;
    if (player.doppler_tracking != "disabled") {
        const auto tracker = state.trackers.find(key_of(world, kPlayer3D, entity));
        const Vec3 linear_velocity =
            tracker != state.trackers.end()
                ? tracker->second.velocity(state.ticks, hearing.tick_seconds)
                : Vec3{};
        const Vec3 relative = linear_velocity - listener.velocity;
        const Vec3 local_velocity{dot3(listener_basis.x, relative),
                                  dot3(listener_basis.y, relative),
                                  dot3(listener_basis.z, relative)};
        if (!(local_velocity == Vec3{})) {
            const float approaching = dot3(unit(local_pos), unit(local_velocity));
            const float velocity = length3(local_velocity);
            constexpr float kSpeedOfSound = 343.0F;
            const float doppler_pitch_scale =
                pitch_scale * kSpeedOfSound / (kSpeedOfSound + (velocity * approaching));
            out.pitch = std::clamp(doppler_pitch_scale, 1 / 8.0F, 8.0F);
        }
    }
}

template <typename T>
bool start_voice(State& state, PlayerState& player, const T& component, std::string_view key,
                 double from_seconds) {
    if (component.stream.empty()) {
        player.error.clear();
        return false;
    }
    std::string error;
    const std::shared_ptr<const Stream> stream = state.stream_for(component.stream, error);
    if (error != player.error && !error.empty()) {
        log::warn("an audio player's stream can't load",
                  {{"player", std::string(key)}, {"error", error}});
    }
    player.error = error;
    if (stream == nullptr) {
        return false;
    }
    auto playback = stream->instantiate(state.server->mix_rate(), seed_of(key, ++player.plays));
    for (const auto& [name, value] : component.parameters) {
        playback->set_parameter(name, value);
    }
    const Server::PlaybackId id =
        state.server->start(std::move(playback), player.bus, player.volume,
                            std::max(from_seconds, 0.0), player.pitch, component.stream_paused);
    if (id == 0) {
        return false;
    }
    if (const auto loaded = state.streams.find(component.stream); loaded != state.streams.end()) {
        player.stream_versions = loaded->second.versions;
    } else {
        player.stream_versions.clear();
    }
    state.server->retain_clip_changes(id);
    clear_pending_reload(state, player);
    if (stream->is_monophonic()) {
        stop_all(state, player);
    }
    if (player.highshelf != 0.0F) {
        state.server->set_highshelf(id, player.highshelf, player.cutoff_hz);
    }
    player.voices.push_back(id);
    while (player.voices.size() > static_cast<std::size_t>(std::max(component.max_polyphony, 1))) {
        discard_voice(*state.server, player, player.voices.front());
        player.voices.erase(player.voices.begin());
    }
    return true;
}

template <typename T>
void play_on(State& state, PlayerState& player, const T& component, std::string_view key,
             const Request& request) {
    if (player.voices.empty()) {
        start_voice(state, player, component, key, 0.0);
    }
    Playback* playback =
        player.voices.empty() ? nullptr : state.server->playback(player.voices.back());
    PolyphonicPlayback* polyphonic = playback != nullptr ? playback->polyphonic() : nullptr;
    if (polyphonic == nullptr) {
        log::warn("an audio player's stream isn't polyphonic, so it can't play another stream",
                  {{"player", std::string(key)}, {"stream", request.stream}});
        return;
    }
    std::string error;
    std::shared_ptr<const Stream> stream = state.stream_for(request.stream, error, state.played);
    if (stream == nullptr) {
        log::warn("a stream to play on a polyphonic player can't load",
                  {{"player", std::string(key)}, {"stream", request.stream}, {"error", error}});
        return;
    }
    if (polyphonic->play_stream(std::move(stream), request.from_seconds, request.volume_db,
                                request.pitch_scale) == PolyphonicPlayback::kInvalidId) {
        log::warn("a polyphonic player is playing as many streams as it can",
                  {{"player", std::string(key)}, {"polyphony", polyphonic->polyphony()}});
    }
}

template <typename T>
void reconcile(State& state, world::World& world, const Hearing& hearing, std::string_view kind,
               const std::map<std::string, std::vector<Request>>& requests) {
    auto& ecs = world.ecs();
    for (const entt::entity entity : ecs.view<T>()) {
        T& component = ecs.get<T>(entity);
        const std::string key = key_of(world, kind, entity);
        PlayerState& player = state.players[key];
        player.kind = kind;
        player.id = world.id_of(entity);
        player.entity = entity;
        player.seen = true;
        place(state, world, hearing, component, entity, player);

        const auto asked = requests.find(key);
        const bool own_asked =
            asked != requests.end() &&
            std::ranges::any_of(asked->second, [](const Request& r) { return r.track == 0; });
        const bool own_play_or_stop =
            asked != requests.end() && std::ranges::any_of(asked->second, [](const Request& r) {
                return r.track == 0 && r.stream.empty();
            });
        bool created_pending_reload = false;

        if (player.pending_reload &&
            (own_play_or_stop || player.pending_reload->server_gen != state.server_replace_gen ||
             player.pending_reload->originating_path != player.stream_path ||
             player.pending_reload->originating_path != component.stream || !component.playing ||
             player.voices.empty() ||
             std::ranges::find(player.voices, player.pending_reload->prior_voice_id) ==
                 player.voices.end())) {
            clear_pending_reload(state, player);
        }
        bool play_now = false;
        bool stream_swap_pending = false;
        if (!player.known) {
            player.known = true;
            player.stream_path = component.stream;
            player.paused = component.stream_paused;
            play_now = component.autoplay || component.playing;
        } else if (component.stream != player.stream_path) {
            if (own_asked) {
                stream_swap_pending = true;
                play_now = false;
            } else if (!own_play_or_stop && component.playing && !component.stream.empty() &&
                       !player.voices.empty()) {
                std::string next_error;
                const std::shared_ptr<const Stream> next_stream =
                    state.stream_for(component.stream, next_error);
                if (next_stream != nullptr) {
                    const std::string prev_stream = player.stream_path;
                    player.stream_path = component.stream;
                    player.error.clear();
                    auto old_voices = player.voices;
                    if (start_voice(state, player, component, key, 0.0)) {
                        clear_pending_reload(state, player);
                        for (const Server::PlaybackId old_id : old_voices) {
                            if (old_id != player.voices.back()) {
                                discard_voice(*state.server, player, old_id);
                                std::erase(player.voices, old_id);
                            }
                        }
                    } else {
                        player.stream_path = prev_stream;
                    }
                    play_now = false;
                } else {
                    stop_all(state, player);
                    player.stream_path = component.stream;
                    player.error.clear();
                    play_now = component.playing;
                }
            } else {
                stop_all(state, player);
                player.stream_path = component.stream;
                player.error.clear();
                play_now = component.playing;
            }
        } else if (component.playing != player.playing) {
            if (component.playing) {
                play_now = true;
            } else {
                stop_all(state, player);
            }
        } else if (!own_play_or_stop && component.playing && !component.stream.empty() &&
                   !player.voices.empty()) {
            auto commit_reload = [&](Server::PlaybackId candidate_id,
                                     std::optional<LoadedStream> candidate_loaded,
                                     std::vector<std::uint64_t> candidate_versions) {
                if (candidate_loaded) {
                    state.streams[player.stream_path] = std::move(*candidate_loaded);
                }
                player.stream_versions = std::move(candidate_versions);
                state.server->retain_clip_changes(candidate_id);
                state.server->set_paused(candidate_id, component.stream_paused);
                if (player.highshelf != 0.0F) {
                    state.server->set_highshelf(candidate_id, player.highshelf, player.cutoff_hz);
                }
                auto old_voices = player.voices;
                player.voices.clear();
                player.voices.push_back(candidate_id);
                for (const Server::PlaybackId old_id : old_voices) {
                    discard_voice(*state.server, player, old_id);
                }
                player.error.clear();
            };
            auto reject_reload = [&](Server::PlaybackId candidate_id,
                                     std::string_view reason =
                                         "the reloaded stream could not be opened") {
                if (candidate_id != 0) {
                    state.server->stop(candidate_id);
                    state.server->discard_clip_changes(candidate_id);
                }
                if (reason != player.error) {
                    player.error = std::string(reason);
                    log::warn("an audio player's stream failed to reload",
                              {{"player", std::string(key)}, {"error", std::string(reason)}});
                }
            };
            if (player.pending_reload) {
                const auto cached_now = state.streams.find(player.stream_path);
                const bool loaded_stale = player.pending_reload->loaded.has_value() &&
                                          player.pending_reload->loaded->stale();
                const bool cached_moved =
                    !player.pending_reload->loaded.has_value() &&
                    (cached_now == state.streams.end() || cached_now->second.stale() ||
                     cached_now->second.versions != player.pending_reload->versions);
                if (player.pending_reload->server_gen != state.server_replace_gen ||
                    player.pending_reload->originating_path != player.stream_path ||
                    std::ranges::find(player.voices, player.pending_reload->prior_voice_id) ==
                        player.voices.end() ||
                    loaded_stale || cached_moved) {
                    clear_pending_reload(state, player);
                } else {
                    Playback* pending_pb =
                        state.server->playback(player.pending_reload->candidate_id);
                    if (pending_pb == nullptr || pending_pb->is_failed()) {
                        const Server::PlaybackId failed_id = player.pending_reload->candidate_id;
                        player.pending_reload.reset();
                        reject_reload(failed_id);
                    } else if (pending_pb->is_ready()) {
                        PlayerState::PendingReload ready = std::move(*player.pending_reload);
                        player.pending_reload.reset();
                        commit_reload(ready.candidate_id, std::move(ready.loaded),
                                      std::move(ready.versions));
                    }
                }
            }
            const auto cached = state.streams.find(player.stream_path);
            const bool cache_stale = cached != state.streams.end() && cached->second.stale();
            const bool version_drift =
                cached != state.streams.end() && cached->second.versions != player.stream_versions;
            if (!player.pending_reload && (cache_stale || version_drift)) {
                std::string reload_error;
                std::optional<LoadedStream> candidate_loaded;
                std::shared_ptr<const Stream> candidate_stream;
                std::vector<std::uint64_t> candidate_versions;
                bool reloaded_ok = true;
                if (cache_stale) {
                    auto loaded = load_stream(*state.assets, player.stream_path);
                    if (!loaded) {
                        reload_error = loaded.error().message;
                        reloaded_ok = false;
                    } else {
                        candidate_stream = loaded.value().stream;
                        candidate_versions = loaded.value().versions;
                        candidate_loaded = std::move(loaded).value();
                    }
                } else if (cached != state.streams.end()) {
                    candidate_stream = cached->second.stream;
                    candidate_versions = cached->second.versions;
                }
                if (reloaded_ok && candidate_stream != nullptr) {
                    const Server::PlaybackId prior_id = player.voices.back();
                    const double cur_pos = state.server->position(prior_id);
                    const double next_len = candidate_stream->length();
                    const double start_at =
                        next_len > 0.0 && cur_pos >= 0.0 && cur_pos < next_len ? cur_pos : 0.0;
                    auto playback = candidate_stream->instantiate(state.server->mix_rate(),
                                                                  seed_of(key, ++player.plays));
                    for (const auto& [name, value] : component.parameters) {
                        playback->set_parameter(name, value);
                    }
                    const Server::PlaybackId candidate_id =
                        state.server->start(std::move(playback), player.bus, player.volume,
                                            std::max(start_at, 0.0), player.pitch, true);
                    Playback* candidate_pb =
                        candidate_id != 0 ? state.server->playback(candidate_id) : nullptr;
                    if (candidate_id == 0 || candidate_pb == nullptr || candidate_pb->is_failed()) {
                        reject_reload(candidate_id);
                    } else if (candidate_pb->is_ready()) {
                        commit_reload(candidate_id, std::move(candidate_loaded),
                                      std::move(candidate_versions));
                    } else {
                        player.pending_reload = PlayerState::PendingReload{
                            .originating_path = player.stream_path,
                            .server_gen = state.server_replace_gen,
                            .prior_voice_id = prior_id,
                            .candidate_id = candidate_id,
                            .loaded = std::move(candidate_loaded),
                            .versions = std::move(candidate_versions),
                        };
                        created_pending_reload = true;
                    }
                } else if (reload_error != player.error && !reload_error.empty()) {
                    player.error = reload_error;
                    log::warn("an audio player's stream failed to reload",
                              {{"player", std::string(key)}, {"error", reload_error}});
                }
            }
        }
        player.each_voice([&](Server::PlaybackId id) {
            state.server->set_bus_volumes(id, player.mix);
            state.server->set_pitch_scale(id, player.pitch);
            state.server->set_highshelf(id, player.highshelf, player.cutoff_hz);
        });
        if (component.stream_paused != player.paused) {
            player.paused = component.stream_paused;
            player.each_voice(
                [&](Server::PlaybackId id) { state.server->set_paused(id, player.paused); });
        }
        if (component.parameters != player.parameters) {
            for (const auto& [name, value] : component.parameters) {
                const auto was = player.parameters.find(name);
                if (was != player.parameters.end() && was->second == value) {
                    continue;
                }
                for (const Server::PlaybackId id : player.voices) {
                    if (Playback* playback = state.server->playback(id)) {
                        playback->set_parameter(name, value);
                    }
                }
                if (player.pending_reload && !created_pending_reload) {
                    if (Playback* pending_pb =
                            state.server->playback(player.pending_reload->candidate_id)) {
                        pending_pb->set_parameter(name, value);
                    }
                }
            }
            player.parameters = component.parameters;
        }
        if (own_asked) {
            auto old_voices = player.voices;
            auto commit_stream_swap = [&](double from_seconds) -> bool {
                if (component.stream.empty()) {
                    stop_all(state, player);
                    player.stream_path = component.stream;
                    player.error.clear();
                    old_voices.clear();
                    stream_swap_pending = false;
                    return true;
                }
                if (start_voice(state, player, component, key, from_seconds)) {
                    const Server::PlaybackId kept = player.voices.back();
                    for (const Server::PlaybackId old_id : old_voices) {
                        if (old_id != kept &&
                            std::ranges::find(player.voices, old_id) != player.voices.end()) {
                            discard_voice(*state.server, player, old_id);
                            std::erase(player.voices, old_id);
                        }
                    }
                    player.stream_path = component.stream;
                    player.error.clear();
                    old_voices.clear();
                    stream_swap_pending = false;
                    return true;
                }
                return false;
            };
            for (const Request& request : asked->second) {
                if (request.track != 0) {
                    continue;
                }
                if (!request.stream.empty()) {
                    if (stream_swap_pending) {
                        if (commit_stream_swap(0.0) && !component.stream.empty()) {
                            play_on(state, player, component, key, request);
                        }
                    } else {
                        play_on(state, player, component, key, request);
                    }
                } else if (request.play) {
                    if (stream_swap_pending) {
                        static_cast<void>(commit_stream_swap(request.from_seconds));
                    } else {
                        start_voice(state, player, component, key, request.from_seconds);
                    }
                } else {
                    stop_all(state, player);
                    if (stream_swap_pending) {
                        player.stream_path = component.stream;
                        player.error.clear();
                        old_voices.clear();
                        stream_swap_pending = false;
                    }
                }
            }
        } else if (play_now) {
            start_voice(state, player, component, key, 0.0);
        }
        if (asked != requests.end()) {
            for (const Request& request : asked->second) {
                if (request.track != 0) {
                    track_request(state, player, component, key, request);
                }
            }
        }
        player.playing = !player.voices.empty();
        component.playing = player.playing;
    }
}

template <typename T>
void follow_clip(State& state, world::World& world, PlayerState& player) {
    T* component = world.ecs().try_get<T>(player.entity);
    if (component == nullptr || player.voices.empty()) {
        return;
    }
    const auto asked = component->parameters.find(std::string(kSwitchToClip));
    const Playback* playback = state.server->playback(player.voices.back());
    if (asked == component->parameters.end() || playback == nullptr) {
        return;
    }
    json::Value heading = playback->parameter(kSwitchToClip);
    if (heading.is_string() && heading != asked->second) {
        player.parameters[asked->first] = heading;
        asked->second = std::move(heading);
    }
}

void emit_clip_change(world::World& world, const PlayerState& player, ClipChange change) {
    constexpr double kMilliseconds = 1000.0;
    json::Value data;
    data["component"] = player.kind;
    data["clip"] = std::move(change.clip);
    if (!change.from.empty()) {
        data["from"] = std::move(change.from);
    }
    if (change.transition >= 0) {
        data["transition"] = change.transition;
    }
    if (change.filler) {
        data["filler"] = true;
    }
    if (change.automatic) {
        data["automatic"] = true;
    }
    if (const double waited = std::round(change.waited * kMilliseconds) / kMilliseconds;
        waited > 0.0) {
        data["waited"] = waited;
    }
    world.emit(std::string(kClipChanged), player.id, std::move(data));
}

void feed_input(State& state, std::size_t frames) {
    Server& server = *state.server;
    if (state.input_ask) {
        state.input_stream = std::move(*state.input_ask);
        state.input_ask.reset();
        state.input_playback.reset();
        state.input_loaded = {};
        if (!state.input_stream.empty()) {
            if (auto loaded = load_stream(*state.assets, state.input_stream); loaded) {
                state.input_loaded = std::move(loaded).value();
                state.input_playback = state.input_loaded.stream->instantiate(
                    server.mix_rate(), seed_of(state.input_stream, 1));
                state.input_playback->start(0.0);
            } else {
                log::warn("the stream to play into the microphone can't load",
                          {{"stream", state.input_stream}, {"error", loaded.error().message}});
            }
        }
    }
    const bool on = server.input_active();
    const bool use_device = on && state.input_stream.empty() && state.input_device != nullptr;
    if (use_device && !state.device_tried) {
        state.device_tried = true;
        if (auto started = state.input_device->start(server.mix_rate()); started) {
            state.device_started = true;
            state.device_error.clear();
        } else {
            state.device_error = started.error().message;
            log::warn("the microphone can't record; input is silent",
                      {{"error", state.device_error}});
        }
    } else if (!use_device && state.device_tried) {
        state.stop_device();
    }
    state.input_peak_db = -200.0F;
    if (!on || frames == 0) {
        return;
    }
    state.input_frames.assign(frames, Frame{});
    if (state.input_playback) {
        const int count = static_cast<int>(frames);
        const int mixed = state.input_playback->mix(state.input_frames.data(), 1.0F, count);
        if (mixed < count) {
            std::fill(state.input_frames.begin() + std::max(mixed, 0), state.input_frames.end(),
                      Frame{});
            state.input_playback.reset();
        }
    } else if (state.device_started) {
        state.input_device->read(state.input_frames);
    }
    float peak = 0.0F;
    for (const Frame& frame : state.input_frames) {
        peak = std::max({peak, std::abs(frame.left), std::abs(frame.right)});
    }
    state.input_peak_db = static_cast<float>(level_db(peak));
    server.push_input(state.input_frames);
}

void stop_video(Server& server, VideoSound& video) {
    if (video.playback) {
        server.stop(*video.playback);
        server.discard_clip_changes(*video.playback);
        server.clear_completed(*video.playback);
    }
    video.playback.reset();
}

void play_videos(State& state, world::World& world) {
    Server& server = *state.server;
    for (auto& [key, video] : state.videos) {
        video.seen = false;
    }
    auto& ecs = world.ecs();
    for (const entt::entity entity : ecs.view<world::Video>()) {
        const auto& component = ecs.get<world::Video>(entity);
        VideoSound& video = state.videos[key_of(world, kVideoPlayer, entity)];
        video.seen = true;
        video.id = std::string(world.id_of(entity));
        const video::Playing playing = video::playing(world, key_of(world, "", entity).substr(1));
        const video::VideoFile* file = playing.file.get();
        const std::uint64_t source_id = file != nullptr ? file->identity : 0;
        const int track = component.audio_track;
        if (file == nullptr || file->audio.empty() || track < 0 ||
            static_cast<std::size_t>(track) >= file->audio.size()) {
            stop_video(server, video);
            video.stream = component.stream;
            video.source_id = source_id;
            video.version = playing.version;
            video.seek_serial = playing.seek_serial;
            video.pending_seek_serial = 0;
            video.pending_seek_position.reset();
            video.finished = false;
            video.failed = false;
            video.sound.reset();
            video.playable.reset();
            video.track = -1;
            video.error = file != nullptr && !file->audio.empty()
                              ? "audio_track " + std::to_string(track) + " isn't one of the " +
                                    std::to_string(file->audio.size()) +
                                    " audio tracks of the video"
                              : std::string();
            continue;
        }
        const bool source_changed = video.stream != component.stream ||
                                    video.source_id != source_id ||
                                    video.version != playing.version || video.track != track;
        if (source_changed) {
            stop_video(server, video);
            video.stream = component.stream;
            video.source_id = source_id;
            video.version = playing.version;
            video.track = track;
            if (server.real_time() && component.playing && playing.seek_serial != 0) {
                if (video.pending_seek_serial != playing.seek_serial ||
                    !video.pending_seek_position.has_value()) {
                    video.pending_seek_serial = playing.seek_serial;
                    video.pending_seek_position = std::max(component.stream_position, 0.0);
                }
            } else {
                video.seek_serial = playing.seek_serial;
                video.pending_seek_serial = 0;
                video.pending_seek_position.reset();
            }
            video.finished = false;
            video.failed = false;
            video.sound.reset();
            video.playable.reset();
            video.error.clear();
            auto audio_stream =
                video::AudioStream::open(playing.file, static_cast<std::size_t>(track));
            if (!audio_stream) {
                video.seek_serial = playing.seek_serial;
                video.pending_seek_serial = 0;
                video.pending_seek_position.reset();
                video.error = audio_stream.error().message;
                continue;
            }
            Sound sound;
            sound.format = Sound::Format::Wav;
            sound.mix_rate = audio_stream.value()->sample_rate();
            sound.channels = audio_stream.value()->channels();
            sound.frames = static_cast<std::int64_t>(
                std::llround(audio_stream.value()->length() * sound.mix_rate));
            sound.streamed = true;
            video.sound = std::make_shared<const Sound>(std::move(sound));
            video.playable = detail::make_video_audio_stream(video.sound, playing.file,
                                                             static_cast<std::size_t>(track),
                                                             std::move(audio_stream).value());
        }
        if (!video.playable || !component.playing) {
            stop_video(server, video);
            video.finished = false;
            video.seek_serial = playing.seek_serial;
            video.pending_seek_serial = 0;
            video.pending_seek_position.reset();
            continue;
        }
        const float pitch = std::max(component.speed_scale, 0.01F);
        const bool paused = component.paused || component.speed_scale <= 0.0F;
        const float gain = db_to_linear(component.volume_db);
        Volumes volume{};
        volume[0] = {gain, gain};
        bool restart = false;
        double start_position = std::max(component.stream_position, 0.0);
        if (server.real_time()) {
            const bool explicit_seek = video.seek_serial != playing.seek_serial;
            if (explicit_seek && video.pending_seek_serial != playing.seek_serial) {
                video.pending_seek_serial = playing.seek_serial;
                video.pending_seek_position = std::max(component.stream_position, 0.0);
            }
            const bool has_pending_seek =
                video.pending_seek_serial != 0 && video.pending_seek_position.has_value();
            const Server::VoiceSnapshot snap =
                video.playback ? server.voice_snapshot(*video.playback) : Server::VoiceSnapshot{};
            const bool voice_busy = snap.state == Server::VoiceState::Busy;
            const bool voice_live = snap.state == Server::VoiceState::Active ||
                                    snap.state == Server::VoiceState::Paused || voice_busy;
            if (voice_busy) {
                restart = false;
            } else if (has_pending_seek) {
                video.finished = false;
                start_position = *video.pending_seek_position;
                restart = true;
            } else if (!video.playback) {
                restart = !video.finished && !video.failed;
            } else if (!voice_live) {
                if (snap.failed) {
                    video.failed = true;
                    video.finished = true;
                    video.error = server.voice_error(*video.playback);
                    if (video.error.empty()) {
                        video.error = "audio stream failed to decode";
                    }
                    stop_video(server, video);
                } else if (snap.completed) {
                    video.finished = true;
                    stop_video(server, video);
                } else {
                    restart = !video.finished && !video.failed;
                }
            } else if (snap.failed) {
                video.failed = true;
                video.finished = true;
                video.error = server.voice_error(*video.playback);
                if (video.error.empty()) {
                    video.error = "audio stream failed to decode";
                }
                stop_video(server, video);
            }
        } else {
            if (video.playback) {
                const Server::VoiceSnapshot snap = server.voice_snapshot(*video.playback);
                if (snap.failed) {
                    video.failed = true;
                    video.finished = true;
                    video.error = server.voice_error(*video.playback);
                    if (video.error.empty()) {
                        video.error = "audio stream failed to decode";
                    }
                    stop_video(server, video);
                }
            }
            if (!video.failed) {
                restart = !video.playback || server.playback(*video.playback) == nullptr ||
                          std::abs(server.position(*video.playback) - component.stream_position) >
                              kVideoResync;
            }
        }
        bool cache_controls = true;
        if (restart) {
            if (start_position < video.sound->length()) {
                const Server::PlaybackId started =
                    server.start(video.playable->instantiate(server.mix_rate(), 0), component.bus,
                                 volume, start_position, pitch, paused);
                if (started != 0) {
                    stop_video(server, video);
                    video.playback = started;
                    server.track_completion(started);
                    video.seek_serial = playing.seek_serial;
                    video.pending_seek_serial = 0;
                    video.pending_seek_position.reset();
                    const Server::VoiceSnapshot start_snap = server.voice_snapshot(started);
                    if (start_snap.failed) {
                        video.failed = true;
                        video.finished = true;
                        video.error = server.voice_error(started);
                        if (video.error.empty()) {
                            video.error = "audio stream failed to decode";
                        }
                        stop_video(server, video);
                    }
                } else {
                    cache_controls = false;
                }
            } else {
                stop_video(server, video);
                video.seek_serial = playing.seek_serial;
                video.pending_seek_serial = 0;
                video.pending_seek_position.reset();
                video.finished = true;
            }
        } else if (video.playback) {
            if (component.bus != video.bus || component.volume_db != video.volume_db) {
                server.set_bus_exclusive(*video.playback, component.bus, volume);
            }
            if (pitch != video.pitch) {
                server.set_pitch_scale(*video.playback, pitch);
            }
            if (paused != video.paused) {
                server.set_paused(*video.playback, paused);
            }
            video.seek_serial = playing.seek_serial;
        }
        if (cache_controls) {
            video.bus = component.bus;
            video.volume = volume;
            video.volume_db = component.volume_db;
            video.pitch = pitch;
            video.paused = paused;
        }
    }
    std::erase_if(state.videos, [&](auto& entry) {
        if (!entry.second.seen) {
            stop_video(server, entry.second);
        }
        return !entry.second.seen;
    });
}

void run(State& state, world::World& world, double tick_seconds) {
    auto prune_finished = [&](PlayerState& player) {
        drain_player_clips(*state.server, player);
        std::erase_if(player.voices, [&](Server::PlaybackId id) {
            const Server::VoiceState vs = state.server->voice_state(id);
            const bool done =
                vs != Server::VoiceState::Active && vs != Server::VoiceState::Paused &&
                vs != Server::VoiceState::Stopping && vs != Server::VoiceState::Retiring;
            if (done) {
                state.server->release_retained_id(id);
                player.pre_ended.push_back(id);
            }
            return done;
        });
        if (player.pending_reload &&
            (player.pending_reload->server_gen != state.server_replace_gen ||
             player.voices.empty() ||
             std::ranges::find(player.voices, player.pending_reload->prior_voice_id) ==
                 player.voices.end())) {
            clear_pending_reload(state, player);
        }
    };
    if (state.server->real_time()) {
        state.server->pump_events();
        state.server->pump_streams();
        state.drain_history();
        for (auto& [key, player] : state.players) {
            prune_finished(player);
        }
    }
    state.retry_pending_settings();
    state.refresh_layout();

    std::map<std::string, std::vector<Request>> requests;
    for (Request& request : state.requests) {
        requests[request.player].push_back(std::move(request));
    }
    state.requests.clear();
    for (const Snapshot::Recording& asked : state.recordings) {
        if (RecordInstance* record = record_effect(*state.server, asked.bus, asked.effect)) {
            record->set_recording_active(asked.active);
        }
    }
    state.recordings.clear();

    for (auto& [key, player] : state.players) {
        player.seen = false;
    }
    const world::Tree2D tree2d(world);
    const world::Tree3D tree3d(world);
    ++state.ticks;
    for (auto& [key, tracker] : state.trackers) {
        tracker.seen = false;
    }
    track<world::SoundPlayer3D>(state, world, tree3d, kPlayer3D);
    track<world::Listener3D>(state, world, tree3d, "Listener3D");
    track<world::Camera3D>(state, world, tree3d, "Camera3D");
    std::erase_if(state.trackers, [](const auto& entry) { return !entry.second.seen; });
    Hearing hearing;
    hearing.tree2d = &tree2d;
    hearing.screen = ui::settings(world).viewport;
    hearing.listener2d = find_listener(world, tree2d, hearing.screen);
    hearing.tree3d = &tree3d;
    hearing.tick_seconds = tick_seconds;
    if (!world.ecs().view<world::SoundPlayer3D>().empty()) {
        hearing.listener3d = find_listener_3d(state, world, tree3d, tick_seconds);
        hearing.areas3d = !world.ecs().view<world::Zone3D>().empty();
    }
    reconcile<world::SoundPlayer>(state, world, hearing, kPlayer, requests);
    reconcile<world::SoundPlayer2D>(state, world, hearing, kPlayer2D, requests);
    reconcile<world::SoundPlayer3D>(state, world, hearing, kPlayer3D, requests);
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    if (state.server->real_time()) {
        state.server->pump_streams();
    }
#endif
    std::erase_if(state.players, [&](auto& entry) {
        if (!entry.second.seen) {
            stop_all(state, entry.second);
            if (entry.second.track_voice) {
                state.server->stop(*entry.second.track_voice);
                state.server->discard_clip_changes(*entry.second.track_voice);
            }
        }
        return !entry.second.seen;
    });
    play_videos(state, world);

    const double exact = state.carry + state.server->mix_rate() * std::max(tick_seconds, 0.0);
    const auto frames = static_cast<std::size_t>(std::floor(exact));
    state.carry = exact - static_cast<double>(frames);
    feed_input(state, frames);
    if (state.server->real_time()) {
        state.server->pump_events();
        state.drain_history();
        for (auto& [key, player] : state.players) {
            drain_player_clips(*state.server, player);
        }
    } else {
        state.out.resize(frames * static_cast<std::size_t>(state.server->channel_count()));
        state.server->mix(state.out);
        const auto& buses = state.server->layout().buses;
        const int channels = state.server->channel_count();
        for (std::size_t b = 0; b < buses.size(); ++b) {
            for (std::size_t e = 0; e < buses[b].effects.size(); ++e) {
                if (buses[b].effects[e].type != "record") {
                    continue;
                }
                for (int ch = 0; ch < channels; ++ch) {
                    if (RecordInstance* record = record_effect(*state.server, static_cast<int>(b),
                                                               static_cast<int>(e), ch)) {
                        record->drain();
                    }
                }
            }
        }
        if (state.sink && frames > 0) {
            state.sink(state.out, state.server->speaker_mode());
        }
    }
    for (auto& [key, player] : state.players) {
        if (player.kind == kPlayer) {
            follow_clip<world::SoundPlayer>(state, world, player);
        } else if (player.kind == kPlayer2D) {
            follow_clip<world::SoundPlayer2D>(state, world, player);
        } else {
            follow_clip<world::SoundPlayer3D>(state, world, player);
        }
    }
    const std::uint64_t start_gen = state.server_replace_gen;
    for (auto& [key, player] : state.players) {
        if (state.server_replace_gen != start_gen) {
            break;
        }
        drain_player_clips(*state.server, player);
        auto batch = std::move(player.pending_changes);
        player.pending_changes.clear();
        for (auto& [voice_id, change] : batch) {
            static_cast<void>(voice_id);
            player.clip = change.clip;
            emit_clip_change(world, player, std::move(change));
            if (state.server_replace_gen != start_gen) {
                break;
            }
        }
    }

    for (auto& [key, player] : state.players) {
        if (state.server_replace_gen != start_gen) {
            break;
        }
        const auto ended = std::erase_if(player.voices, [&](Server::PlaybackId id) {
            const Server::VoiceState vs = state.server->voice_state(id);
            const bool done =
                vs != Server::VoiceState::Active && vs != Server::VoiceState::Paused &&
                vs != Server::VoiceState::Stopping && vs != Server::VoiceState::Retiring;
            if (done) {
                state.server->release_retained_id(id);
            }
            return done;
        });
        const std::size_t pre_count = player.pre_ended.size();
        player.pre_ended.clear();
        const std::size_t total_ended = ended + pre_count;
        if (total_ended == 0) {
            continue;
        }
        if (player.pending_reload &&
            (player.pending_reload->server_gen != state.server_replace_gen ||
             player.voices.empty() ||
             std::ranges::find(player.voices, player.pending_reload->prior_voice_id) ==
                 player.voices.end())) {
            clear_pending_reload(state, player);
        }
        if (player.voices.empty()) {
            player.playing = false;
            if (player.kind == kPlayer) {
                if (auto* component = world.ecs().try_get<world::SoundPlayer>(player.entity)) {
                    component->playing = false;
                }
            } else if (player.kind == kPlayer2D) {
                if (auto* component = world.ecs().try_get<world::SoundPlayer2D>(player.entity)) {
                    component->playing = false;
                }
            } else if (auto* component = world.ecs().try_get<world::SoundPlayer3D>(player.entity)) {
                component->playing = false;
            }
        }
        json::Value data;
        data["component"] = player.kind;
        world.emit("finished", player.id, std::move(data));
        if (state.server_replace_gen != start_gen) {
            break;
        }
    }
    for (auto& [key, player] : state.players) {
        if (state.server_replace_gen != start_gen) {
            break;
        }
        if (player.voices.empty() && !player.clip.empty()) {
            ClipChange stopped;
            stopped.from = std::exchange(player.clip, {});
            emit_clip_change(world, player, std::move(stopped));
            if (state.server_replace_gen != start_gen) {
                break;
            }
        }
    }

    std::erase_if(state.streams, [&](const auto& entry) {
        return std::ranges::none_of(state.players, [&](const auto& player) {
            return player.second.stream_path == entry.first;
        });
    });
    const bool polyphonic = std::ranges::any_of(state.players, [&](const auto& player) {
        return player.second.track_voice.has_value() ||
               std::ranges::any_of(player.second.voices, [&](Server::PlaybackId id) {
                   const Playback* playback = state.server->playback(id);
                   return playback != nullptr && playback->polyphonic() != nullptr;
               });
    });
    if (!polyphonic) {
        state.played.clear();
    }
    std::erase_if(state.track_streams, [&](const auto& entry) {
        const auto player = state.players.find(entry.second.player);
        if (player == state.players.end() || !player->second.track_voice) {
            return true;
        }
        const Playback* playback = state.server->playback(*player->second.track_voice);
        const PolyphonicPlayback* voice = playback != nullptr ? playback->polyphonic() : nullptr;
        return voice == nullptr || !voice->is_stream_playing(entry.second.stream);
    });
}

template <typename T>
Result<T> parse_json_file(std::string_view text, Result<T> (*parse)(const json::Value&)) {
    auto doc = json::parse(text);
    if (!doc) {
        return doc.error();
    }
    return parse(doc.value());
}

json::Value number_setting(std::string_view doc, double minimum, double maximum, double fallback) {
    json::Value value;
    value["type"] = "number";
    value["minimum"] = minimum;
    value["maximum"] = maximum;
    value["default"] = fallback;
    value["description"] = doc;
    return value;
}

}

json::Value settings_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] = "Sound settings.";
    json::Value& properties = schema["properties"];
    properties["bus_layout"]["type"] = "string";
    properties["bus_layout"]["description"] = "A .bus_layout.json file with the buses players mix "
                                              "into; none plays everything through Master.";
    properties["mix_rate"]["type"] = "integer";
    properties["mix_rate"]["minimum"] = 8000;
    properties["mix_rate"]["maximum"] = 192000;
    properties["mix_rate"]["default"] = Settings{}.mix_rate;
    properties["mix_rate"]["description"] = "Frames mixed per second.";
    properties["output_latency"] =
        number_setting("Milliseconds of sound queued ahead of the speakers. More is steadier when "
                       "frames run late.",
                       1, 500, Settings{}.output_latency);
    properties["panning_strength_2d"] = number_setting(
        "How far SoundPlayer2D sounds pan left and right.", 0, 4, Settings{}.panning_strength_2d);
    properties["panning_strength_3d"] = number_setting(
        "How far SoundPlayer3D sounds pan left and right.", 0, 4, Settings{}.panning_strength_3d);
    properties["silence_threshold_db"] = number_setting(
        "A bus's speaker pair quieter than this, in dB, for channel_disable_time stops mixing its "
        "effects until sound comes again; reverb and delay tails ring longer below a lower one.",
        -80, 0, Settings{}.channel_disable_threshold_db);
    properties["silence_seconds"] = number_setting(
        "Seconds a bus's speaker pair stays below channel_disable_threshold_db before it stops.", 0,
        5, Settings{}.channel_disable_time);
    properties["speaker_mode"]["enum"] =
        json::Array{"auto", "stereo", "surround_31", "surround_51", "surround_71"};
    properties["speaker_mode"]["default"] = "auto";
    properties["speaker_mode"]["description"] =
        "The speakers to mix for: auto is the output device's (stereo headless), the others fix "
        "them, so headless runs can test surround.";
    properties["input_enabled"]["type"] = "boolean";
    properties["input_enabled"]["default"] = false;
    properties["input_enabled"]["description"] =
        "Let AudioStreamMicrophone players record; exports then ask the player for the microphone.";
    properties["input_usage_description"]["type"] = "string";
    properties["input_usage_description"]["description"] =
        "Why the game records, shown when macOS and iOS ask the player for the microphone.";
    return schema;
}

std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                     std::string_view at) {
    std::vector<json::ValidationError> errors = json::validate(settings, settings_schema());
    for (json::ValidationError& error : errors) {
        error.path = std::string(at) + error.path;
    }
    if (!errors.empty()) {
        return errors;
    }
    if (const json::Value* layout = settings.find("bus_layout");
        layout != nullptr && !layout->as_string().empty()) {
        if (!is_project_path(layout->as_string())) {
            errors.push_back({std::string(at) + "/bus_layout",
                              "expected a path inside the project folder, separated by '/', "
                              "with no \".\" or \"..\" parts"});
        } else if (!layout->as_string().ends_with(kBusLayoutSuffix)) {
            errors.push_back({std::string(at) + "/bus_layout", "expected a .bus_layout.json file"});
        }
    }
    return errors;
}

Settings parse_settings(const json::Value& settings) {
    Settings out;
    if (!settings.is_object()) {
        return out;
    }
    if (const json::Value* layout = settings.find("bus_layout"); layout != nullptr) {
        out.bus_layout = layout->as_string();
    }
    if (const json::Value* rate = settings.find("mix_rate"); rate != nullptr) {
        out.mix_rate = static_cast<int>(rate->as_int());
    }
    if (const json::Value* latency = settings.find("output_latency"); latency != nullptr) {
        out.output_latency = static_cast<float>(latency->as_double());
    }
    if (const json::Value* panning = settings.find("panning_strength_2d"); panning != nullptr) {
        out.panning_strength_2d = static_cast<float>(panning->as_double());
    }
    if (const json::Value* panning = settings.find("panning_strength_3d"); panning != nullptr) {
        out.panning_strength_3d = static_cast<float>(panning->as_double());
    }
    if (const json::Value* threshold = settings.find("silence_threshold_db");
        threshold != nullptr) {
        out.channel_disable_threshold_db = static_cast<float>(threshold->as_double());
    }
    if (const json::Value* time = settings.find("silence_seconds"); time != nullptr) {
        out.channel_disable_time = time->as_double();
    }
    if (const json::Value* speakers = settings.find("speaker_mode"); speakers != nullptr) {
        out.speaker_mode = parse_speaker_mode(speakers->as_string());
    }
    if (const json::Value* input = settings.find("input_enabled"); input != nullptr) {
        out.enable_input = input->as_bool();
    }
    if (const json::Value* reason = settings.find("input_usage_description"); reason != nullptr) {
        out.input_usage_description = reason->as_string();
    }
    return out;
}

void add_asset_types(asset::Assets& assets) {
    const auto load_memory_sound = [](std::string_view text,
                                      std::string_view path) -> Result<Sound> {
        const std::string_view mode = asset::subresource_of(path);
        if (!mode.empty() && mode != "memory" && mode != "stream") {
            return make_error(ErrorCode::InvalidArgument,
                              "unknown sound load mode \"" + std::string(mode) + "\"");
        }
        return decode_sound(text, asset::file_of(path));
    };
    const auto load_stream_sound = [](std::string_view path,
                                      const asset::StreamOpener& open) -> Result<Sound> {
        const std::string_view file = asset::file_of(path);
        const std::string_view mode = asset::subresource_of(path);
        if (!mode.empty() && mode != "memory" && mode != "stream") {
            return make_error(ErrorCode::InvalidArgument,
                              "unknown sound load mode \"" + std::string(mode) + "\"");
        }
        auto opened = open(file);
        if (!opened) {
            return opened.error();
        }
        const auto read_all = [&](platform::ReadStream& stream) -> Result<std::string> {
            const std::int64_t size = stream.size();
            if (size < 0 || !stream.seek(0, platform::ReadStream::SeekOrigin::Start)) {
                return make_error(ErrorCode::PlatformFailure,
                                  "could not read \"" + std::string(file) + "\"");
            }
            const auto u64_size = static_cast<std::uint64_t>(size);
            if (u64_size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
                u64_size > static_cast<std::uint64_t>(std::string().max_size())) {
                return make_error(ErrorCode::PlatformFailure,
                                  "file too large to load into memory: \"" + std::string(file) +
                                      "\"");
            }
            const auto want = static_cast<std::size_t>(u64_size);
            std::string bytes(want, '\0');
            const std::size_t got = stream.read(
                std::span<std::byte>(reinterpret_cast<std::byte*>(bytes.data()), bytes.size()));
            if (got != want || !stream.ok()) {
                return make_error(ErrorCode::PlatformFailure,
                                  "could not read \"" + std::string(file) + "\"");
            }
            return bytes;
        };
        if (mode == "memory") {
            auto bytes = read_all(*opened.value());
            if (!bytes) {
                return bytes.error();
            }
            return decode_sound(bytes.value(), file);
        }
        const std::int64_t probe_size = opened.value()->size();
        auto probed = probe_sound_stream(std::move(opened).value(), file);
        if (!probed) {
            return probed.error();
        }
        const bool over_bytes =
            static_cast<std::uint64_t>(std::max<std::int64_t>(probe_size, 0)) > kAutoStreamBytes;
        const bool over_duration =
            probed.value().mix_rate > 0 &&
            probed.value().frames >
                static_cast<std::int64_t>(probed.value().mix_rate) * kAutoStreamSeconds;
        if (mode == "stream" || over_bytes || over_duration) {
            std::string file_copy(file);
            probed.value().opener_bytes = file_copy.capacity() + sizeof(std::string);
            probed.value().open_stream = [open, file_copy = std::move(file_copy)]() {
                return open(file_copy);
            };
            return probed;
        }
        auto reopened = open(file);
        if (!reopened) {
            return reopened.error();
        }
        auto bytes = read_all(*reopened.value());
        if (!bytes) {
            return bytes.error();
        }
        return decode_sound(bytes.value(), file);
    };
    assets.add_stream_type<Sound>(
        "sound", {".wav", ".ogg", ".mp3"}, load_memory_sound, load_stream_sound,
        [](const Sound& sound) {
            return sizeof(Sound) + (sound.samples.capacity() * sizeof(float)) +
                   sound.data.capacity() + sound.opener_bytes;
        },
        [](const Sound& sound) { return static_cast<bool>(sound.open_stream); });
    assets.add_type<StreamFile>("audio_stream", {std::string(kStreamSuffix)},
                                [](std::string_view text, std::string_view /*path*/) {
                                    return parse_json_file<StreamFile>(text, parse_stream_file);
                                });
    assets.add_type<BusLayout>("bus_layout", {std::string(kBusLayoutSuffix)},
                               [](std::string_view text, std::string_view /*path*/) {
                                   return parse_json_file<BusLayout>(text, parse_bus_layout);
                               });
}

namespace {
world::AudioTrackSound track_sound();
}

void install(world::World& world, asset::Assets& assets, const Settings& settings) {
    add_asset_types(assets);
    install_subtitles(world, assets);
    if (State* existing = state_of(world); existing != nullptr) {
        existing->assets = &assets;
        set_settings(world, settings);
        return;
    }
    auto state = std::make_shared<State>();
    state->assets = &assets;
    state->settings = settings;
    state->apply_settings();
    world.ecs().ctx().emplace<Handle>(state);
    world.add_reset([state](world::World& /*world*/) {
        if (state->server && state->output_binding.before_replace) {
            state->output_binding.before_replace();
        }
        state->server.reset();
        state->players.clear();
        state->videos.clear();
        state->trackers.clear();
        state->played.clear();
        state->requests.clear();
        state->track_streams.clear();
        state->next_track = 1;
        state->recordings.clear();
        state->input_ask.reset();
        state->input_stream.clear();
        state->input_playback.reset();
        state->input_loaded = {};
        state->apply_settings();
    });
    world.add_memory_source("audio",
                            [state](const world::World& /*world*/) { return state->memory(); });
    world.add_system(
        "audio", [state](world::World& w, double tick_seconds) { run(*state, w, tick_seconds); },
        {.doc = "Plays each SoundPlayer, SoundPlayer2D and SoundPlayer3D and "
                "each Video's sound, and mixes the tick's sound through the bus "
                "layout.",
         .priority = 1200});
    world::set_audio_track_sound(world, track_sound());
    video::set_audio_clock(
        world, [state](const video::AudioClockQuery& query) -> video::AudioClock {
            const bool live = state->server && state->server->real_time();
            if (!live) {
                return {};
            }
            if (query.seek_pending) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = true};
            }
            const std::string key = std::string(kVideoPlayer) + "/" + std::string(query.entity);
            const auto found = state->videos.find(key);
            if (found == state->videos.end()) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = false};
            }
            const VideoSound& video = found->second;
            if (video.pending_seek_serial != 0) {
                return {.position = video.pending_seek_position.value_or(0.0),
                        .active = false,
                        .paused = false,
                        .live = true,
                        .hold = true};
            }
            if (video.stream != query.stream || video.source_id != query.source_id ||
                video.version != query.version || video.track != query.audio_track) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = false};
            }
            if (video.seek_serial != query.seek_serial || !video.playback) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = false};
            }
            const Server::VoiceSnapshot snap = state->server->voice_snapshot(*video.playback);
            if (snap.state == Server::VoiceState::Busy) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = true};
            }
            if (snap.completed || snap.state == Server::VoiceState::Finished ||
                snap.state == Server::VoiceState::Retiring ||
                snap.state == Server::VoiceState::Stopping) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = false};
            }
            if (snap.state == Server::VoiceState::Paused) {
                return {.position = snap.position,
                        .active = true,
                        .paused = true,
                        .live = true,
                        .hold = false};
            }
            if (snap.state != Server::VoiceState::Active) {
                return {
                    .position = 0.0, .active = false, .paused = false, .live = true, .hold = false};
            }
            return {.position = snap.position,
                    .active = true,
                    .paused = false,
                    .live = true,
                    .hold = false};
        });
}

void set_settings(world::World& world, const Settings& settings) {
    if (State* state = state_of(world);
        state != nullptr && (!(state->settings == settings) || state->has_pending_settings())) {
        state->settings = settings;
        state->apply_settings();
    }
}

Settings settings(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->settings : Settings{};
}

Server* server(world::World& world) {
    State* state = state_of(world);
    return state != nullptr ? state->server.get() : nullptr;
}

const Server* server(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->server.get() : nullptr;
}

void set_sink(world::World& world, Sink sink, SpeakerMode speakers) {
    if (State* state = state_of(world); state != nullptr) {
        state->sink = std::move(sink);
        state->device_speakers = speakers;
        const bool mode_changed = state->server->speaker_mode() != state->speakers();
        bool mode_accepted = !mode_changed;
        if (mode_changed) {
            mode_accepted = state->server->set_speaker_mode(state->speakers());
            state->speaker_dirty = !mode_accepted;
        }
        const bool shape_mismatch = state->history.size() != state->server->layout().buses.size() ||
                                    (!state->history.empty() &&
                                     state->history.front().size() !=
                                         static_cast<std::size_t>(state->server->channel_count()));
        if ((mode_changed && mode_accepted) || shape_mismatch) {
            state->reset_history();
        }
    }
}

void set_output_binding(world::World& world, OutputBinding binding) {
    if (State* state = state_of(world); state != nullptr) {
        state->output_binding = std::move(binding);
    }
}

void set_input_device(world::World& world, InputDevice* device) {
    if (State* state = state_of(world); state != nullptr && state->input_device != device) {
        state->stop_device();
        state->device_error.clear();
        state->input_device = device;
    }
}

Result<void> set_input_stream(world::World& world, std::string_view stream) {
    State* state = state_of(world);
    if (state == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "audio is not installed in this world");
    }
    if (!state->settings.enable_input) {
        return make_error(ErrorCode::InvalidArgument,
                          "microphone input is off; turn on audio.input_enabled in project.json");
    }
    if (!stream.empty()) {
        auto loaded = load_stream(*state->assets, stream);
        if (!loaded) {
            return loaded.error();
        }
        if (is_microphone(loaded.value())) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + std::string(stream) +
                                  "\" is a microphone; play a sound into the input instead");
        }
    }
    state->input_ask = std::string(stream);
    return {};
}

InputInfo input_info(const world::World& world) {
    InputInfo info;
    const State* state = state_of(world);
    if (state == nullptr) {
        return info;
    }
    info.enabled = state->settings.enable_input;
    info.active = state->server->input_active();
    const std::string& stream = state->input_ask ? *state->input_ask : state->input_stream;
    if (!stream.empty()) {
        info.source = stream;
    } else if (state->input_device != nullptr) {
        info.source = state->input_device->name();
    }
    info.error = state->device_error;
    info.peak_db = state->input_peak_db;
    return info;
}

namespace {

bool has_player(const world::World& world, std::string_view kind, entt::entity entity) {
    const auto& ecs = world.ecs();
    if (kind == kPlayer) {
        return ecs.all_of<world::SoundPlayer>(entity);
    }
    if (kind == kPlayer2D) {
        return ecs.all_of<world::SoundPlayer2D>(entity);
    }
    return ecs.all_of<world::SoundPlayer3D>(entity);
}

const std::string* track_player(const State& state, std::int64_t id) {
    for (const Request& request : state.requests) {
        if (request.track == id && request.play && !request.stream.empty()) {
            return &request.player;
        }
    }
    const auto found = state.track_streams.find(id);
    return found != state.track_streams.end() ? &found->second.player : nullptr;
}

world::AudioTrackSound track_sound() {
    world::AudioTrackSound sound;
    sound.play = [](world::World& world, entt::entity entity, std::string_view stream,
                    double from_seconds, int polyphony) -> Result<world::AudioTrackPlay> {
        State* state = state_of(world);
        if (state == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "audio is not installed in this world");
        }
        std::string_view kind;
        for (const std::string_view each : {kPlayer, kPlayer2D, kPlayer3D}) {
            if (kind.empty() && has_player(world, each, entity)) {
                kind = each;
            }
        }
        if (kind.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + std::string(world.id_of(entity)) +
                                  "\" has no SoundPlayer, SoundPlayer2D or "
                                  "SoundPlayer3D");
        }
        const std::string path(stream);
        std::string error;
        const std::shared_ptr<const Stream> loaded = state->stream_for(path, error, state->played);
        if (loaded == nullptr) {
            return make_error(ErrorCode::NotFound, error);
        }
        if (const auto entry = state->played.find(path);
            entry != state->played.end() && is_microphone(entry->second)) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + path +
                                  "\" is a microphone, which plays only as a player's own stream");
        }
        Request request;
        request.player = key_of(world, kind, entity);
        request.stream = path;
        request.from_seconds = std::max(from_seconds, 0.0);
        request.polyphony = polyphony;
        request.track = state->next_track++;
        state->requests.push_back(request);
        return world::AudioTrackPlay{request.track, loaded->length()};
    };
    sound.stop = [](world::World& world, std::int64_t id) {
        State* state = state_of(world);
        if (state == nullptr) {
            return;
        }
        if (std::erase_if(state->requests,
                          [id](const Request& request) { return request.track == id; }) > 0 &&
            !state->track_streams.contains(id)) {
            return;
        }
        if (const auto found = state->track_streams.find(id); found != state->track_streams.end()) {
            Request request;
            request.player = found->second.player;
            request.play = false;
            request.track = id;
            state->requests.push_back(std::move(request));
        }
    };
    sound.playing = [](const world::World& world, std::int64_t id) {
        const State* state = state_of(world);
        if (state == nullptr) {
            return false;
        }
        for (const Request& request : std::views::reverse(state->requests)) {
            if (request.track == id && (!request.play || !request.stream.empty())) {
                return request.play;
            }
        }
        const auto found = state->track_streams.find(id);
        if (found == state->track_streams.end()) {
            return false;
        }
        const auto player = state->players.find(found->second.player);
        if (player == state->players.end() || !player->second.track_voice) {
            return false;
        }
        const Playback* playback = state->server->playback(*player->second.track_voice);
        const PolyphonicPlayback* voice = playback != nullptr ? playback->polyphonic() : nullptr;
        return voice != nullptr && voice->is_stream_playing(found->second.stream);
    };
    sound.set_volume = [](world::World& world, std::int64_t id, float volume_db) {
        State* state = state_of(world);
        if (state == nullptr) {
            return;
        }
        for (Request& request : state->requests) {
            if (request.track == id && request.play && !request.stream.empty()) {
                request.volume_db = volume_db;
                return;
            }
        }
        if (const std::string* player = track_player(*state, id)) {
            Request request;
            request.player = *player;
            request.volume_db = volume_db;
            request.track = id;
            state->requests.push_back(std::move(request));
        }
    };
    return sound;
}

}

void play(world::World& world, entt::entity entity, double from_seconds) {
    State* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    for (const std::string_view kind : {kPlayer, kPlayer2D, kPlayer3D}) {
        if (has_player(world, kind, entity)) {
            Request request;
            request.player = key_of(world, kind, entity);
            request.from_seconds = from_seconds;
            state->requests.push_back(std::move(request));
        }
    }
}

void stop(world::World& world, entt::entity entity) {
    State* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    for (const std::string_view kind : {kPlayer, kPlayer2D, kPlayer3D}) {
        Request request;
        request.player = key_of(world, kind, entity);
        request.play = false;
        state->requests.push_back(std::move(request));
    }
}

Result<void> play_stream(world::World& world, entt::entity entity, std::string_view stream,
                         double from_seconds, float volume_db, float pitch_scale) {
    State* state = state_of(world);
    if (state == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "audio is not installed in this world");
    }
    const auto* player = world.ecs().try_get<world::SoundPlayer>(entity);
    const auto* player_2d = world.ecs().try_get<world::SoundPlayer2D>(entity);
    const auto* player_3d = world.ecs().try_get<world::SoundPlayer3D>(entity);
    if (player == nullptr && player_2d == nullptr && player_3d == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "it has no SoundPlayer, SoundPlayer2D or "
                                                      "SoundPlayer3D");
    }
    const auto own_stream = [&]() -> const std::string& {
        if (player != nullptr) {
            return player->stream;
        }
        return player_2d != nullptr ? player_2d->stream : player_3d->stream;
    };
    const std::string& own = own_stream();
    bool polyphonic = false;
    if (own.ends_with(kStreamSuffix)) {
        const auto file = state->assets->load<StreamFile>(own);
        polyphonic = file && file.value()->kind == StreamFile::Kind::Polyphonic;
    }
    if (!polyphonic) {
        return make_error(ErrorCode::InvalidArgument,
                          "its stream \"" + own +
                              "\" isn't polyphonic; play_stream needs a .audio.json file with "
                              "\"polyphonic\"");
    }
    auto loaded = load_stream(*state->assets, stream);
    if (!loaded) {
        return loaded.error();
    }
    if (is_microphone(loaded.value())) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(stream) +
                              "\" is a microphone, which plays only as a player's own stream");
    }
    for (const std::string_view kind : {kPlayer, kPlayer2D, kPlayer3D}) {
        if (has_player(world, kind, entity)) {
            Request request;
            request.player = key_of(world, kind, entity);
            request.stream = std::string(stream);
            request.from_seconds = from_seconds;
            request.volume_db = volume_db;
            request.pitch_scale = pitch_scale;
            state->requests.push_back(std::move(request));
        }
    }
    return {};
}

Playback* stream_playback(world::World& world, entt::entity entity) {
    State* state = state_of(world);
    if (state == nullptr) {
        return nullptr;
    }
    for (const std::string_view kind : {kPlayer, kPlayer2D, kPlayer3D}) {
        const auto found = state->players.find(key_of(world, kind, entity));
        if (found != state->players.end() && !found->second.voices.empty()) {
            return state->server->playback(found->second.voices.back());
        }
    }
    return nullptr;
}

void set_recording(world::World& world, int bus, int effect, bool active) {
    if (State* state = state_of(world)) {
        state->recordings.push_back({bus, effect, active});
    }
}

RecordingAsks recording_asks(const world::World& world, int bus, int effect) {
    RecordingAsks asks;
    if (const State* state = state_of(world)) {
        for (const Snapshot::Recording& asked : state->recordings) {
            if (asked.bus == bus && asked.effect == effect) {
                asks.active = asked.active;
                asks.restarts = asks.restarts || asked.active;
            }
        }
    }
    return asks;
}

Snapshot save(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? Snapshot{state->requests, state->recordings,
                                       state->server->layout().buses, state->input_ask}
                            : Snapshot{};
}

void restore(world::World& world, const Snapshot& snapshot) {
    State* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    state->requests = snapshot.requests;
    state->recordings = snapshot.recordings;
    state->input_ask = snapshot.input_stream;
    Server& server = *state->server;
    const std::vector<BusSettings>& now = server.layout().buses;
    if (now.size() != snapshot.buses.size()) {
        return;
    }
    state->pending_bus_restore.clear();
    const std::uint64_t cur_layout_gen = server.layout_generation();
    for (std::size_t i = 0; i < now.size(); ++i) {
        const BusSettings& was = snapshot.buses[i];
        const auto bus = static_cast<int>(i);
        State::PendingBusRestore pending;
        pending.bus = bus;
        pending.layout_gen = cur_layout_gen;
        bool any_failed = false;
        if (now[i].volume_db != was.volume_db && !server.set_bus_volume_db(bus, was.volume_db)) {
            pending.volume_db = State::PendingBusRestore::PendingFloat{
                .value = was.volume_db,
                .rev = server.bus_field_revision(bus, Server::BusField::VolumeDb)};
            any_failed = true;
        }
        if (now[i].mute != was.mute && !server.set_bus_mute(bus, was.mute)) {
            pending.mute = State::PendingBusRestore::PendingBool{
                .value = was.mute, .rev = server.bus_field_revision(bus, Server::BusField::Mute)};
            any_failed = true;
        }
        if (now[i].solo != was.solo && !server.set_bus_solo(bus, was.solo)) {
            pending.solo = State::PendingBusRestore::PendingBool{
                .value = was.solo, .rev = server.bus_field_revision(bus, Server::BusField::Solo)};
            any_failed = true;
        }
        if (now[i].bypass_effects != was.bypass_effects &&
            !server.set_bus_bypass_effects(bus, was.bypass_effects)) {
            pending.bypass_effects = State::PendingBusRestore::PendingBool{
                .value = was.bypass_effects,
                .rev = server.bus_field_revision(bus, Server::BusField::BypassEffects)};
            any_failed = true;
        }
        for (std::size_t e = 0; e < now[i].effects.size() && e < was.effects.size(); ++e) {
            if (now[i].effects[e].enabled != was.effects[e].enabled &&
                !server.set_bus_effect_enabled(bus, static_cast<int>(e), was.effects[e].enabled)) {
                pending.effects_enabled.push_back(State::PendingBusRestore::PendingEffect{
                    .effect = static_cast<int>(e),
                    .enabled = was.effects[e].enabled,
                    .rev = server.bus_field_revision(bus, Server::BusField::EffectEnabled,
                                                     static_cast<int>(e))});
                any_failed = true;
            }
        }
        if (any_failed) {
            state->pending_bus_restore.push_back(std::move(pending));
        }
    }
}

double playback_position(const world::World& world, entt::entity entity) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return 0.0;
    }
    for (const std::string_view kind : {kPlayer, kPlayer2D, kPlayer3D}) {
        const auto found = state->players.find(key_of(world, kind, entity));
        if (found != state->players.end() && !found->second.voices.empty()) {
            return state->server->position(found->second.voices.back());
        }
    }
    return 0.0;
}

std::vector<PlayerInfo> players(const world::World& world) {
    std::vector<PlayerInfo> out;
    const State* state = state_of(world);
    if (state == nullptr) {
        return out;
    }
    for (const auto& [key, player] : state->players) {
        if (player.id.empty()) {
            continue;
        }
        PlayerInfo info;
        info.id = player.id;
        info.kind = player.kind;
        info.stream = player.stream_path;
        info.bus = state->server->bus_index(player.bus) >= 0 ? player.bus : "Master";
        info.voices = static_cast<int>(player.voices.size());
        info.paused = player.paused && !player.voices.empty();
        if (!player.voices.empty()) {
            info.position = state->server->position(player.voices.back());
            if (const Playback* playback = state->server->playback(player.voices.back())) {
                info.clip = playback->clip();
                if (const GeneratorPlayback* generator = playback->generator()) {
                    info.generator =
                        PlayerInfo::Generator{generator->frames_available(), generator->skips()};
                }
                if (const PolyphonicPlayback* polyphonic = playback->polyphonic()) {
                    info.polyphonic = PlayerInfo::Polyphonic{polyphonic->streams_playing(),
                                                             polyphonic->polyphony()};
                }
            }
        }
        if (player.track_voice) {
            if (const Playback* playback = state->server->playback(*player.track_voice)) {
                if (const PolyphonicPlayback* polyphonic = playback->polyphonic()) {
                    info.track_streams = polyphonic->streams_playing();
                }
            }
        }
        if (const auto found = state->streams.find(player.stream_path);
            found != state->streams.end()) {
            info.length = found->second.stream->length();
        }
        info.volume = player.volume;
        if (player.kind == kPlayer3D) {
            info.volume = {};
            if (!player.mix.empty()) {
                info.bus = state->server->bus_index(player.mix.front().bus) >= 0
                               ? player.mix.front().bus
                               : "Master";
                info.volume = player.mix.front().volume;
                for (std::size_t i = 1; i < player.mix.size(); ++i) {
                    info.sends.push_back(player.mix[i]);
                }
            }
            info.pitch_scale = player.pitch;
            info.filter_db = player.highshelf > 0.0F ? linear_to_db(player.highshelf) : 0.0F;
            info.occlusion = player.occlusion;
        }
        info.error = player.error;
        out.push_back(std::move(info));
    }
    for (const auto& [key, video] : state->videos) {
        if (video.id.empty() || (video.track < 0 && video.error.empty())) {
            continue;
        }
        PlayerInfo info;
        info.id = video.id;
        info.kind = kVideoPlayer;
        info.stream = video.stream;
        const bool playing = video.playback && state->server->playback(*video.playback) != nullptr;
        info.bus = state->server->bus_index(video.bus) >= 0 ? video.bus : "Master";
        info.voices = playing ? 1 : 0;
        info.paused = playing && video.paused;
        info.position = playing ? state->server->position(*video.playback) : 0.0;
        info.length = video.sound ? video.sound->length() : 0.0;
        info.volume = video.volume;
        info.pitch_scale = video.pitch;
        info.error = video.error;
        out.push_back(std::move(info));
    }
    std::ranges::sort(out, [](const PlayerInfo& a, const PlayerInfo& b) {
        return std::tie(a.id, a.kind) < std::tie(b.id, b.kind);
    });
    return out;
}

Result<Capture> capture(const world::World& world, std::string_view bus, double seconds, int slices,
                        bool frames) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "audio is not installed in this world");
    }
    const int index = state->server->bus_index(bus);
    if (index < 0) {
        std::vector<std::string> names;
        for (const BusSettings& each : state->server->layout().buses) {
            names.push_back(each.name);
        }
        std::string message = "no bus is named \"" + std::string(bus) + "\"";
        if (const std::string_view hint = closest_match(bus, names); !hint.empty()) {
            message += "; did you mean \"" + std::string(hint) + "\"?";
        }
        return make_error(ErrorCode::NotFound, std::move(message));
    }
    state->drain_history();
    const std::vector<History>& history = state->history[static_cast<std::size_t>(index)];
    const auto wanted =
        static_cast<std::size_t>(std::llround(std::max(seconds, 0.0) * state->server->mix_rate()));
    const std::size_t channels = std::max<std::size_t>(history.size(), 1);
    std::vector<std::vector<Frame>> pairs;
    pairs.reserve(history.size());
    for (const History& channel : history) {
        pairs.push_back(channel.last(wanted));
    }
    const std::size_t count = pairs.empty() ? 0 : pairs.front().size();
    std::vector<Frame> kept(count * channels);
    for (std::size_t k = 0; k < pairs.size(); ++k) {
        for (std::size_t i = 0; i < count && i < pairs[k].size(); ++i) {
            kept[(i * channels) + k] = pairs[k][i];
        }
    }

    Capture out;
    out.channels = static_cast<int>(channels);
    out.seconds = static_cast<double>(count) / state->server->mix_rate();
    float peak = 0.0F;
    double sum = 0.0;
    std::vector<double> speaker_sums(2 * channels);
    for (std::size_t i = 0; i < kept.size(); ++i) {
        const Frame& frame = kept[i];
        peak = std::max({peak, std::abs(frame.left), std::abs(frame.right)});
        const double left = static_cast<double>(frame.left) * frame.left;
        const double right = static_cast<double>(frame.right) * frame.right;
        sum += left + right;
        speaker_sums[2 * (i % channels)] += left;
        speaker_sums[(2 * (i % channels)) + 1] += right;
    }
    const auto rms_db = [](double squares, std::size_t samples) {
        return samples == 0 ? -200.0F
                            : static_cast<float>(level_db(static_cast<float>(
                                  std::sqrt(squares / static_cast<double>(samples)))));
    };
    out.peak_db = static_cast<float>(level_db(peak));
    out.rms_db = rms_db(sum, 2 * kept.size());
    if (channels > 1) {
        for (const double squares : speaker_sums) {
            out.speaker_rms_db.push_back(rms_db(squares, count));
        }
    }
    const auto slices_count =
        std::min<std::size_t>(static_cast<std::size_t>(std::max(slices, 0)), count);
    for (std::size_t s = 0; s < slices_count; ++s) {
        const std::size_t begin = s * count / slices_count * channels;
        const std::size_t end = (s + 1) * count / slices_count * channels;
        float slice_peak = 0.0F;
        for (std::size_t i = begin; i < end; ++i) {
            slice_peak = std::max({slice_peak, std::abs(kept[i].left), std::abs(kept[i].right)});
        }
        out.slice_peaks_db.push_back(static_cast<float>(level_db(slice_peak)));
    }
    if (frames) {
        out.frames = std::move(kept);
    }
    return out;
}

}
