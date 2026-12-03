// The eos package's backends: the Epic player, achievements and leaderboards (the games
// backend), and lobbies with voice rooms (the online backend), through Epic Online Services from
// the developer's own copy of the EOS SDK. Calls finish in their callbacks, which
// EOS_Platform_Tick runs each tick on the game's thread.

#include "slash/services/services.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <eos_achievements.h>
#include <eos_auth.h>
#include <eos_connect.h>
#include <eos_leaderboards.h>
#include <eos_lobby.h>
#include <eos_rtc.h>
#include <eos_rtc_audio.h>
#include <eos_sdk.h>
#include <eos_stats.h>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// windows.h first: shellapi.h needs its types.
#include <shellapi.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#endif

// The game's ids, from the product's pages in the Epic Developer Portal, given to the export in
// the environment (see the package's keys).
#ifndef SLASH_EOS_PRODUCT_ID
#define SLASH_EOS_PRODUCT_ID ""
#endif
#ifndef SLASH_EOS_SANDBOX_ID
#define SLASH_EOS_SANDBOX_ID ""
#endif
#ifndef SLASH_EOS_DEPLOYMENT_ID
#define SLASH_EOS_DEPLOYMENT_ID ""
#endif
#ifndef SLASH_EOS_CLIENT_ID
#define SLASH_EOS_CLIENT_ID ""
#endif
#ifndef SLASH_EOS_CLIENT_SECRET
#define SLASH_EOS_CLIENT_SECRET ""
#endif
#ifndef SLASH_EOS_PRODUCT_NAME
#define SLASH_EOS_PRODUCT_NAME ""
#endif

namespace slash_eos {

// The exchange code the Epic Games Launcher passes a game it starts ("-AUTH_PASSWORD=<code>" with
// "-AUTH_TYPE=exchangecode"), or "" when the game wasn't started by the launcher.
std::string exchange_code(std::span<const std::string> args) {
    constexpr std::string_view kPassword = "-AUTH_PASSWORD=";
    constexpr std::string_view kType = "-AUTH_TYPE=";
    std::string code;
    std::string type;
    for (const std::string& arg : args) {
        if (arg.starts_with(kPassword)) {
            code = arg.substr(kPassword.size());
        } else if (arg.starts_with(kType)) {
            type = arg.substr(kType.size());
        }
    }
    std::ranges::transform(type, type.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; });
    return type == "exchangecode" ? code : std::string();
}

namespace {

namespace json = slash::json;
namespace services = slash::services;

// This process's arguments, as the launcher gave them.
std::vector<std::string> program_arguments() {
    std::vector<std::string> args;
#if defined(_WIN32)
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 0; wide != nullptr && i < count; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        std::string arg(static_cast<std::size_t>(std::max(size, 1)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, arg.data(), size, nullptr, nullptr);
        arg.resize(arg.empty() ? 0 : arg.size() - 1);
        args.push_back(std::move(arg));
    }
    LocalFree(wide);
#elif defined(__APPLE__)
    char** argv = *_NSGetArgv();
    for (int i = 0; i < *_NSGetArgc(); ++i) {
        args.emplace_back(argv[i]);
    }
#else
    std::ifstream in("/proc/self/cmdline", std::ios::binary);
    for (std::string arg; std::getline(in, arg, '\0');) {
        args.push_back(std::move(arg));
    }
#endif
    return args;
}

constexpr std::string_view kNotRunning =
    "Epic Online Services didn't start: export the game with EOS_PRODUCT_ID, EOS_SANDBOX_ID, "
    "EOS_DEPLOYMENT_ID, EOS_CLIENT_ID and EOS_CLIENT_SECRET set, from the product's pages in the "
    "Epic Developer Portal";
constexpr std::string_view kSignedOut = "sign the player in with Epic first";

std::string result_text(EOS_EResult result) {
    return EOS_EResult_ToString(result);
}

std::string id_text(EOS_ProductUserId id) {
    char text[EOS_PRODUCTUSERID_MAX_LENGTH + 1] = {};
    std::int32_t size = static_cast<std::int32_t>(std::size(text));
    return EOS_ProductUserId_ToString(id, text, &size) == EOS_Success ? std::string(text)
                                                                      : std::string();
}

// A call's completion, carried through EOS as the call's ClientData.
template <typename Info>
struct Call {
    std::function<void(const Info&)> done;
};

template <typename Info>
void* call(std::function<void(const Info&)> done) {
    return new Call<Info>{std::move(done)}; // NOLINT(cppcoreguidelines-owning-memory): finish
}

// Every call's callback: runs its completion once EOS says the call is over, then frees it.
template <typename Info>
void EOS_CALL finish(const Info* info) {
    if (EOS_EResult_IsOperationComplete(info->ResultCode) == EOS_FALSE) {
        return; // EOS retries and calls back again
    }
    const std::unique_ptr<Call<Info>> pending(static_cast<Call<Info>*>(info->ClientData));
    pending->done(*info);
}

// The EOS platform and the player's login, which the package's games and online backends share.
// The first backend to poll ticks the platform, so it ticks once a tick.
class EpicSession {
public:
    // Told "" once the player is signed in, or why they aren't.
    using Done = std::function<void(const std::string& error)>;

    EpicSession() {
        EOS_InitializeOptions init{};
        init.ApiVersion = EOS_INITIALIZE_API_LATEST;
        const std::string_view product_name = SLASH_EOS_PRODUCT_NAME;
        init.ProductName = product_name.empty() ? "Game" : SLASH_EOS_PRODUCT_NAME;
        init.ProductVersion = "1";
        const EOS_EResult initialized = EOS_Initialize(&init);
        if (initialized != EOS_Success && initialized != EOS_AlreadyConfigured) {
            return;
        }
        initialized_ = initialized == EOS_Success;
        // Lobbies' voice rooms need the RTC interface, which exists only with RTCOptions.
        EOS_Platform_RTCOptions rtc{};
        rtc.ApiVersion = EOS_PLATFORM_RTCOPTIONS_API_LATEST;
        rtc.BackgroundMode = EOS_RTCBM_LeaveRooms;
        EOS_Platform_Options options{};
        options.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
        options.ProductId = SLASH_EOS_PRODUCT_ID;
        options.SandboxId = SLASH_EOS_SANDBOX_ID;
        options.DeploymentId = SLASH_EOS_DEPLOYMENT_ID;
        options.ClientCredentials.ClientId = SLASH_EOS_CLIENT_ID;
        options.ClientCredentials.ClientSecret = SLASH_EOS_CLIENT_SECRET;
        options.bIsServer = EOS_FALSE;
        options.RTCOptions = &rtc;
        platform_ = EOS_Platform_Create(&options);
    }
    ~EpicSession() {
        if (platform_ != nullptr) {
            EOS_Platform_Release(platform_);
        }
        if (initialized_) {
            EOS_Shutdown();
        }
    }
    EpicSession(const EpicSession&) = delete;
    EpicSession& operator=(const EpicSession&) = delete;
    EpicSession(EpicSession&&) = delete;
    EpicSession& operator=(EpicSession&&) = delete;

    [[nodiscard]] EOS_HPlatform platform() const { return platform_; }
    [[nodiscard]] EOS_ProductUserId user() const { return user_; }
    [[nodiscard]] const services::Player& player() const { return player_; }

