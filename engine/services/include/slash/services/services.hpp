#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/services/online.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::services {

enum class AdFormat : std::uint8_t { Banner, Interstitial, Rewarded };

enum class BannerPosition : std::uint8_t {
    BottomCenter,
    BottomLeft,
    BottomRight,
    TopCenter,
    TopLeft,
    TopRight,
    Center
};

struct Reward {
    std::string type;
    double amount = 0.0;

    friend bool operator==(const Reward&, const Reward&) = default;
};

struct Placement {
    std::string name;
    AdFormat format = AdFormat::Interstitial;
    BannerPosition position = BannerPosition::BottomCenter;
    std::map<std::string, std::string, std::less<>> ids;
    Reward reward;
    bool auto_load = true;

    friend bool operator==(const Placement&, const Placement&) = default;
};

enum class ProductType : std::uint8_t { Consumable, NonConsumable, Subscription };

struct Product {
    std::string id;
    ProductType type = ProductType::Consumable;
    std::string title;
    std::string description;
    std::string price;
    std::int64_t price_micros = 0;
    std::string currency;
    bool available = false;

    friend bool operator==(const Product&, const Product&) = default;
};

enum class Consent : std::uint8_t { Unknown, Granted, Denied };

enum class TrackingStatus : std::uint8_t {
    NotDetermined,
    Restricted,
    Denied,
    Authorized,
    Unavailable,
};

struct ConsentState {
    Consent analytics = Consent::Unknown;
    Consent personalized_ads = Consent::Unknown;

    friend bool operator==(const ConsentState&, const ConsentState&) = default;
};

struct Achievement {
    std::string name;
    std::map<std::string, std::string, std::less<>> ids;
    int steps = 0;

    friend bool operator==(const Achievement&, const Achievement&) = default;
};

enum class SortOrder : std::uint8_t { HighToLow, LowToHigh };

struct Leaderboard {
    std::string name;
    std::map<std::string, std::string, std::less<>> ids;
    SortOrder sort_order = SortOrder::HighToLow;

    friend bool operator==(const Leaderboard&, const Leaderboard&) = default;
};

struct AnalyticsEndpoint {
    enum class Format : std::uint8_t {
        Json,
        PostHog,
    };

    std::string url;
    Format format = Format::Json;
    std::string api_key;
    std::vector<std::pair<std::string, std::string>> headers;
    int batch_size = 20;
    double flush_seconds = 30.0;
    double session_minutes = 30;
    int max_queued = 1000;

    friend bool operator==(const AnalyticsEndpoint&, const AnalyticsEndpoint&) = default;
};

struct Funnel {
    std::string name;
    std::vector<std::string> steps;

    friend bool operator==(const Funnel&, const Funnel&) = default;
};

struct Settings {
    std::vector<Placement> placements;
    std::vector<Product> products;
    bool analytics_enabled = true;
    std::optional<AnalyticsEndpoint> analytics_endpoint;
    std::vector<Funnel> funnels;
    ConsentState consent;
    std::vector<Achievement> achievements;
    std::vector<Leaderboard> leaderboards;
    bool sign_in_at_start = true;
    std::string tracking_usage;

    friend bool operator==(const Settings&, const Settings&) = default;
};

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                                   std::string_view at);
[[nodiscard]] Settings parse_settings(const json::Value& settings);

[[nodiscard]] bool valid_event_name(std::string_view name);

[[nodiscard]] std::string_view format_name(AdFormat format);
[[nodiscard]] std::string_view position_name(BannerPosition position);
[[nodiscard]] std::optional<BannerPosition> parse_position(std::string_view name);
[[nodiscard]] std::string_view type_name(ProductType type);
[[nodiscard]] std::string_view consent_name(Consent consent);
[[nodiscard]] std::string_view tracking_name(TrackingStatus status);
[[nodiscard]] std::string_view sort_order_name(SortOrder order);

enum class PurchaseState : std::uint8_t { Purchased, Pending, Cancelled, Failed, Restored };

[[nodiscard]] std::string_view state_name(PurchaseState state);

[[nodiscard]] PurchaseState parse_purchase_state(std::string_view name);

struct Purchase {
    std::string product;
    std::string transaction;
    PurchaseState state = PurchaseState::Purchased;
    std::string receipt;
    std::string error;

    friend bool operator==(const Purchase&, const Purchase&) = default;
};

struct Player {
    std::string id;
    std::string name;

    friend bool operator==(const Player&, const Player&) = default;
};

struct AchievementProgress {
    std::string achievement;
    int steps = 0;
    bool unlocked = false;

    friend bool operator==(const AchievementProgress&, const AchievementProgress&) = default;
};

enum class TimeSpan : std::uint8_t { AllTime, Week, Today };
enum class Collection : std::uint8_t { Global, Friends };

[[nodiscard]] std::string_view span_name(TimeSpan span);
[[nodiscard]] std::string_view collection_name(Collection collection);

struct ScoreQuery {
    TimeSpan time = TimeSpan::AllTime;
    Collection collection = Collection::Global;
    int count = 10;

