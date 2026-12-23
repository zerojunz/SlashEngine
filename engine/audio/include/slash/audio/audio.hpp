// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_AudioStream;

namespace slash::audio {

inline constexpr std::string_view kStreamSuffix = ".audio.json";
inline constexpr std::string_view kBusLayoutSuffix = ".bus_layout.json";

struct Frame {
    float left = 0.0F;
    float right = 0.0F;

    friend bool operator==(const Frame&, const Frame&) = default;
};

enum class SpeakerMode : std::uint8_t { Stereo, Surround31, Surround51, Surround71 };

inline constexpr int kMaxChannels = 4;
using Volumes = std::array<Frame, kMaxChannels>;

[[nodiscard]] int channel_count(SpeakerMode mode);
[[nodiscard]] std::string_view speaker_mode_name(SpeakerMode mode);
[[nodiscard]] std::optional<SpeakerMode> parse_speaker_mode(std::string_view name);
[[nodiscard]] SpeakerMode speaker_mode_for_channels(int channels);
[[nodiscard]] std::vector<Frame> downmix_stereo(std::span<const Frame> frames, int pairs);

[[nodiscard]] float db_to_linear(float db);
[[nodiscard]] float linear_to_db(float linear);

struct Sound {
    enum class Format : std::uint8_t { Wav, Vorbis, Mp3 };
    Format format = Format::Wav;
    int mix_rate = 0;
    int channels = 0;
    std::int64_t frames = 0;
    std::uint64_t file_bytes = 0;
    bool streamed = false;
    std::vector<float> samples;
    std::string data;
    std::function<Result<std::unique_ptr<platform::ReadStream>>()> open_stream;
    std::size_t opener_bytes = 0;

    [[nodiscard]] double length() const {
        return mix_rate > 0 ? static_cast<double>(frames) / mix_rate : 0.0;
    }
};

inline constexpr std::uint64_t kAutoStreamBytes = 256ULL * 1024ULL;
inline constexpr std::int64_t kAutoStreamSeconds = 10;

[[nodiscard]] bool is_sound_path(std::string_view path);

[[nodiscard]] Result<Sound> decode_sound(std::string_view data, std::string_view path);
[[nodiscard]] Result<Sound> probe_sound_stream(std::unique_ptr<platform::ReadStream> stream,
                                               std::string_view path);

enum class LoadMode : std::uint8_t { Auto, Memory, Stream };
enum class LoopMode : std::uint8_t { Disabled, Forward, PingPong, Backward };

enum class PlaybackMode : std::uint8_t { RandomNoRepeats, Random, Sequential };

enum class AutoAdvance : std::uint8_t { Disabled, Enabled, ReturnToHold };
enum class TransitionFrom : std::uint8_t { Immediate, NextBeat, NextBar, End };
enum class TransitionTo : std::uint8_t { SamePosition, Start, PreviousPosition };
enum class FadeMode : std::uint8_t { Disabled, In, Out, Cross, Automatic };

enum class MixRateMode : std::uint8_t { Output, Input, Custom };

struct SoundGraph;

struct StreamFile {
    enum class Kind : std::uint8_t {
        Sound,
        Randomizer,
        Playlist,
        Synchronized,
        Interactive,
        Generator,
        Polyphonic,
        Microphone,
        Graph
    };

    std::string source;
    std::shared_ptr<const SoundGraph> graph;

    struct Entry {
        std::string stream;
        float weight = 1.0F;
        float volume_db = 0.0F;
    };
    std::vector<Entry> streams;

    struct Clip {
        std::string name;
        std::string stream;
        AutoAdvance auto_advance = AutoAdvance::Disabled;
        int next_clip = -1;
    };
    struct Transition {
        int from_clip = -1;
        int to_clip = -1;
        TransitionFrom from_time = TransitionFrom::NextBeat;
        TransitionTo to_time = TransitionTo::Start;
        FadeMode fade_mode = FadeMode::Automatic;
        float fade_beats = 1.0F;
        int filler_clip = -1;
        bool hold_previous = false;
    };
    std::vector<Clip> clips;
    std::vector<Transition> transitions;