    void poll(const void* backend) {
        if (ticker_ == nullptr) {
            ticker_ = backend;
        }
        if (ticker_ == backend && platform_ != nullptr) {
            EOS_Platform_Tick(platform_);
        }
    }

    // Calls signed_in each time the player signs in, whichever backend asked.
    void listen(const void* backend, std::function<void()> signed_in) {
        listeners_.emplace_back(backend, std::move(signed_in));
    }

    // Drops what a backend that is going away asked for.
    void forget(const void* backend) {
        if (ticker_ == backend) {
            ticker_ = nullptr;
        }
        std::erase_if(waiting_, [&](const auto& each) { return each.first == backend; });
        std::erase_if(listeners_, [&](const auto& each) { return each.first == backend; });
    }

    // The launcher's exchange code when it started the game; else the login EOS kept from the
    // last time, and when asked, Epic's account portal.
    void sign_in(const void* backend, bool interactive, Done done) {
        if (platform_ == nullptr) {
            done(std::string(kNotRunning));
            return;
        }
        if (user_ != nullptr) {
            done("");
            return;
        }
        waiting_.emplace_back(backend, std::move(done));
        if (waiting_.size() > 1) {
            portal_next_ = portal_next_ || interactive; // a login is under way
            return;
        }
        const std::string code = exchange_code(program_arguments());
        portal_next_ = code.empty() && interactive;
        if (!code.empty()) {
            log_in(EOS_LCT_ExchangeCode, code);
        } else {
            log_in(EOS_LCT_PersistentAuth, "");
        }
    }

private:
    void finished(const std::string& error) {
        auto waiting = std::move(waiting_);
        waiting_.clear();
        for (const auto& [backend, done] : waiting) {
            done(error);
        }
        if (error.empty()) {
            const auto listeners = listeners_;
            for (const auto& [backend, signed_in] : listeners) {
                signed_in();
            }
        }
    }

    // Logs the player in to their Epic account, then to the game's services with that account.
    void log_in(EOS_ELoginCredentialType type, const std::string& token) {
        EOS_Auth_Credentials credentials{};
        credentials.ApiVersion = EOS_AUTH_CREDENTIALS_API_LATEST;
        credentials.Type = type;
        credentials.Token = token.empty() ? nullptr : token.c_str();
        EOS_Auth_LoginOptions options{};
        options.ApiVersion = EOS_AUTH_LOGIN_API_LATEST;
        options.Credentials = &credentials;
        options.ScopeFlags = EOS_AS_BasicProfile;
        EOS_Auth_Login(
            EOS_Platform_GetAuthInterface(platform_), &options,
            call<EOS_Auth_LoginCallbackInfo>([this](const EOS_Auth_LoginCallbackInfo& info) {
                if (info.ResultCode == EOS_Success) {
                    connect(info.LocalUserId);
                } else if (portal_next_) {
                    portal_next_ = false;
                    log_in(EOS_LCT_AccountPortal, "");
                } else {
                    finished("Epic couldn't sign the player in: " + result_text(info.ResultCode));
                }
            }),
            finish<EOS_Auth_LoginCallbackInfo>);
    }

    // Logs the game's services in with the Epic account's ID token, making the player's
    // product user the first time.
    void connect(EOS_EpicAccountId account) {
        EOS_Auth_CopyIdTokenOptions copy{};
        copy.ApiVersion = EOS_AUTH_COPYIDTOKEN_API_LATEST;
        copy.AccountId = account;
        EOS_Auth_IdToken* token = nullptr;
        if (EOS_Auth_CopyIdToken(EOS_Platform_GetAuthInterface(platform_), &copy, &token) !=
            EOS_Success) {
            finished("Epic gave no ID token for the player");
            return;
        }
        EOS_Connect_Credentials credentials{};
        credentials.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
        credentials.Type = EOS_ECT_EPIC_ID_TOKEN;
        credentials.Token = token->JsonWebToken;
        EOS_Connect_LoginOptions options{};
        options.ApiVersion = EOS_CONNECT_LOGIN_API_LATEST;
        options.Credentials = &credentials;
        EOS_Connect_Login(
            EOS_Platform_GetConnectInterface(platform_), &options,
            call<EOS_Connect_LoginCallbackInfo>([this](const EOS_Connect_LoginCallbackInfo& info) {
                if (info.ResultCode == EOS_Success) {
                    signed_in(info.LocalUserId);
                } else if (info.ResultCode == EOS_InvalidUser) {
                    create_user(info.ContinuanceToken);
                } else {
                    finished("Epic couldn't sign the player in to the game: " +
                             result_text(info.ResultCode));
                }
            }),
            finish<EOS_Connect_LoginCallbackInfo>);
        EOS_Auth_IdToken_Release(token);
    }

    void create_user(EOS_ContinuanceToken continuance) {
        EOS_Connect_CreateUserOptions options{};
        options.ApiVersion = EOS_CONNECT_CREATEUSER_API_LATEST;
        options.ContinuanceToken = continuance;
        EOS_Connect_CreateUser(EOS_Platform_GetConnectInterface(platform_), &options,
                               call<EOS_Connect_CreateUserCallbackInfo>(
                                   [this](const EOS_Connect_CreateUserCallbackInfo& info) {
                                       if (info.ResultCode == EOS_Success) {
                                           signed_in(info.LocalUserId);
                                       } else {
                                           finished(
                                               "Epic couldn't make the player's game account: " +
                                               result_text(info.ResultCode));
                                       }
                                   }),
                               finish<EOS_Connect_CreateUserCallbackInfo>);
    }

    void signed_in(EOS_ProductUserId user) {
        user_ = user;
        player_.id = id_text(user);
        EOS_Connect_CopyProductUserInfoOptions options{};
        options.ApiVersion = EOS_CONNECT_COPYPRODUCTUSERINFO_API_LATEST;
        options.TargetUserId = user;
        EOS_Connect_ExternalAccountInfo* info = nullptr;
        if (EOS_Connect_CopyProductUserInfo(EOS_Platform_GetConnectInterface(platform_), &options,
                                            &info) == EOS_Success) {
            player_.name = info->DisplayName == nullptr ? "" : info->DisplayName;
            EOS_Connect_ExternalAccountInfo_Release(info);
        }
        finished("");
    }

    bool initialized_ = false;
    EOS_HPlatform platform_ = nullptr;
    EOS_ProductUserId user_ = nullptr;
    services::Player player_;
    const void* ticker_ = nullptr;
    bool portal_next_ = false;
    std::vector<std::pair<const void*, Done>> waiting_;
    std::vector<std::pair<const void*, std::function<void()>>> listeners_;
};

class EpicGames final : public services::GamesBackend {
public:
    explicit EpicGames(std::shared_ptr<EpicSession> session) : session_(std::move(session)) {}
    ~EpicGames() override { session_->forget(this); }
    EpicGames(const EpicGames&) = delete;
    EpicGames& operator=(const EpicGames&) = delete;
    EpicGames(EpicGames&&) = delete;
    EpicGames& operator=(EpicGames&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "epic"; }

    void start(const std::shared_ptr<services::Reports>& reports) override { reports_ = reports; }

    void poll() override { session_->poll(this); }

    void sign_in(bool interactive) override {
        session_->sign_in(this, interactive, [this](const std::string& error) {
            if (error.empty()) {
                reports_->signed_in(session_->player());
            } else {
                reports_->sign_in_failed(error);
            }
        });
    }