    friend bool operator==(const ScoreQuery&, const ScoreQuery&) = default;
};

struct Score {
    std::int64_t rank = 0;
    std::string player;
    std::string name;
    std::int64_t value = 0;

    friend bool operator==(const Score&, const Score&) = default;
};

struct Scores {
    ScoreQuery query;
    std::vector<Score> entries;
    std::optional<Score> player;
    std::int64_t total = 0;

    friend bool operator==(const Scores&, const Scores&) = default;
};

struct Report {
    enum class Kind : std::uint8_t {
        AdLoaded,
        AdFailed,
        AdShown,
        AdRewarded,
        AdClosed,
        Products,
        ProductsFailed,
        Purchase,
        FinishFailed,
        RestoreFinished,
        SignedIn,
        SignInFailed,
        AchievementsLoaded,
        AchievementFailed,
        ScoreSubmitted,
        ScoreFailed,
        ScoresLoaded,
        ScoresFailed,
        GamesUiClosed,
        AchievementUnlocked,
        Tracking,
    };
    Kind kind = Kind::AdLoaded;
    std::string placement;
    std::string error;
    Reward reward;
    std::vector<Product> products;
    services::Purchase purchase;
    std::string name;
    TrackingStatus tracking = TrackingStatus::NotDetermined;
    services::Player player;
    std::vector<AchievementProgress> achievements;
    std::int64_t score = 0;
    services::Scores scores;
};

class Reports {
public:
    void ad_loaded(std::string_view placement);
    void ad_failed(std::string_view placement, std::string_view error);
    void ad_shown(std::string_view placement);
    void ad_rewarded(std::string_view placement, Reward reward = {});
    void ad_closed(std::string_view placement);
    void products(std::vector<Product> products);
    void products_failed(std::string_view error);
    void purchase(Purchase purchase);
    void finish_failed(std::string_view product, std::string_view transaction,
                       std::string_view error);
    void restore_finished(std::string_view error = {});
    void signed_in(Player player);
    void sign_in_failed(std::string_view error);
    void achievements(std::vector<AchievementProgress> progress);
    void achievement_failed(std::string_view achievement, std::string_view error);
    void score_submitted(std::string_view leaderboard, std::int64_t score);
    void score_failed(std::string_view leaderboard, std::string_view error);
    void scores(std::string_view leaderboard, Scores scores);
    void scores_failed(std::string_view leaderboard, std::string_view error);
    void games_ui_closed();
    void tracking(TrackingStatus status);

    [[nodiscard]] std::vector<Report> take();

private:
    void add(Report report);

    std::mutex mutex_;
    std::vector<Report> queue_;
};

struct AdUnit {
    std::string placement;
    AdFormat format = AdFormat::Interstitial;
    std::string id;
    BannerPosition position = BannerPosition::BottomCenter;
};

class Backend {
public:
    Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    Backend(Backend&&) = delete;
    Backend& operator=(Backend&&) = delete;
    virtual ~Backend() = default;

    [[nodiscard]] virtual std::string_view name() const = 0;
    virtual void start(const std::shared_ptr<Reports>& reports) { (void)reports; }
    virtual void set_consent(const ConsentState& consent) { (void)consent; }
    virtual void poll() {}
};

class AdsBackend : public Backend {
public:
    virtual void load(const AdUnit& unit) = 0;
    virtual void show(const AdUnit& unit) = 0;
    virtual void hide(const AdUnit& unit) = 0;
    virtual void move(const AdUnit& unit) {
        hide(unit);
        show(unit);
    }
};

class AnalyticsBackend : public Backend {
public:
    virtual void log_event(std::string_view name, const json::Value& params) = 0;
    virtual void set_user_property(std::string_view name, std::string_view value) {
        (void)name;
        (void)value;
    }
    virtual void set_user_id(std::string_view id) { (void)id; }
    virtual void flush() {}
    [[nodiscard]] virtual json::Value status() const { return {}; }
};

class PurchasesBackend : public Backend {
public:
    virtual void fetch_products(std::span<const Product> catalog) = 0;
    virtual void purchase(const Product& product) = 0;
    virtual void finish(const Purchase& purchase, const Product& product) = 0;
    virtual void restore() = 0;
};

struct AchievementUnit {
    std::string achievement;
    std::string id;
    int steps = 0;
};

struct LeaderboardUnit {
    std::string leaderboard;
    std::string id;
    SortOrder sort_order = SortOrder::HighToLow;
};

class GamesBackend : public Backend {
public:
    virtual void sign_in(bool interactive) = 0;
    virtual void load_achievements(std::span<const AchievementUnit> units) = 0;
    virtual void unlock(const AchievementUnit& unit) = 0;
    virtual void set_steps(const AchievementUnit& unit, int steps) = 0;
    virtual void submit_score(const LeaderboardUnit& unit, std::int64_t score) = 0;
    virtual void load_scores(const LeaderboardUnit& unit, const ScoreQuery& query) = 0;
    virtual void show_achievements() = 0;
    virtual void show_leaderboards(const LeaderboardUnit* unit) = 0;
};