    std::int64_t loop_begin = 0;
    std::int64_t loop_end = -1;
    double loop_offset = 0.0;
    double bpm = 0.0;
    int beat_count = 0;
    int bar_beats = 4;

    float random_pitch = 1.0F;
    float random_volume_offset_db = 0.0F;
    float fade_time = 0.3F;
    int initial_clip = 0;
    float mix_rate = 44100.0F;
    float buffer_length = 0.5F;
    int polyphony = 32;

    Kind kind = Kind::Sound;
    LoadMode load_mode = LoadMode::Auto;
    LoopMode loop_mode = LoopMode::Disabled;
    bool loop = false;
    PlaybackMode playback_mode = PlaybackMode::RandomNoRepeats;
    bool shuffle = false;
    MixRateMode mix_rate_mode = MixRateMode::Custom;
};

[[nodiscard]] std::string_view load_mode_name(LoadMode mode);
[[nodiscard]] std::string_view loop_mode_name(LoopMode mode);
[[nodiscard]] std::string_view playback_mode_name(PlaybackMode mode);

[[nodiscard]] int transition_index(std::span<const StreamFile::Transition> transitions, int from,
                                   int to);

[[nodiscard]] json::Value stream_file_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_stream_file(const json::Value& doc);
[[nodiscard]] Result<StreamFile> parse_stream_file(const json::Value& doc);

struct EffectSlot {
    std::string type;
    json::Value params;
    bool enabled = true;
};

struct BusSettings {
    std::string name;
    float volume_db = 0.0F;
    bool solo = false;
    bool mute = false;
    bool bypass_effects = false;
    std::string send = "Master";
    std::vector<EffectSlot> effects;
};

struct BusLayout {
    std::vector<BusSettings> buses;
};

[[nodiscard]] BusLayout default_bus_layout();
[[nodiscard]] json::Value bus_layout_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_bus_layout(const json::Value& doc);
[[nodiscard]] Result<BusLayout> parse_bus_layout(const json::Value& doc);

class EffectInstance;
class GeneratorPlayback;
class PolyphonicPlayback;
class Server;
class StreamDecoderPool;

struct ClipChange {
    std::string clip;
    std::string from;
    int transition = -1;
    bool filler = false;
    bool automatic = false;
    double waited = 0.0;
};
inline constexpr std::string_view kClipChanged = "clip_changed";
class Stream;

class Playback {
public:
    Playback() = default;
    virtual ~Playback() = default;
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;
    Playback(Playback&&) = delete;
    Playback& operator=(Playback&&) = delete;

    virtual void attach(Server& /*server*/) {}
    virtual void set_stream_async(bool /*enabled*/) {}
    virtual void start(double from_seconds) = 0;
    virtual void start_rt(double from_seconds) { start(from_seconds); }
    virtual void stop() = 0;
    [[nodiscard]] virtual bool is_playing() const = 0;
    [[nodiscard]] virtual bool is_ready() const { return is_playing(); }
    [[nodiscard]] virtual bool is_failed() const { return false; }
    [[nodiscard]] virtual bool has_error() const noexcept { return false; }
    [[nodiscard]] virtual std::string error_message() const { return {}; }
    [[nodiscard]] virtual bool is_waiting() const {
        return is_playing() && !is_ready() && !is_failed();
    }
    [[nodiscard]] virtual int mix_rendered_frames() const { return -1; }
    [[nodiscard]] virtual int mix_valid_frames() const { return -1; }
    [[nodiscard]] virtual double position() const = 0;
    [[nodiscard]] virtual int loop_count() const { return 0; }
    virtual int mix(Frame* buffer, float rate_scale, int frames) = 0;
    virtual void set_parameter(std::string_view /*name*/, const json::Value& /*value*/) {}
    [[nodiscard]] virtual json::Value parameter(std::string_view /*name*/) const { return {}; }
    [[nodiscard]] virtual std::string_view clip() const { return {}; }
    virtual void take_clip_changes(std::vector<ClipChange>& /*changes*/) {}
    [[nodiscard]] virtual GeneratorPlayback* generator() { return nullptr; }
    [[nodiscard]] virtual const GeneratorPlayback* generator() const { return nullptr; }
    [[nodiscard]] virtual PolyphonicPlayback* polyphonic() { return nullptr; }
    [[nodiscard]] virtual const PolyphonicPlayback* polyphonic() const { return nullptr; }
    [[nodiscard]] virtual std::uint64_t reset_epoch() const { return 0; }
    [[nodiscard]] virtual std::uint64_t produced_epoch() const { return reset_epoch(); }
    [[nodiscard]] virtual bool try_retire_on_short_mix() { return true; }
    [[nodiscard]] virtual std::size_t buffer_bytes() const { return 0; }
};

class GeneratorPlayback {
public:
    virtual bool push_frame(Frame frame) = 0;
    [[nodiscard]] virtual bool can_push_buffer(int frames) const = 0;
    virtual bool push_buffer(std::span<const Frame> frames) = 0;
    [[nodiscard]] virtual int frames_available() const = 0;
    [[nodiscard]] virtual int skips() const = 0;
    virtual void clear_buffer() = 0;

protected:
    ~GeneratorPlayback() = default;
};

class PolyphonicPlayback {
public:
    using StreamId = std::int64_t;
    static constexpr StreamId kInvalidId = -1;