    // Epic's achievements are named by their ids, which are the game's names.
    void load_achievements(std::span<const services::AchievementUnit> units) override {
        if (!ready("", &services::Reports::achievement_failed)) {
            return;
        }
        std::vector<services::AchievementUnit> wanted(units.begin(), units.end());
        EOS_Achievements_QueryDefinitionsOptions definitions{};
        definitions.ApiVersion = EOS_ACHIEVEMENTS_QUERYDEFINITIONS_API_LATEST;
        definitions.LocalUserId = user();
        EOS_Achievements_QueryDefinitions(
            achievements(), &definitions,
            call<EOS_Achievements_OnQueryDefinitionsCompleteCallbackInfo>(
                [this,
                 wanted](const EOS_Achievements_OnQueryDefinitionsCompleteCallbackInfo& info) {
                    if (info.ResultCode != EOS_Success) {
                        reports_->achievement_failed("", "Epic couldn't load the achievements: " +
                                                             result_text(info.ResultCode));
                        return;
                    }
                    query_player(wanted);
                }),
            finish<EOS_Achievements_OnQueryDefinitionsCompleteCallbackInfo>);
    }

    void unlock(const services::AchievementUnit& unit) override {
        if (!ready(unit.achievement, &services::Reports::achievement_failed)) {
            return;
        }
        const std::string achievement = unit.achievement;
        const char* ids[] = {achievement.c_str()};
        EOS_Achievements_UnlockAchievementsOptions options{};
        options.ApiVersion = EOS_ACHIEVEMENTS_UNLOCKACHIEVEMENTS_API_LATEST;
        options.UserId = user();
        options.AchievementIds = ids;
        options.AchievementsCount = 1;
        EOS_Achievements_UnlockAchievements(
            achievements(), &options,
            call<EOS_Achievements_OnUnlockAchievementsCompleteCallbackInfo>(
                [this, achievement](
                    const EOS_Achievements_OnUnlockAchievementsCompleteCallbackInfo& info) {
                    if (info.ResultCode != EOS_Success) {
                        reports_->achievement_failed(achievement,
                                                     missing("achievement", achievement, info));
                    }
                }),
            finish<EOS_Achievements_OnUnlockAchievementsCompleteCallbackInfo>);
    }

    // Epic counts progress in a stat: the steps go to the stat named like the achievement, whose
    // threshold in the Portal unlocks it; reaching the achievement's steps unlocks it here too.
    void set_steps(const services::AchievementUnit& unit, int steps) override {
        if (!ready(unit.achievement, &services::Reports::achievement_failed)) {
            return;
        }
        const std::string achievement = unit.achievement;
        ingest(achievement, steps, [this, achievement](EOS_EResult result) {
            if (result != EOS_Success) {
                reports_->achievement_failed(
                    achievement, "Epic has no stat \"" + achievement +
                                     "\" counting the achievement's steps (" + result_text(result) +
                                     "); add one named like it in the Portal");
            }
        });
        if (steps >= unit.steps) {
            unlock(unit);
        }
    }

    // A score goes to the stat named like the leaderboard, which the leaderboard ranks.
    void submit_score(const services::LeaderboardUnit& unit, std::int64_t score) override {
        if (!ready(unit.leaderboard, &services::Reports::score_failed)) {
            return;
        }
        if (score < std::numeric_limits<std::int32_t>::min() ||
            score > std::numeric_limits<std::int32_t>::max()) {
            reports_->score_failed(unit.leaderboard, "Epic stats hold 32-bit scores");
            return;
        }
        const std::string leaderboard = unit.leaderboard;
        ingest(leaderboard, static_cast<std::int32_t>(score),
               [this, leaderboard, score](EOS_EResult result) {
                   if (result != EOS_Success) {
                       reports_->score_failed(leaderboard,
                                              "Epic has no stat \"" + leaderboard +
                                                  "\" for the leaderboard (" + result_text(result) +
                                                  "); rank the leaderboard by a stat named "
                                                  "like it in the Portal");
                   } else {
                       reports_->score_submitted(leaderboard, score);
                   }
               });
    }

    void load_scores(const services::LeaderboardUnit& unit,
                     const services::ScoreQuery& query) override {
        if (!ready(unit.leaderboard, &services::Reports::scores_failed)) {
            return;
        }
        if (query.time != services::TimeSpan::AllTime) {
            reports_->scores_failed(unit.leaderboard,
                                    "Epic leaderboards keep the scores of the time window set in "
                                    "the Portal; load all_time");
            return;
        }
        if (query.collection != services::Collection::Global) {
            reports_->scores_failed(unit.leaderboard, "Epic leaderboards load global ranks only");
            return;
        }
        const std::string leaderboard = unit.leaderboard;
        EOS_Leaderboards_QueryLeaderboardRanksOptions options{};
        options.ApiVersion = EOS_LEADERBOARDS_QUERYLEADERBOARDRANKS_API_LATEST;
        options.LeaderboardId = leaderboard.c_str();
        options.LocalUserId = user();
        EOS_Leaderboards_QueryLeaderboardRanks(
            leaderboards(), &options,
            call<EOS_Leaderboards_OnQueryLeaderboardRanksCompleteCallbackInfo>(
                [this, leaderboard, count = query.count](
                    const EOS_Leaderboards_OnQueryLeaderboardRanksCompleteCallbackInfo& info) {
                    if (info.ResultCode != EOS_Success) {
                        reports_->scores_failed(leaderboard,
                                                missing("leaderboard", leaderboard, info));
                        return;
                    }
                    reports_->scores(leaderboard, read_ranks(count));
                }),
            finish<EOS_Leaderboards_OnQueryLeaderboardRanksCompleteCallbackInfo>);
    }

    // EOS has no achievements or leaderboards screens of its own: games draw theirs.
    void show_achievements() override { reports_->games_ui_closed(); }

    void show_leaderboards(const services::LeaderboardUnit* unit) override {
        (void)unit;
        reports_->games_ui_closed();
    }

private:
    [[nodiscard]] EOS_HAchievements achievements() const {
        return EOS_Platform_GetAchievementsInterface(platform());
    }
    [[nodiscard]] EOS_HLeaderboards leaderboards() const {
        return EOS_Platform_GetLeaderboardsInterface(platform());
    }

    // Whether calls can go to EOS; reports why not through failed, with name.
    bool ready(std::string_view name,
               void (services::Reports::*failed)(std::string_view, std::string_view)) {
        if (platform() == nullptr) {
            ((*reports_).*failed)(name, kNotRunning);
            return false;
        }
        if (user() == nullptr) {
            ((*reports_).*failed)(name, kSignedOut);
            return false;
        }
        return true;
    }

    template <typename Info>
    static std::string missing(std::string_view what, std::string_view name, const Info& info) {
        return "Epic has no " + std::string(what) + " with the id \"" + std::string(name) + "\" (" +
               result_text(info.ResultCode) + "); give it the game's name in the Portal";
    }