struct Backends {
    std::unique_ptr<AdsBackend> ads;
    std::vector<std::unique_ptr<AnalyticsBackend>> analytics;
    std::unique_ptr<PurchasesBackend> purchases;
    std::unique_ptr<GamesBackend> games;
    std::unique_ptr<OnlineBackend> online;
};

struct TestSettings {
    bool fill = true;
    int load_ticks = 1;
    int show_ticks = 1;
    bool watch_to_end = true;
    int purchase_ticks = 1;
    PurchaseState outcome = PurchaseState::Purchased;
    std::string error = "the payment was declined";
    std::map<std::string, double, std::less<>> prices;
    bool accept_sign_in = true;
    std::string player = "Player";
    int games_ticks = 1;
    std::map<std::string, std::vector<Score>, std::less<>> scores;
    TrackingStatus tracking = TrackingStatus::Authorized;

    friend bool operator==(const TestSettings&, const TestSettings&) = default;
};

void install(world::World& world, Settings settings = {});
void merge_backends(Backends& into, Backends from, std::string_view source);

void set_backends(world::World& world, Backends backends);
void stop(world::World& world);
void use_test_backend(world::World& world, TestSettings settings = {});
[[nodiscard]] bool testing(const world::World& world);
[[nodiscard]] const TestSettings* test_settings(const world::World& world);
[[nodiscard]] Result<void> set_test_settings(world::World& world, TestSettings settings);
[[nodiscard]] Result<void> complete_pending(world::World& world, PurchaseState outcome);

[[nodiscard]] const Settings* settings(const world::World& world);

enum class AdStatus : std::uint8_t { Unloaded, Loading, Loaded, Showing, Failed };
[[nodiscard]] std::string_view status_name(AdStatus status);
[[nodiscard]] Result<void> load_ad(world::World& world, std::string_view name);
[[nodiscard]] Result<void> show_ad(world::World& world, std::string_view name);
[[nodiscard]] Result<void> hide_ad(world::World& world, std::string_view name);
[[nodiscard]] Result<void> set_banner_position(world::World& world, std::string_view name,
                                               BannerPosition position);
[[nodiscard]] AdStatus ad_status(const world::World& world, std::string_view placement);
[[nodiscard]] bool is_ad_loaded(const world::World& world, std::string_view placement);

[[nodiscard]] Result<void> log_event(world::World& world, std::string_view name,
                                     const json::Value& params = {});
[[nodiscard]] Result<void> set_user_property(world::World& world, std::string_view name,
                                             std::string_view value);
void set_user_id(world::World& world, std::string_view id);
void flush_analytics(world::World& world);

[[nodiscard]] Result<void> buy(world::World& world, std::string_view id);
[[nodiscard]] Result<void> finish(world::World& world, std::string_view transaction);
[[nodiscard]] Result<void> restore_purchases(world::World& world);
[[nodiscard]] const Product* product(const world::World& world, std::string_view id);
[[nodiscard]] bool owns(const world::World& world, std::string_view product);
[[nodiscard]] std::vector<Purchase> unfinished(const world::World& world);

enum class SignIn : std::uint8_t { SignedOut, SigningIn, SignedIn, Failed };
[[nodiscard]] std::string_view sign_in_name(SignIn status);
[[nodiscard]] Result<void> sign_in(world::World& world);
[[nodiscard]] SignIn sign_in_status(const world::World& world);
[[nodiscard]] const Player* player(const world::World& world);
[[nodiscard]] Result<void> unlock_achievement(world::World& world, std::string_view name);
[[nodiscard]] Result<void> increment_achievement(world::World& world, std::string_view name,
                                                 int steps = 1);
[[nodiscard]] const AchievementProgress* achievement(const world::World& world,
                                                     std::string_view name);
[[nodiscard]] Result<void> submit_score(world::World& world, std::string_view leaderboard,
                                        std::int64_t score);
[[nodiscard]] std::optional<std::int64_t> best_score(const world::World& world,
                                                     std::string_view leaderboard);
[[nodiscard]] Result<void> load_scores(world::World& world, std::string_view leaderboard,
                                       ScoreQuery query = {});
[[nodiscard]] Result<void> show_achievements(world::World& world);
[[nodiscard]] Result<void> show_leaderboards(world::World& world,
                                             std::string_view leaderboard = {});

void set_consent(world::World& world, ConsentState consent);
[[nodiscard]] ConsentState consent(const world::World& world);
Result<void> request_tracking(world::World& world);
[[nodiscard]] TrackingStatus tracking_status(const world::World& world);

struct ServiceEvent {
    std::string kind;
    std::string id;
    Reward reward;
    Purchase purchase;
    std::string error;
    std::vector<std::string> available;
    services::Player player;
    std::vector<std::string> unlocked;
    std::int64_t score = 0;
    services::Scores scores;
    int step = 0;
};
[[nodiscard]] std::span<const ServiceEvent> events(const world::World& world);

[[nodiscard]] json::Value backends_json(const world::World& world);

[[nodiscard]] json::Value state_json(const world::World& world, std::size_t analytics_events);

struct Snapshot {
    std::shared_ptr<const void> data;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

}