    virtual StreamId play_stream(std::shared_ptr<const Stream> stream, double from_seconds,
                                 float volume_db, float pitch_scale) = 0;
    virtual void set_stream_volume(StreamId id, float volume_db) = 0;
    virtual void set_stream_pitch_scale(StreamId id, float pitch_scale) = 0;
    [[nodiscard]] virtual bool is_stream_playing(StreamId id) const = 0;
    virtual void stop_stream(StreamId id) = 0;
    [[nodiscard]] virtual int streams_playing() const = 0;
    [[nodiscard]] virtual int polyphony() const = 0;

protected:
    ~PolyphonicPlayback() = default;
};

class Stream {
public:
    Stream() = default;
    virtual ~Stream() = default;
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    Stream(Stream&&) = delete;
    Stream& operator=(Stream&&) = delete;

    [[nodiscard]] virtual std::unique_ptr<Playback> instantiate(int mix_rate,
                                                                std::uint32_t random) const = 0;
    [[nodiscard]] virtual double length() const = 0;
    [[nodiscard]] virtual double bpm() const { return 0.0; }
    [[nodiscard]] virtual int beat_count() const { return 0; }
    [[nodiscard]] virtual int bar_beats() const { return 0; }
    [[nodiscard]] virtual bool has_loop() const { return false; }
    [[nodiscard]] virtual bool is_monophonic() const { return false; }
    [[nodiscard]] virtual std::size_t buffer_bytes() const noexcept { return 0; }
};

[[nodiscard]] std::shared_ptr<const Stream> sound_stream(std::shared_ptr<const Sound> sound,
                                                         const StreamFile& settings = {});
[[nodiscard]] std::shared_ptr<const Stream>
randomizer_stream(std::vector<std::pair<std::shared_ptr<const Stream>, float>> streams,
                  const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream>
playlist_stream(std::vector<std::shared_ptr<const Stream>> streams, const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream>
synchronized_stream(std::vector<std::shared_ptr<const Stream>> streams, const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream>
interactive_stream(std::vector<std::shared_ptr<const Stream>> clips, const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream> generator_stream(const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream> polyphonic_stream(const StreamFile& settings);
[[nodiscard]] std::shared_ptr<const Stream> microphone_stream();

struct LoadedStream {
    std::shared_ptr<const Stream> stream;
    std::vector<asset::Handle<Sound>> sounds;
    std::vector<asset::Handle<StreamFile>> files;
    std::vector<std::uint64_t> versions;

    [[nodiscard]] bool stale() const;
};

[[nodiscard]] Result<LoadedStream> load_stream(asset::Assets& assets, std::string_view path);

struct BusVolume {
    std::string bus;
    Volumes volume{};

    friend bool operator==(const BusVolume&, const BusVolume&) = default;
};

class Server {
public:
    using PlaybackId = std::uint32_t;
    static constexpr int kMixStep = 512;
    static constexpr std::size_t kMaxVoices = 1024;
    static constexpr std::size_t kMaxInFlightLayouts = 64;
    static constexpr std::size_t kMaxCommandsPerStep = 256;

    enum class VoiceState : std::uint8_t {
        Inactive,
        Active,
        Paused,
        Stopping,
        Retiring,
        Finished,
        Busy
    };

    struct MixResult {
        std::size_t frames = 0;
        SpeakerMode speakers = SpeakerMode::Stereo;
    };

    struct HistoryBlockResult {
        std::size_t frames = 0;
        int channels = 0;
        bool gap = false;
    };

    explicit Server(int mix_rate, SpeakerMode speakers = SpeakerMode::Stereo);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    bool set_real_time(bool enabled);
    [[nodiscard]] bool real_time() const noexcept {
        return real_time_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t bind_consumer();
    bool unbind_consumer(std::uint64_t token);
    [[nodiscard]] bool consumer_bound() const noexcept {
        return rt_consumer_token_.load(std::memory_order_acquire) != 0;
    }
    bool set_history_seconds(double seconds);
    void pump_events();
    void pump_streams();
    [[nodiscard]] std::shared_ptr<StreamDecoderPool> stream_decoder_pool() const noexcept;
    [[nodiscard]] HistoryBlockResult drain_bus_history_block(int bus, std::span<Frame> out);
    [[nodiscard]] std::size_t retired_voice_count() const noexcept;
    [[nodiscard]] std::size_t retired_layout_count() const noexcept;
    [[nodiscard]] std::size_t in_flight_layout_count() const noexcept;
    enum class VoiceCategory : std::uint8_t { Standard, Video };

    struct StreamingMemorySnapshot {
        std::size_t video_bytes = 0;
        std::size_t video_voices = 0;
        std::size_t other_bytes = 0;
        std::size_t other_voices = 0;
    };

    [[nodiscard]] std::size_t streaming_buffer_bytes() const noexcept;
    [[nodiscard]] std::size_t streaming_voice_count() const noexcept;
    [[nodiscard]] std::size_t voice_buffer_bytes(PlaybackId id) const noexcept;
    [[nodiscard]] StreamingMemorySnapshot streaming_memory_snapshot() const noexcept;

    [[nodiscard]] int mix_rate() const noexcept { return mix_rate_; }
    [[nodiscard]] SpeakerMode speaker_mode() const noexcept {
        return speakers_.load(std::memory_order_acquire);
    }
    [[nodiscard]] int channel_count() const noexcept {
        return audio::channel_count(speaker_mode());
    }
    bool set_speaker_mode(SpeakerMode speakers);

    enum class BusField : std::uint8_t { VolumeDb, Mute, Solo, BypassEffects, EffectEnabled };

    bool set_layout(const BusLayout& layout);
    [[nodiscard]] const BusLayout& layout() const noexcept { return layout_; }
    [[nodiscard]] std::uint64_t layout_generation() const noexcept;
    [[nodiscard]] std::uint64_t bus_field_revision(int bus, BusField field, int effect = 0) const;
    [[nodiscard]] int bus_index(std::string_view name) const;
    bool set_bus_volume_db(int bus, float volume_db);
    bool set_bus_mute(int bus, bool mute);
    bool set_bus_solo(int bus, bool solo);
    bool set_bus_bypass_effects(int bus, bool bypass);
    bool set_bus_effect_enabled(int bus, int effect, bool enabled);
    [[nodiscard]] EffectInstance* effect_instance(int bus, int effect, std::string_view type,
                                                  int channel = 0);
    [[nodiscard]] Frame bus_peak_db(int bus, int channel = 0) const;

    PlaybackId start(std::unique_ptr<Playback> playback, const std::string& bus,
                     const Volumes& volume, double from_seconds, float pitch_scale,
                     bool paused = false, VoiceCategory category = VoiceCategory::Standard);
    bool set_channel_disable(float threshold_db, double seconds);
    bool stop(PlaybackId id);
    bool set_paused(PlaybackId id, bool paused);
    void set_bus_exclusive(PlaybackId id, const std::string& bus, const Volumes& volume);
    void set_bus_volumes(PlaybackId id, std::vector<BusVolume> buses);
    void set_highshelf(PlaybackId id, float linear_gain, float cutoff_hz);
    void set_pitch_scale(PlaybackId id, float pitch_scale);
    struct VoiceSnapshot {
        VoiceState state = VoiceState::Inactive;
        double position = 0.0;
        bool completed = false;
        bool failed = false;
    };
    [[nodiscard]] VoiceState voice_state(PlaybackId id) const;
    [[nodiscard]] VoiceSnapshot voice_snapshot(PlaybackId id) const;
    [[nodiscard]] std::string voice_error(PlaybackId id) const;
    void track_completion(PlaybackId id);
    void clear_completed(PlaybackId id);
    [[nodiscard]] bool is_active(PlaybackId id) const;
    [[nodiscard]] bool is_paused(PlaybackId id) const;
    [[nodiscard]] double position(PlaybackId id) const;
    void take_clip_changes(PlaybackId id, std::vector<ClipChange>& changes);
    void retain_clip_changes(PlaybackId id);
    void release_retained_id(PlaybackId id);
    void discard_clip_changes(PlaybackId id);
    [[nodiscard]] Playback* playback(PlaybackId id);
    [[nodiscard]] const Playback* playback(PlaybackId id) const;
    [[nodiscard]] std::size_t playback_count() const;

    void mix(std::span<Frame> out);
    void mix_realtime(std::span<Frame> out);
    [[nodiscard]] MixResult mix_realtime_chunk(std::span<Frame> out, int max_frames = -1);
    [[nodiscard]] MixResult mix_realtime_chunk(std::uint64_t token, std::span<Frame> out,
                                               int max_frames = -1);
    [[nodiscard]] std::uint64_t mixed_frames() const noexcept {
        return mixed_frames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t bus_name_lookups() const noexcept;

    using BusListener = std::function<void(int bus, int channel, std::span<const Frame> frames)>;
    void set_bus_listener(BusListener listener) { bus_listener_ = std::move(listener); }

    enum class InputSnapshotStatus : std::uint8_t { Empty, Ok, Busy };

    struct InputSnapshot {
        std::uint64_t generation = 0;
        std::uint64_t recorded = 0;
        std::uint64_t base = 0;
        bool active = false;
        InputSnapshotStatus status = InputSnapshotStatus::Empty;
    };

    void set_input_enabled(bool enabled);
    [[nodiscard]] bool input_enabled() const noexcept;
    bool set_input_active(bool active);
    [[nodiscard]] bool input_active() const noexcept;
    void push_input(std::span<const Frame> frames);
    [[nodiscard]] int input_frames_available() const;
    [[nodiscard]] int input_buffer_length_frames() const;
    [[nodiscard]] std::vector<Frame> input_frames(int frames);
    bool acquire_input();
    void release_input();
    [[nodiscard]] std::uint64_t input_recorded() const noexcept;
    [[nodiscard]] InputSnapshot input_snapshot() const noexcept;
    [[nodiscard]] bool try_read_input_frame(std::uint64_t generation, std::uint64_t index,
                                            Frame& out) const noexcept;
    [[nodiscard]] Frame input_frame(std::uint64_t index) const;

private:
    friend struct AudioRtTestAccess;
    friend struct ServerTestHooksAccess;

    struct InputSlot {
        std::atomic<std::uint64_t> tag{0};
        std::atomic<std::uint64_t> epoch{0};
        std::atomic<std::uint64_t> index{0};
        std::atomic<std::uint64_t> bits{0};
    };

    struct Input {
        std::unique_ptr<InputSlot[]> slots;
        std::size_t capacity = 0;
        std::size_t mask = 0;
        std::size_t logical_capacity = 0;
        std::atomic<std::uint64_t> state{0};
        std::atomic<std::uint64_t> head_seq{0};
        std::atomic<std::uint64_t> head_epoch{0};
        std::atomic<std::uint64_t> head_base{0};
        std::atomic<std::uint64_t> head_cursor{0};
        std::atomic<std::uint64_t> head_min_seq{0};
        std::atomic<std::uint64_t> read_seq{0};
        std::atomic<std::uint64_t> read_epoch{0};
        std::atomic<std::uint64_t> read_cursor{0};
        std::atomic<std::uint64_t> read_min_seq{0};
        std::mutex lifecycle_mutex_;
    };

    bool set_real_time_impl(bool enabled);
    [[nodiscard]] MixResult mix_realtime_chunk_impl(std::span<Frame> out, int max_frames);
    void mix_internal(std::span<Frame> out, bool drain_records, bool real_time_mode);

    struct Impl;
    std::unique_ptr<Impl> impl_;
    int mix_rate_;
    std::atomic<SpeakerMode> speakers_;
    std::atomic<bool> real_time_{false};
    std::atomic<std::uint64_t> rt_consumer_token_{0};
    BusLayout layout_;
    std::atomic<std::uint64_t> mixed_frames_{0};
    BusListener bus_listener_;
    Input input_;
};

struct Settings {
    std::string bus_layout;
    int mix_rate = 44100;
    float output_latency = 15.0F;
    float panning_strength_2d = 0.5F;
    float panning_strength_3d = 0.5F;
    std::optional<SpeakerMode> speaker_mode;
    float channel_disable_threshold_db = -60.0F;
    double history_seconds = 0.0;
    double channel_disable_time = 2.0;
    bool enable_input = false;
    std::string input_usage_description;

    friend bool operator==(const Settings&, const Settings&) = default;
};

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                                   std::string_view at);
[[nodiscard]] Settings parse_settings(const json::Value& settings);

void add_asset_types(asset::Assets& assets);

void install(world::World& world, asset::Assets& assets, const Settings& settings = {});
void set_settings(world::World& world, const Settings& settings);
[[nodiscard]] Settings settings(const world::World& world);
[[nodiscard]] Server* server(world::World& world);
[[nodiscard]] const Server* server(const world::World& world);

using Sink = std::function<void(std::span<const Frame> frames, SpeakerMode speakers)>;
void set_sink(world::World& world, Sink sink, SpeakerMode speakers = SpeakerMode::Stereo);

struct OutputBinding {
    std::function<void()> before_replace;
    std::function<void(Server&)> after_replace;
};
void set_output_binding(world::World& world, OutputBinding binding);

class InputDevice {
public:
    InputDevice() = default;
    virtual ~InputDevice() = default;
    InputDevice(const InputDevice&) = delete;
    InputDevice& operator=(const InputDevice&) = delete;
    InputDevice(InputDevice&&) = delete;
    InputDevice& operator=(InputDevice&&) = delete;

    virtual Result<void> start(int mix_rate) = 0;
    virtual void stop() = 0;
    virtual void read(std::span<Frame> frames) = 0;
    [[nodiscard]] virtual std::string name() const = 0;
};
void set_input_device(world::World& world, InputDevice* device);
Result<void> set_input_stream(world::World& world, std::string_view stream);
struct InputInfo {
    bool enabled = false;
    bool active = false;
    std::string source;
    std::string error;
    float peak_db = -200.0F;
};
[[nodiscard]] InputInfo input_info(const world::World& world);

void play(world::World& world, entt::entity entity, double from_seconds = 0.0);
void stop(world::World& world, entt::entity entity);
Result<void> play_stream(world::World& world, entt::entity entity, std::string_view stream,
                         double from_seconds = 0.0, float volume_db = 0.0F,
                         float pitch_scale = 1.0F);
[[nodiscard]] Playback* stream_playback(world::World& world, entt::entity entity);
[[nodiscard]] double playback_position(const world::World& world, entt::entity entity);
void set_recording(world::World& world, int bus, int effect, bool active);
struct RecordingAsks {
    std::optional<bool> active;
    bool restarts = false;
};
[[nodiscard]] RecordingAsks recording_asks(const world::World& world, int bus, int effect);

struct Snapshot {
    struct Request {
        std::string player;
        std::string stream;
        double from_seconds = 0.0;
        float volume_db = 0.0F;
        float pitch_scale = 1.0F;
        int polyphony = 32;
        bool play = true;
        std::int64_t track = 0;
    };
    struct Recording {
        int bus = 0;
        int effect = 0;
        bool active = false;
    };
    std::vector<Request> requests;
    std::vector<Recording> recordings;
    std::vector<BusSettings> buses;
    std::optional<std::string> input_stream;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

struct PlayerInfo {
    std::string id;
    std::string kind;
    std::string stream;
    std::string bus;
    int voices = 0;
    bool paused = false;
    double position = 0.0;
    double length = 0.0;
    Volumes volume{};
    std::vector<BusVolume> sends;
    float pitch_scale = 1.0F;
    float filter_db = 0.0F;
    float occlusion = 0.0F;
    std::string clip;
    std::string error;
    struct Generator {
        int frames_available = 0;
        int skips = 0;
    };
    std::optional<Generator> generator;
    struct Polyphonic {
        int playing = 0;
        int polyphony = 0;
    };
    std::optional<Polyphonic> polyphonic;
    int track_streams = 0;
};
[[nodiscard]] std::vector<PlayerInfo> players(const world::World& world);

class SdlInput final : public InputDevice {
public:
    SdlInput() = default;
    ~SdlInput() override;
    SdlInput(const SdlInput&) = delete;
    SdlInput& operator=(const SdlInput&) = delete;
    SdlInput(SdlInput&&) = delete;
    SdlInput& operator=(SdlInput&&) = delete;

    Result<void> start(int mix_rate) override;
    void stop() override;
    void read(std::span<Frame> frames) override;
    [[nodiscard]] std::string name() const override { return name_; }

private:
    void close();

    void* stream_ = nullptr;
    std::string name_ = "microphone";
    int latency_frames_ = 0;
    bool primed_ = false;
};

class SdlOutput {
public:
    [[nodiscard]] static Result<std::unique_ptr<SdlOutput>> open(int mix_rate,
                                                                 float output_latency_ms);
    [[nodiscard]] static Result<std::unique_ptr<SdlOutput>>
    open(Server& server, float output_latency_ms,
         std::optional<SpeakerMode> forced_speakers = std::nullopt);
    [[nodiscard]] SpeakerMode speaker_mode() const noexcept { return device_speakers_; }
    [[nodiscard]] int latency_frames() const noexcept { return latency_frames_; }
    [[nodiscard]] std::uint64_t put_failures() const noexcept {
        return put_failures_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool is_open() const noexcept { return stream_ != nullptr; }
    ~SdlOutput();
    SdlOutput(const SdlOutput&) = delete;
    SdlOutput& operator=(const SdlOutput&) = delete;
    SdlOutput(SdlOutput&&) = delete;
    SdlOutput& operator=(SdlOutput&&) = delete;

    void push(std::span<const Frame> frames, SpeakerMode speakers = SpeakerMode::Stereo);
    [[nodiscard]] Sink sink();
    void close();

private:
    SdlOutput() = default;
    static void audio_callback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int total_amount);
#ifdef SLASH_AUDIO_TEST_HOOKS
    friend struct SdlTestHooksAccess;
#endif

    void* stream_ = nullptr;
    Server* server_ = nullptr;
    std::uint64_t consumer_token_ = 0;
    int latency_frames_ = 0;
    SpeakerMode device_speakers_ = SpeakerMode::Stereo;
    SpeakerMode stream_speakers_ = SpeakerMode::Stereo;
    bool pull_mode_ = false;
    std::atomic<std::uint64_t> put_failures_{0};
    std::vector<Frame> pull_chunk_;
    std::vector<Frame> pull_expanded_;
    std::vector<Frame> push_expanded_;
};

struct Capture {
    double seconds = 0.0;
    float peak_db = -200.0F;
    float rms_db = -200.0F;
    std::vector<float> slice_peaks_db;
    int channels = 1;
    std::vector<float> speaker_rms_db;
    std::vector<Frame> frames;
};
[[nodiscard]] Result<Capture> capture(const world::World& world, std::string_view bus,
                                      double seconds, int slices, bool frames = false);

[[nodiscard]] std::string encode_wav(std::span<const Frame> frames, int mix_rate, int bits = 16,
                                     int pairs = 1);

}