    // The player's progress with each wanted achievement, once EOS has the definitions.
    void query_player(std::vector<services::AchievementUnit> wanted) {
        EOS_Achievements_QueryPlayerAchievementsOptions options{};
        options.ApiVersion = EOS_ACHIEVEMENTS_QUERYPLAYERACHIEVEMENTS_API_LATEST;
        options.TargetUserId = user();
        options.LocalUserId = user();
        EOS_Achievements_QueryPlayerAchievements(
            achievements(), &options,
            call<EOS_Achievements_OnQueryPlayerAchievementsCompleteCallbackInfo>(
                [this, wanted = std::move(wanted)](
                    const EOS_Achievements_OnQueryPlayerAchievementsCompleteCallbackInfo& info) {
                    if (info.ResultCode != EOS_Success) {
                        reports_->achievement_failed("", "Epic couldn't load the player's "
                                                         "achievements: " +
                                                             result_text(info.ResultCode));
                        return;
                    }
                    reports_->achievements(read_progress(wanted));
                }),
            finish<EOS_Achievements_OnQueryPlayerAchievementsCompleteCallbackInfo>);
    }

    std::vector<services::AchievementProgress>
    read_progress(const std::vector<services::AchievementUnit>& wanted) {
        std::vector<services::AchievementProgress> progress;
        for (const services::AchievementUnit& unit : wanted) {
            EOS_Achievements_CopyPlayerAchievementByAchievementIdOptions options{};
            options.ApiVersion = EOS_ACHIEVEMENTS_COPYPLAYERACHIEVEMENTBYACHIEVEMENTID_API_LATEST;
            options.TargetUserId = user();
            options.LocalUserId = user();
            options.AchievementId = unit.achievement.c_str();
            EOS_Achievements_PlayerAchievement* achievement = nullptr;
            const EOS_EResult copied = EOS_Achievements_CopyPlayerAchievementByAchievementId(
                achievements(), &options, &achievement);
            if (copied != EOS_Success) {
                reports_->achievement_failed(unit.achievement,
                                             "Epic has no achievement with the id \"" +
                                                 unit.achievement + "\" (" + result_text(copied) +
                                                 "); give it the game's name in the Portal");
                continue;
            }
            services::AchievementProgress done;
            done.achievement = unit.achievement;
            done.unlocked =
                achievement->UnlockTime != EOS_ACHIEVEMENTS_ACHIEVEMENT_UNLOCKTIME_UNDEFINED;
            done.steps = done.unlocked
                             ? unit.steps
                             : static_cast<int>(std::lround(achievement->Progress * unit.steps));
            EOS_Achievements_PlayerAchievement_Release(achievement);
            if (done.unlocked || done.steps > 0) {
                progress.push_back(std::move(done));
            }
        }
        return progress;
    }

    // Adds amount to the player's stat, then calls done with EOS's answer.
    void ingest(const std::string& stat, std::int32_t amount,
                std::function<void(EOS_EResult)> done) {
        EOS_Stats_IngestData data{};
        data.ApiVersion = EOS_STATS_INGESTDATA_API_LATEST;
        data.StatName = stat.c_str();
        data.IngestAmount = amount;
        EOS_Stats_IngestStatOptions options{};
        options.ApiVersion = EOS_STATS_INGESTSTAT_API_LATEST;
        options.LocalUserId = user();
        options.TargetUserId = user();
        options.Stats = &data;
        options.StatsCount = 1;
        EOS_Stats_IngestStat(
            EOS_Platform_GetStatsInterface(platform()), &options,
            call<EOS_Stats_IngestStatCompleteCallbackInfo>(
                [done = std::move(done)](const EOS_Stats_IngestStatCompleteCallbackInfo& info) {
                    done(info.ResultCode);
                }),
            finish<EOS_Stats_IngestStatCompleteCallbackInfo>);
    }

    // The best count of the ranks EOS loaded, with the player's own and how many there are.
    [[nodiscard]] services::Scores read_ranks(int count) const {
        services::Scores scores;
        EOS_Leaderboards_GetLeaderboardRecordCountOptions counting{};
        counting.ApiVersion = EOS_LEADERBOARDS_GETLEADERBOARDRECORDCOUNT_API_LATEST;
        const std::uint32_t records =
            EOS_Leaderboards_GetLeaderboardRecordCount(leaderboards(), &counting);
        scores.total = records;
        const std::uint32_t wanted = std::min(records, static_cast<std::uint32_t>(count));
        for (std::uint32_t i = 0; i < wanted; ++i) {
            EOS_Leaderboards_CopyLeaderboardRecordByIndexOptions options{};
            options.ApiVersion = EOS_LEADERBOARDS_COPYLEADERBOARDRECORDBYINDEX_API_LATEST;
            options.LeaderboardRecordIndex = i;
            EOS_Leaderboards_LeaderboardRecord* record = nullptr;
            if (EOS_Leaderboards_CopyLeaderboardRecordByIndex(leaderboards(), &options, &record) ==
                EOS_Success) {
                scores.entries.push_back(score_of(*record));
                EOS_Leaderboards_LeaderboardRecord_Release(record);
            }
        }
        EOS_Leaderboards_CopyLeaderboardRecordByUserIdOptions mine{};
        mine.ApiVersion = EOS_LEADERBOARDS_COPYLEADERBOARDRECORDBYUSERID_API_LATEST;
        mine.UserId = user();
        EOS_Leaderboards_LeaderboardRecord* record = nullptr;
        if (EOS_Leaderboards_CopyLeaderboardRecordByUserId(leaderboards(), &mine, &record) ==
            EOS_Success) {
            scores.player = score_of(*record);
            EOS_Leaderboards_LeaderboardRecord_Release(record);
        }
        return scores;
    }

    static services::Score score_of(const EOS_Leaderboards_LeaderboardRecord& record) {
        services::Score score;
        score.rank = record.Rank;
        score.player = id_text(record.UserId);
        score.name = record.UserDisplayName == nullptr ? "" : record.UserDisplayName;
        score.value = record.Score;
        return score;
    }

    [[nodiscard]] EOS_HPlatform platform() const { return session_->platform(); }
    [[nodiscard]] EOS_ProductUserId user() const { return session_->user(); }

    std::shared_ptr<EpicSession> session_;
    std::shared_ptr<services::Reports> reports_;
};

// The bucket a lobby made with no bucket goes in: EOS lobbies always have one.
constexpr std::string_view kDefaultBucket = "default";
// The member attribute that carries each member's display name, which EOS lobbies don't show.
constexpr std::string_view kNameAttribute = "name";

// An attribute as EOS holds it; it points into key and value, which must outlive it.
EOS_Lobby_AttributeData attribute_data(const std::string& key, const json::Value& value) {
    EOS_Lobby_AttributeData data{};
    data.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
    data.Key = key.c_str();
    if (value.is_bool()) {
        data.ValueType = EOS_AT_BOOLEAN;
        data.Value.AsBool = value.as_bool() ? EOS_TRUE : EOS_FALSE;
    } else if (value.is_int()) {
        data.ValueType = EOS_AT_INT64;
        data.Value.AsInt64 = value.as_int();
    } else if (value.is_double()) {
        data.ValueType = EOS_AT_DOUBLE;
        data.Value.AsDouble = value.as_double();
    } else {
        data.ValueType = EOS_AT_STRING;
        data.Value.AsUtf8 = value.as_string().c_str();
    }
    return data;
}

json::Value attribute_value(const EOS_Lobby_AttributeData& data) {
    switch (data.ValueType) {
    case EOS_AT_BOOLEAN:
        return data.Value.AsBool == EOS_TRUE;
    case EOS_AT_INT64:
        return data.Value.AsInt64;
    case EOS_AT_DOUBLE:
        return data.Value.AsDouble;
    case EOS_AT_STRING:
        return data.Value.AsUtf8 == nullptr ? "" : data.Value.AsUtf8;
    }
    return nullptr;
}

// Lobbies and their voice rooms, through EOS's Lobby and RTC interfaces. Each member's name is
// their "name" member attribute, which the player sets on entering a lobby.
class EpicOnline final : public services::OnlineBackend {
public:
    explicit EpicOnline(std::shared_ptr<EpicSession> session) : session_(std::move(session)) {}
    ~EpicOnline() override {
        if (platform() != nullptr && started_) {
            EOS_Lobby_RemoveNotifyLobbyUpdateReceived(lobbies(), update_notification_);
            EOS_Lobby_RemoveNotifyLobbyMemberUpdateReceived(lobbies(), member_notification_);
            EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(lobbies(), status_notification_);
        }
        for (const auto& [lobby, room] : rooms_) {
            EOS_RTCAudio_RemoveNotifyParticipantUpdated(audio(), room.notification);
        }
        session_->forget(this);
    }
    EpicOnline(const EpicOnline&) = delete;
    EpicOnline& operator=(const EpicOnline&) = delete;
    EpicOnline(EpicOnline&&) = delete;
    EpicOnline& operator=(EpicOnline&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "epic"; }

    // Logs the player in quietly; when that fails, the games backend's sign-in (which can open
    // Epic's account portal) logs the online service in too.
    void start(const std::shared_ptr<services::OnlineReports>& reports) override {
        reports_ = reports;
        if (platform() != nullptr) {
            started_ = true;
            EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions update{};
            update.ApiVersion = EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST;
            update_notification_ =
                EOS_Lobby_AddNotifyLobbyUpdateReceived(lobbies(), &update, this, on_lobby_update);
            EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions member{};
            member.ApiVersion = EOS_LOBBY_ADDNOTIFYLOBBYMEMBERUPDATERECEIVED_API_LATEST;
            member_notification_ = EOS_Lobby_AddNotifyLobbyMemberUpdateReceived(
                lobbies(), &member, this, on_member_update);
            EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions status{};
            status.ApiVersion = EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST;
            status_notification_ = EOS_Lobby_AddNotifyLobbyMemberStatusReceived(
                lobbies(), &status, this, on_member_status);
        }
        session_->listen(this, [this] { logged_in(); });
        session_->sign_in(this, false, [this](const std::string& error) {
            if (error.empty()) {
                logged_in();
            } else {
                reports_->login_failed(error);
            }
        });
    }

    void poll() override { session_->poll(this); }

    void create_lobby(const services::LobbySpec& spec) override {
        if (!ready("")) {
            return;
        }
        const std::string bucket = spec.bucket.empty() ? std::string(kDefaultBucket) : spec.bucket;
        EOS_Lobby_CreateLobbyOptions options{};
        options.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
        options.LocalUserId = user();
        options.MaxLobbyMembers = static_cast<std::uint32_t>(spec.max_members);
        options.PermissionLevel = spec.access == services::LobbyAccess::Public
                                      ? EOS_LPL_PUBLICADVERTISED
                                      : EOS_LPL_INVITEONLY;
        options.bPresenceEnabled = EOS_FALSE;
        options.bAllowInvites = EOS_TRUE;
        options.BucketId = bucket.c_str();
        options.bEnableRTCRoom = spec.voice ? EOS_TRUE : EOS_FALSE;
        options.bEnableJoinById = EOS_TRUE;
        EOS_Lobby_CreateLobby(
            lobbies(), &options,
            call<EOS_Lobby_CreateLobbyCallbackInfo>(
                [this,
                 attributes = spec.attributes](const EOS_Lobby_CreateLobbyCallbackInfo& info) {
                    if (info.ResultCode != EOS_Success) {
                        reports_->lobby_failed("", "Epic couldn't create the lobby: " +
                                                       result_text(info.ResultCode));
                        return;
                    }
                    entered(info.LobbyId, attributes);
                }),
            finish<EOS_Lobby_CreateLobbyCallbackInfo>);
    }

    void find_lobbies(const services::LobbyQuery& query) override {
        if (platform() == nullptr || user() == nullptr) {
            reports_->search_failed(platform() == nullptr ? kNotRunning : kSignedOut);
            return;
        }
        EOS_Lobby_CreateLobbySearchOptions options{};
        options.ApiVersion = EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST;
        options.MaxResults = static_cast<std::uint32_t>(std::max(query.max_results, 1));
        EOS_HLobbySearch search = nullptr;
        if (const EOS_EResult made = EOS_Lobby_CreateLobbySearch(lobbies(), &options, &search);
            made != EOS_Success) {
            reports_->search_failed("Epic couldn't search for lobbies: " + result_text(made));
            return;
        }
        const std::string bucket =
            query.bucket.empty() ? std::string(kDefaultBucket) : query.bucket;
        const std::string bucket_key = EOS_LOBBY_SEARCH_BUCKET_ID;
        EOS_EResult result = search_for(search, bucket_key, json::Value(bucket));
        for (const auto& [key, value] : query.attributes) {
            if (result == EOS_Success && !value.is_null()) {
                result = search_for(search, key, value);
            }
        }
        if (result != EOS_Success) {
            EOS_LobbySearch_Release(search);
            reports_->search_failed("Epic couldn't search for lobbies: " + result_text(result));
            return;
        }
        EOS_LobbySearch_FindOptions find{};
        find.ApiVersion = EOS_LOBBYSEARCH_FIND_API_LATEST;
        find.LocalUserId = user();
        EOS_LobbySearch_Find(search, &find,
                             call<EOS_LobbySearch_FindCallbackInfo>(
                                 [this, search](const EOS_LobbySearch_FindCallbackInfo& info) {
                                     if (info.ResultCode != EOS_Success) {
                                         reports_->search_failed(
                                             "Epic couldn't search for lobbies: " +
                                             result_text(info.ResultCode));
                                     } else {
                                         reports_->lobbies_found(found(search));
                                     }
                                     EOS_LobbySearch_Release(search);
                                 }),
                             finish<EOS_LobbySearch_FindCallbackInfo>);
    }

    void join_lobby(std::string_view lobby_id) override {
        const std::string id(lobby_id);
        if (!ready(id)) {
            return;
        }
        EOS_Lobby_JoinLobbyByIdOptions options{};
        options.ApiVersion = EOS_LOBBY_JOINLOBBYBYID_API_LATEST;
        options.LobbyId = id.c_str();
        options.LocalUserId = user();
        options.bPresenceEnabled = EOS_FALSE;
        EOS_Lobby_JoinLobbyById(lobbies(), &options,
                                call<EOS_Lobby_JoinLobbyByIdCallbackInfo>(
                                    [this, id](const EOS_Lobby_JoinLobbyByIdCallbackInfo& info) {
                                        if (info.ResultCode == EOS_Lobby_TooManyPlayers) {
                                            reports_->lobby_failed(id, "the lobby is full");
                                        } else if (info.ResultCode != EOS_Success) {
                                            reports_->lobby_failed(
                                                id, "Epic couldn't join the lobby: " +
                                                        result_text(info.ResultCode));
                                        } else {
                                            entered(id, {});
                                        }
                                    }),
                                finish<EOS_Lobby_JoinLobbyByIdCallbackInfo>);
    }

    void leave_lobby(std::string_view lobby_id) override {
        const std::string id(lobby_id);
        if (!ready(id)) {
            return;
        }
        EOS_Lobby_LeaveLobbyOptions options{};
        options.ApiVersion = EOS_LOBBY_LEAVELOBBY_API_LATEST;
        options.LocalUserId = user();
        options.LobbyId = id.c_str();
        EOS_Lobby_LeaveLobby(lobbies(), &options,
                             call<EOS_Lobby_LeaveLobbyCallbackInfo>(
                                 [this, id](const EOS_Lobby_LeaveLobbyCallbackInfo& info) {
                                     if (info.ResultCode != EOS_Success) {
                                         reports_->lobby_failed(id,
                                                                "Epic couldn't leave the lobby: " +
                                                                    result_text(info.ResultCode));
                                         return;
                                     }
                                     left(id, "left");
                                 }),
                             finish<EOS_Lobby_LeaveLobbyCallbackInfo>);
    }

    void set_lobby_attribute(std::string_view lobby_id, std::string_view key,
                             const json::Value& value) override {
        const std::string id(lobby_id);
        if (!ready(id)) {
            return;
        }
        update(
            id,
            [key = std::string(key), &value](EOS_HLobbyModification change) {
                if (value.is_null()) {
                    EOS_LobbyModification_RemoveAttributeOptions options{};
                    options.ApiVersion = EOS_LOBBYMODIFICATION_REMOVEATTRIBUTE_API_LATEST;
                    options.Key = key.c_str();
                    return EOS_LobbyModification_RemoveAttribute(change, &options);
                }
                const EOS_Lobby_AttributeData data = attribute_data(key, value);
                EOS_LobbyModification_AddAttributeOptions options{};
                options.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
                options.Attribute = &data;
                options.Visibility = EOS_LAT_PUBLIC;
                return EOS_LobbyModification_AddAttribute(change, &options);
            },
            [this, id](EOS_EResult result) {
                if (result == EOS_Lobby_NotOwner) {
                    reports_->lobby_failed(id, "only the lobby's owner can change its attributes");
                } else {
                    changed(id, result, "Epic couldn't change the lobby: ");
                }
            });
    }

    void set_member_attribute(std::string_view lobby_id, std::string_view key,
                              const json::Value& value) override {
        const std::string id(lobby_id);
        if (!ready(id)) {
            return;
        }
        update(
            id,
            [key = std::string(key), &value](EOS_HLobbyModification change) {
                return set_member(change, key, value);
            },
            [this, id](EOS_EResult result) {
                changed(id, result, "Epic couldn't change the player's attributes: ");
            });
    }

    void kick(std::string_view lobby_id, std::string_view player_id) override {
        const std::string id(lobby_id);
        if (!ready(id)) {
            return;
        }
        const std::string player(player_id);
        EOS_Lobby_KickMemberOptions options{};
        options.ApiVersion = EOS_LOBBY_KICKMEMBER_API_LATEST;
        options.LobbyId = id.c_str();
        options.LocalUserId = user();
        options.TargetUserId = EOS_ProductUserId_FromString(player.c_str());
        EOS_Lobby_KickMember(lobbies(), &options,
                             call<EOS_Lobby_KickMemberCallbackInfo>(
                                 [this, id](const EOS_Lobby_KickMemberCallbackInfo& info) {
                                     changed(id, info.ResultCode,
                                             "Epic couldn't remove the member: ");
                                 }),
                             finish<EOS_Lobby_KickMemberCallbackInfo>);
    }

    void set_input_muted(std::string_view lobby_id, bool muted) override {
        const std::string id(lobby_id);
        const std::string room = room_of(id);
        if (room.empty()) {
            return;
        }
        EOS_RTCAudio_UpdateSendingOptions options{};
        options.ApiVersion = EOS_RTCAUDIO_UPDATESENDING_API_LATEST;
        options.LocalUserId = user();
        options.RoomName = room.c_str();
        options.AudioStatus = muted ? EOS_RTCAS_Disabled : EOS_RTCAS_Enabled;
        EOS_RTCAudio_UpdateSending(
            audio(), &options,
            call<EOS_RTCAudio_UpdateSendingCallbackInfo>(
                [this, id, muted](const EOS_RTCAudio_UpdateSendingCallbackInfo& info) {
                    if (info.ResultCode == EOS_Success) {
                        muted_[id + "/" + id_text(user())] = muted;
                    }
                    changed(id, info.ResultCode, "Epic couldn't mute the microphone: ");
                }),
            finish<EOS_RTCAudio_UpdateSendingCallbackInfo>);
    }

    void set_player_muted(std::string_view lobby_id, std::string_view player_id,
                          bool muted) override {
        const std::string id(lobby_id);
        const std::string room = room_of(id);
        if (room.empty()) {
            return;
        }
        const std::string player(player_id);
        EOS_RTCAudio_UpdateReceivingOptions options{};
        options.ApiVersion = EOS_RTCAUDIO_UPDATERECEIVING_API_LATEST;
        options.LocalUserId = user();
        options.RoomName = room.c_str();
        options.ParticipantId = EOS_ProductUserId_FromString(player.c_str());
        options.bAudioEnabled = muted ? EOS_FALSE : EOS_TRUE;
        EOS_RTCAudio_UpdateReceiving(
            audio(), &options,
            call<EOS_RTCAudio_UpdateReceivingCallbackInfo>(
                [this, id, player, muted](const EOS_RTCAudio_UpdateReceivingCallbackInfo& info) {
                    if (info.ResultCode == EOS_Success) {
                        muted_[id + "/" + player] = muted;
                    }
                    changed(id, info.ResultCode, "Epic couldn't mute the member: ");
                }),
            finish<EOS_RTCAudio_UpdateReceivingCallbackInfo>);
    }

private:
    // A lobby's voice room, while the player is in it.
    struct Room {
        std::string name;
        std::uint64_t notification = 0;
    };

    [[nodiscard]] EOS_HPlatform platform() const { return session_->platform(); }
    [[nodiscard]] EOS_ProductUserId user() const { return session_->user(); }
    [[nodiscard]] EOS_HLobby lobbies() const { return EOS_Platform_GetLobbyInterface(platform()); }
    [[nodiscard]] EOS_HRTCAudio audio() const {
        return EOS_RTC_GetAudioInterface(EOS_Platform_GetRTCInterface(platform()));
    }

    void logged_in() {
        if (!logged_in_) {
            logged_in_ = true;
            reports_->logged_in(session_->player().id, session_->player().name);
        }
    }

    // Whether calls can go to EOS; reports why not as the lobby's failure.
    bool ready(const std::string& lobby_id) {
        if (platform() == nullptr || user() == nullptr) {
            reports_->lobby_failed(lobby_id, platform() == nullptr ? kNotRunning : kSignedOut);
            return false;
        }
        return true;
    }

    // The voice room of a lobby the player is in, or "" after reporting why there is none.
    std::string room_of(const std::string& lobby_id) {
        const auto it = rooms_.find(lobby_id);
        if (it == rooms_.end()) {
            reports_->lobby_failed(lobby_id, "the lobby has no voice room");
            return "";
        }
        return it->second.name;
    }

    static EOS_EResult search_for(EOS_HLobbySearch search, const std::string& key,
                                  const json::Value& value) {
        const EOS_Lobby_AttributeData data = attribute_data(key, value);
        EOS_LobbySearch_SetParameterOptions options{};
        options.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
        options.Parameter = &data;
        options.ComparisonOp = EOS_CO_EQUAL;
        return EOS_LobbySearch_SetParameter(search, &options);
    }

    static EOS_EResult set_member(EOS_HLobbyModification change, const std::string& key,
                                  const json::Value& value) {
        if (value.is_null()) {
            EOS_LobbyModification_RemoveMemberAttributeOptions options{};
            options.ApiVersion = EOS_LOBBYMODIFICATION_REMOVEMEMBERATTRIBUTE_API_LATEST;
            options.Key = key.c_str();
            return EOS_LobbyModification_RemoveMemberAttribute(change, &options);
        }
        const EOS_Lobby_AttributeData data = attribute_data(key, value);
        EOS_LobbyModification_AddMemberAttributeOptions options{};
        options.ApiVersion = EOS_LOBBYMODIFICATION_ADDMEMBERATTRIBUTE_API_LATEST;
        options.Attribute = &data;
        options.Visibility = EOS_LAT_PUBLIC;
        return EOS_LobbyModification_AddMemberAttribute(change, &options);
    }

    // Changes a lobby: change fills the modification, then done gets EOS's answer.
    void update(const std::string& lobby_id,
                const std::function<EOS_EResult(EOS_HLobbyModification)>& change,
                std::function<void(EOS_EResult)> done) {
        EOS_Lobby_UpdateLobbyModificationOptions options{};
        options.ApiVersion = EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST;
        options.LocalUserId = user();
        options.LobbyId = lobby_id.c_str();
        EOS_HLobbyModification modification = nullptr;
        EOS_EResult result = EOS_Lobby_UpdateLobbyModification(lobbies(), &options, &modification);
        if (result == EOS_Success) {
            result = change(modification);
        }
        if (result != EOS_Success) {
            if (modification != nullptr) {
                EOS_LobbyModification_Release(modification);
            }
            done(result);
            return;
        }
        EOS_Lobby_UpdateLobbyOptions lobby{};
        lobby.ApiVersion = EOS_LOBBY_UPDATELOBBY_API_LATEST;
        lobby.LobbyModificationHandle = modification;
        EOS_Lobby_UpdateLobby(
            lobbies(), &lobby,
            call<EOS_Lobby_UpdateLobbyCallbackInfo>(
                [done = std::move(done)](const EOS_Lobby_UpdateLobbyCallbackInfo& info) {
                    done(info.ResultCode);
                }),
            finish<EOS_Lobby_UpdateLobbyCallbackInfo>);
        EOS_LobbyModification_Release(modification);
    }

    // Reports a lobby as it is now after a change, or the change's failure.
    void changed(const std::string& lobby_id, EOS_EResult result, std::string_view failure) {
        if (result != EOS_Success) {
            reports_->lobby_failed(lobby_id, std::string(failure) + result_text(result));
            return;
        }
        refresh(lobby_id);
    }

    // The player created or joined a lobby: they show their name in it, the creator sets its
    // attributes, and the player enters its voice room.
    void entered(const std::string& lobby_id,
                 const std::map<std::string, json::Value, std::less<>>& attributes) {
        const std::string name_key(kNameAttribute);
        const json::Value name(session_->player().name);
        update(
            lobby_id,
            [&](EOS_HLobbyModification change) {
                EOS_EResult result = set_member(change, name_key, name);
                for (const auto& [key, value] : attributes) {
                    if (result != EOS_Success) {
                        break;
                    }
                    const EOS_Lobby_AttributeData data = attribute_data(key, value);
                    EOS_LobbyModification_AddAttributeOptions options{};
                    options.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
                    options.Attribute = &data;
                    options.Visibility = EOS_LAT_PUBLIC;
                    result = EOS_LobbyModification_AddAttribute(change, &options);
                }
                return result;
            },
            [this, lobby_id](EOS_EResult result) {
                joined_.insert(lobby_id);
                join_voice(lobby_id);
                std::optional<services::Lobby> lobby = read(lobby_id);
                if (!lobby) {
                    joined_.erase(lobby_id);
                    reports_->lobby_failed(lobby_id, "Epic lost the lobby");
                    return;
                }
                reports_->lobby_joined(std::move(*lobby));
                if (result != EOS_Success) {
                    reports_->lobby_failed(lobby_id, "Epic couldn't set the lobby's attributes: " +
                                                         result_text(result));
                }
            });
    }

    void join_voice(const std::string& lobby_id) {
        if (audio() == nullptr) {
            return;
        }
        EOS_Lobby_GetRTCRoomNameOptions options{};
        options.ApiVersion = EOS_LOBBY_GETRTCROOMNAME_API_LATEST;
        options.LobbyId = lobby_id.c_str();
        options.LocalUserId = user();
        char text[256] = {};
        std::uint32_t size = sizeof(text);
        if (EOS_Lobby_GetRTCRoomName(lobbies(), &options, text, &size) != EOS_Success) {
            return; // a lobby with no voice room
        }
        Room room;
        room.name = text;
        EOS_RTCAudio_AddNotifyParticipantUpdatedOptions participants{};
        participants.ApiVersion = EOS_RTCAUDIO_ADDNOTIFYPARTICIPANTUPDATED_API_LATEST;
        participants.LocalUserId = user();
        participants.RoomName = room.name.c_str();
        room.notification = EOS_RTCAudio_AddNotifyParticipantUpdated(audio(), &participants, this,
                                                                     on_participant_updated);
        rooms_[lobby_id] = std::move(room);
    }

    // The player is out of a lobby: why is "left", "kicked" or "closed".
    void left(const std::string& lobby_id, std::string_view why) {
        if (joined_.erase(lobby_id) == 0) {
            return;
        }
        if (const auto it = rooms_.find(lobby_id); it != rooms_.end()) {
            EOS_RTCAudio_RemoveNotifyParticipantUpdated(audio(), it->second.notification);
            rooms_.erase(it);
        }
        const std::string prefix = lobby_id + "/";
        std::erase_if(muted_, [&](const auto& each) { return each.first.starts_with(prefix); });
        std::erase_if(talking_, [&](const auto& each) { return each.first.starts_with(prefix); });
        reports_->lobby_left(lobby_id, why);
    }

    // Reports a lobby the player is in as EOS has it now.
    void refresh(const std::string& lobby_id) {
        if (!joined_.contains(lobby_id)) {
            return;
        }
        if (std::optional<services::Lobby> lobby = read(lobby_id)) {
            reports_->lobby_updated(std::move(*lobby));
        }
    }

    [[nodiscard]] std::optional<services::Lobby> read(const std::string& lobby_id) const {
        EOS_Lobby_CopyLobbyDetailsHandleOptions options{};
        options.ApiVersion = EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST;
        options.LobbyId = lobby_id.c_str();
        options.LocalUserId = user();
        EOS_HLobbyDetails details = nullptr;
        if (EOS_Lobby_CopyLobbyDetailsHandle(lobbies(), &options, &details) != EOS_Success) {
            return std::nullopt;
        }
        services::Lobby lobby = read(details);
        EOS_LobbyDetails_Release(details);
        return lobby;
    }

    // The public lobbies a search found with room for the player.
    [[nodiscard]] std::vector<services::Lobby> found(EOS_HLobbySearch search) const {
        std::vector<services::Lobby> lobbies;
        EOS_LobbySearch_GetSearchResultCountOptions counting{};
        counting.ApiVersion = EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST;
        const std::uint32_t count = EOS_LobbySearch_GetSearchResultCount(search, &counting);
        for (std::uint32_t i = 0; i < count; ++i) {
            EOS_LobbySearch_CopySearchResultByIndexOptions options{};
            options.ApiVersion = EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST;
            options.LobbyIndex = i;
            EOS_HLobbyDetails details = nullptr;
            if (EOS_LobbySearch_CopySearchResultByIndex(search, &options, &details) !=
                EOS_Success) {
                continue;
            }
            services::Lobby lobby = read(details);
            EOS_LobbyDetails_Release(details);
            if (std::cmp_less(lobby.members.size(), lobby.max_members)) {
                lobbies.push_back(std::move(lobby));
            }
        }
        return lobbies;
    }

    [[nodiscard]] services::Lobby read(EOS_HLobbyDetails details) const {
        services::Lobby lobby;
        EOS_LobbyDetails_CopyInfoOptions copy{};
        copy.ApiVersion = EOS_LOBBYDETAILS_COPYINFO_API_LATEST;
        EOS_LobbyDetails_Info* info = nullptr;
        if (EOS_LobbyDetails_CopyInfo(details, &copy, &info) == EOS_Success) {
            lobby.id = info->LobbyId == nullptr ? "" : info->LobbyId;
            lobby.owner = id_text(info->LobbyOwnerUserId);
            lobby.bucket = info->BucketId == nullptr ? "" : info->BucketId;
            lobby.max_members = static_cast<int>(info->MaxMembers);
            lobby.access = info->PermissionLevel == EOS_LPL_INVITEONLY
                               ? services::LobbyAccess::InviteOnly
                               : services::LobbyAccess::Public;
            lobby.voice = info->bRTCRoomEnabled == EOS_TRUE;
            EOS_LobbyDetails_Info_Release(info);
        }
        EOS_LobbyDetails_GetAttributeCountOptions counting{};
        counting.ApiVersion = EOS_LOBBYDETAILS_GETATTRIBUTECOUNT_API_LATEST;
        const std::uint32_t attributes = EOS_LobbyDetails_GetAttributeCount(details, &counting);
        for (std::uint32_t i = 0; i < attributes; ++i) {
            EOS_LobbyDetails_CopyAttributeByIndexOptions options{};
            options.ApiVersion = EOS_LOBBYDETAILS_COPYATTRIBUTEBYINDEX_API_LATEST;
            options.AttrIndex = i;
            EOS_Lobby_Attribute* attribute = nullptr;
            if (EOS_LobbyDetails_CopyAttributeByIndex(details, &options, &attribute) ==
                EOS_Success) {
                lobby.attributes[attribute->Data->Key] = attribute_value(*attribute->Data);
                EOS_Lobby_Attribute_Release(attribute);
            }
        }
        EOS_LobbyDetails_GetMemberCountOptions members{};
        members.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST;
        const std::uint32_t count = EOS_LobbyDetails_GetMemberCount(details, &members);
        for (std::uint32_t i = 0; i < count; ++i) {
            EOS_LobbyDetails_GetMemberByIndexOptions options{};
            options.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST;
            options.MemberIndex = i;
            const EOS_ProductUserId member = EOS_LobbyDetails_GetMemberByIndex(details, &options);
            if (member != nullptr) {
                lobby.members.push_back(read_member(details, member, lobby.id));
            }
        }
        return lobby;
    }

    [[nodiscard]] services::LobbyMember read_member(EOS_HLobbyDetails details,
                                                    EOS_ProductUserId user,
                                                    const std::string& lobby_id) const {
        services::LobbyMember member;
        member.id = id_text(user);
        EOS_LobbyDetails_GetMemberAttributeCountOptions counting{};
        counting.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERATTRIBUTECOUNT_API_LATEST;
        counting.TargetUserId = user;
        const std::uint32_t count = EOS_LobbyDetails_GetMemberAttributeCount(details, &counting);
        for (std::uint32_t i = 0; i < count; ++i) {
            EOS_LobbyDetails_CopyMemberAttributeByIndexOptions options{};
            options.ApiVersion = EOS_LOBBYDETAILS_COPYMEMBERATTRIBUTEBYINDEX_API_LATEST;
            options.TargetUserId = user;
            options.AttrIndex = i;
            EOS_Lobby_Attribute* attribute = nullptr;
            if (EOS_LobbyDetails_CopyMemberAttributeByIndex(details, &options, &attribute) !=
                EOS_Success) {
                continue;
            }
            json::Value value = attribute_value(*attribute->Data);
            if (kNameAttribute == attribute->Data->Key && value.is_string()) {
                member.name = value.as_string();
            } else {
                member.attributes[attribute->Data->Key] = std::move(value);
            }
            EOS_Lobby_Attribute_Release(attribute);
        }
        const std::string key = lobby_id + "/" + member.id;
        if (const auto it = talking_.find(key); it != talking_.end()) {
            member.talking = it->second;
        }
        if (const auto it = muted_.find(key); it != muted_.end()) {
            member.muted = it->second;
        }
        return member;
    }

    static void EOS_CALL on_lobby_update(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo* info) {
        static_cast<EpicOnline*>(info->ClientData)->refresh(info->LobbyId);
    }

    static void EOS_CALL
    on_member_update(const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo* info) {
        static_cast<EpicOnline*>(info->ClientData)->refresh(info->LobbyId);
    }

    static void EOS_CALL
    on_member_status(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo* info) {
        auto* self = static_cast<EpicOnline*>(info->ClientData);
        const std::string lobby_id = info->LobbyId;
        const bool me = id_text(info->TargetUserId) == id_text(self->user());
        if (me && info->CurrentStatus == EOS_LMS_KICKED) {
            self->left(lobby_id, "kicked");
        } else if (info->CurrentStatus == EOS_LMS_CLOSED) {
            self->left(lobby_id, "closed");
        } else {
            self->refresh(lobby_id);
        }
    }

    static void EOS_CALL
    on_participant_updated(const EOS_RTCAudio_ParticipantUpdatedCallbackInfo* info) {
        auto* self = static_cast<EpicOnline*>(info->ClientData);
        for (const auto& [lobby_id, room] : self->rooms_) {
            if (room.name != info->RoomName) {
                continue;
            }
            const std::string player = id_text(info->ParticipantId);
            const bool talking = info->bSpeaking == EOS_TRUE;
            self->talking_[lobby_id + "/" + player] = talking;
            self->reports_->talking(lobby_id, player, talking);
            return;
        }
    }

    std::shared_ptr<EpicSession> session_;
    std::shared_ptr<services::OnlineReports> reports_;
    bool started_ = false;
    bool logged_in_ = false;
    std::uint64_t update_notification_ = 0;
    std::uint64_t member_notification_ = 0;
    std::uint64_t status_notification_ = 0;
    std::set<std::string, std::less<>> joined_;
    std::map<std::string, Room, std::less<>> rooms_;
    std::map<std::string, bool, std::less<>> talking_; // by "lobby/player"
    std::map<std::string, bool, std::less<>> muted_;   // by "lobby/player"
};

} // namespace

// The package's register function: Epic Online Services are the game's games and online
// backends, sharing one platform and login.
void register_backends(slash::services::Backends& backends) {
    auto session = std::make_shared<EpicSession>();
    backends.games = std::make_unique<EpicGames>(session);
    backends.online = std::make_unique<EpicOnline>(std::move(session));
}

} // namespace slash_eos
