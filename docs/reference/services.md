# Services: ads, analytics, purchases, achievements, leaderboards and lobbies

A game shows ads, logs analytics events, sells products, signs the player in, unlocks
achievements and submits scores through one C++ API, `slash/services/services.hpp`, as Unity's
Ads, Analytics, In-App Purchasing and Social API. The game names its ad placements, products,
achievements and leaderboards in [`project.json`](project-format.md#services) and asks for them
by name; what happens comes back as events at a later tick, as input does. Backends do the work:

Status: current · Updated: 2026-11-27

| Backend | Runs | Used by |
| --- | --- | --- |
| Test | Ads load, purchases end and the player signs in as [`services.test`](commands.md#servicestest) says, with no account. Deterministic, so runs and replays repeat | Sessions: whatever `slash-cli` and `slash-mcp` run, `test.run` included |
| An SDK package's | Glue code over a vendor's SDK (an ad network, an analytics service) or the platform's store or games service implements `AdsBackend`, `AnalyticsBackend`, `PurchasesBackend` or `GamesBackend` | Exported games whose [SDK packages](sdk-format.md) register one |
| None | Ads fail to load with `no ads backend`, the store is unavailable (`no store`), sign-in fails with `no games backend`, and analytics events, achievement progress and scores are only kept | Exported games with no backend for that service |

## Ads

```cpp
#include "slash/services/services.hpp"
namespace services = slash::services;

// An ad that auto-loads is loaded at start and after each time it closes.
if (services::is_ad_loaded(world, "bonus")) {
    (void)services::show_ad(world, "bonus");
}
for (const services::ServiceEvent& event : services::events(world)) {
    if (event.kind == "ad_rewarded") {
        coins += static_cast<int>(event.reward.amount);
    }
}
```

A placement is `banner`, `interstitial` or `rewarded`. Its status is `unloaded`, `loading`,
`loaded`, `showing` or `failed`. `load_ad` starts loading (nothing happens if it is loading or
loaded already), `show_ad` shows a loaded ad and fails with a reason otherwise, and `hide_ad`
hides a banner. Interstitial and rewarded ads close on their own; then they must load again,
which placements with `auto_load` (the default) do by themselves. A banner shows until hidden,
at its placement's `position` (`bottom_center` unless the placement says otherwise), as Unity's
`BannerPosition`; `set_banner_position(world, placement, position)` changes where it shows next,
and moves a banner that shows now. `services.state` reports each banner's `position`.

Events, each also a world event with the placement as its ID:

| Event | Data | When |
| --- | --- | --- |
| `ad_loaded` | | The ad is ready to show |
| `ad_failed` | `error` | Loading or showing failed, e.g. `no fill` |
| `ad_shown` | | The ad is on screen |
| `ad_rewarded` | `type`, `amount` | The player watched a rewarded ad far enough to earn its reward. The network's reward, or the placement's `reward` when it gives none |
| `ad_closed` | | The ad is gone. A skipped rewarded ad closes with no `ad_rewarded` |

`personalized_ads` consent is passed to the ads backend, which shows non-personalized ads unless
it is `granted`.

## Analytics

```cpp
json::Value params;
params["level"] = 3;
params["won"] = true;
(void)services::log_event(world, "level_end", params);
(void)services::set_user_property(world, "class", "mage");
services::set_user_id(world, "player-7");
```

Event, param and user property names start with a letter and hold only letters, digits and
`_`, at most 40 of them. An event has at most 25 params, each a number, a boolean or a string of
at most 100 bytes. These are the strictest of the common analytics services' rules, so an event
that passes them is one any backend takes; one that breaks them is an error.

Every event is kept (the last 256) for [`services.state`](commands.md#servicesstate), which
says whether each was sent. Events go to the analytics backends only while
`services.analytics.enabled` is on and the player's `analytics` consent is `granted`. The user ID
and properties set before the player agrees are sent when they do. `flush_analytics` sends what
a backend has batched, as when the game goes to the background.

### Funnels

A funnel is the events a player goes through in order, as Unity Analytics' funnels, named in
`services.analytics.funnels`:

```json
"analytics": {"funnels": {"tutorial": ["tutorial_start", "first_jump", "tutorial_done"]}}
```

Each time the funnel's next step is logged, whether or not it is sent, the services emit a
`funnel_step` world event about the funnel (its ID) with `{"step", "steps"}`, step counting from
1, so a `playtest.run` counts how many runs finished a funnel. `services.state` gives each
funnel's `step` and `steps` under `analytics.funnels`. A step logged out of order doesn't count.
Servers work out funnels from the events themselves.

### Sending to your own server

With no SDK package, an exported game can send its events to a server the developer runs, such
as a self-hosted [PostHog](https://posthog.com) (MIT), or one of their own:

```json
"analytics": {"endpoint": {"url": "https://stats.example.com/v1/events", "batch_size": 20}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `url` | required | Where batches are POSTed: an `https://` URL, or `http://` for a server on the same machine |
| `format` | `json` | `json`, the engine's own (below), or `posthog`, PostHog's batch API (`/batch/`) |
| `api_key` | | PostHog's project API key, which only writes events, so it may ship in the game. Needed for `posthog` |
| `headers` | | More HTTP headers. They ship in the game, so no secrets |
| `batch_size` | `20` | Events sent together, 1 to 1000 |
| `flush_seconds` | `30` | The longest an event waits for its batch |
| `session_minutes` | `30` | A new session starts after this long without events |
| `max_queued` | `1000` | Unsent events kept; the oldest go first |

The endpoint backend (`services::make_endpoint_analytics`, `slash/services/endpoint.hpp`) runs
next to any SDK package's analytics backends, in windowed games only, so test runs send nothing.
It sends one batch at a time, when `batch_size` events wait, when the oldest has waited
`flush_seconds`, and when the game goes to the background. One the server doesn't take (it can't
be reached, or answers 408, 429 or 5xx) goes again after 1, 2, 4 and 8 minutes, then every 10;
one it refuses otherwise is dropped. Unsent events and the install's random device ID are kept in
`analytics.json` in the game's user folder (SDL's preferences path), so they survive a restart.
When the player takes back their consent, what waits is dropped.

Sessions are counted as Firebase counts them: the first event of a run, or the first after
`session_minutes` without events, starts one and logs `session_start` before it, and the
install's first session logs `first_open` before that. The `json` format's body:

```json
{"app": {"name": "Dungeon", "version": "1.2.0", "platform": "android"},
 "device": "7f3c...", "sent_at": "2026-10-30T12:00:05.000Z",
 "events": [{"event": "level_end", "params": {"won": true}, "time": "2026-10-30T12:00:04.512Z",
             "session": "a91e...", "seq": 42, "user_id": "player-7",
             "user_properties": {"class": "mage"}}]}
```

`seq` counts the install's events, so a server can tell a batch sent twice. In the `posthog`
format each event's `distinct_id` is the user ID or else the device's, its params are its
properties, with `$session_id`, `$device_id`, `$os`, `$app_name`, `$app_version` and the user
properties as `$set`. Web games POST through the browser, so the server must allow the game's
origin (CORS). Android exports of such games get the `INTERNET` permission. A game's summary
(`--ticks` runs) lists the backend's `device`, `session`, `queued`, `in_flight`, `sent`,
`dropped` and `last_status` under `services.analytics_status.endpoint`.

## Purchases

```cpp
(void)services::buy(world, "coins_100");
for (const services::ServiceEvent& event : services::events(world)) {
    if (event.kind == "purchase_completed") {
        grant(event.id);                                      // give the player what they paid for
        (void)services::finish(world, event.purchase.transaction); // then tell the store
    }
}
```

Products are `consumable` (bought again and again, such as coins), `non_consumable` (owned for
good, such as removing ads) or `subscription`. The store's details (`title`, `description`, the
localized `price`, `price_micros` and `currency`) arrive at start with `products_fetched`, and
`product(world, id)` returns them. `buy` starts a purchase and fails with a reason if it can't:
the products aren't fetched yet, the store doesn't sell it, a purchase of it is in progress or
pending, it has an unfinished purchase, or the player owns it already.

A completed purchase is unfinished until the game grants it and calls `finish` with its
transaction, as Unity IAP's `ConfirmPendingPurchase`. Stores require this: Google Play refunds a
purchase that isn't acknowledged within three days, and a consumable can't be bought again until
it is consumed. Unfinished purchases are delivered again at each start, so a game that quits
between paying and granting grants at the next start. `restore_purchases` delivers each owned
non-consumable and subscription again with the state `restored`, then `restore_finished`, as
an iOS game's Restore Purchases button needs. `owns(world, id)` says whether the player owns a
non-consumable or subscription.

| Event | Data | When |
| --- | --- | --- |
| `products_fetched` | `available`: product IDs | The store's details arrived |
| `products_failed` | `error` | The store is unavailable |
| `purchase_completed` | `transaction`, `state` (`purchased` or `restored`), `receipt` | Grant it, then `finish` it. `receipt` is what the game's server checks with the store |
| `finish_failed` | `product`, `transaction`, `error` | Finishing a purchase failed. `event.purchase` holds `product`, `transaction`, state `purchased` and `error`, and `event.error` matches `error`. The purchase goes back into `unfinished` so the game can call `finish` again |
| `purchase_pending` | `transaction` | Waiting on the player or a parent (Ask to Buy, cash payments). It completes or fails later |
| `purchase_cancelled` | | The player cancelled it |
| `purchase_failed` | `error` | The store refused it |
| `restore_finished` | `error` if it failed | `restore_purchases` is done |

### Stores

The engine ships a purchases backend for each platform store as an [SDK package](sdk-format.md),
which `slash-cli sdk add` (or the [`sdk.add`](commands.md#sdkadd) command) copies into the
project by name. An export preset's `sdks` picks the store it links, so each platform's build
gets its own.

```bash
slash-cli sdk add storekit --project my-game       # iOS and macOS
slash-cli sdk add play-billing --project my-game   # Android
slash-cli sdk lock --project my-game               # fetch and pin Google's library
```

| Package | Platforms | Store | Backend name |
| --- | --- | --- | --- |
| `storekit` | iOS, macOS | Apple's StoreKit (`SKProductsRequest`, `SKPaymentQueue`); links the StoreKit framework | `storekit` |
| `play-billing` | Android | Google Play Billing Library 8 | `google_play` |

Both follow the purchases rules above. StoreKit reports each transaction by its identifier, and
its `receipt` is the app's App Store receipt (base64) for the game's server to check with Apple;
a purchase waiting for Ask to Buy is `pending`, and `finish` finishes the transaction. Google
Play reports each purchase by its purchase token, which is also its `receipt` for the Google Play
Developer API; `finish` consumes a consumable and acknowledges anything else, and a subscription
is bought through its base plan, whose renewal price is its `price`. If consuming or acknowledging
fails with a retryable response code (`SERVICE_DISCONNECTED` `-1`, `SERVICE_UNAVAILABLE` `2`,
`ERROR` `6` or `NETWORK_ERROR` `12`), the backend retries up to three times with delays of 1, 2
and 4 seconds (four attempts in total). A non-retryable code or a failed Billing connection
reports `finish_failed` at once, leaving the purchase unfinished so it can be finished again. Play
Billing's library is Google's and not open source, so it is never part of the repository:
`sdk lock` fetches it from Google's Maven repository and pins it by SHA-256, and Android exports
merge it in.

## Achievements and leaderboards

```cpp
// At the end of a race:
(void)services::submit_score(world, "best_lap", lap_ms);
(void)services::unlock_achievement(world, "first_finish");
(void)services::increment_achievement(world, "ten_laps");
for (const services::ServiceEvent& event : services::events(world)) {
    if (event.kind == "achievement_unlocked") {
        show_toast(event.id);
    }
}
```

The player is signed in when the services start, as Google Play Games and Game Center sign a
returning player in when a game launches; `services.games.sign_in_at_start` turns that off for a
game that signs in from its own button, and `sign_in` asks (showing the platform's sign-in screen
if it needs to). A game with no achievements, no leaderboards and no games backend never signs
in. `sign_in_status` is `signed_out`, `signing_in`, `signed_in` or `failed`, and `player` returns
the signed-in player's ID and name.

An achievement unlocks at once (`unlock_achievement`) or, with `steps`, in steps
(`increment_achievement` adds them and unlocks it when they are all done), as Play Games'
incremental achievements; Game Center gets the progress as a percentage. `achievement_unlocked`
arrives once, at the tick after the unlock, and unlocking one already unlocked does nothing.
`submit_score` submits a score, and `best_score` returns the best the game submitted since the
services started, by the leaderboard's `sort_order` (`high_to_low`, or `low_to_high` for times).

Progress and scores made before the player signs in are kept and sent when they do: after
`signed_in`, the player's progress on the platform arrives with `achievements_loaded`, merged with
the game's (an achievement unlocked on another device stays unlocked, and progress the platform
lacks is sent to it), and the best score made while signed out is submitted.

`load_scores` loads a leaderboard's best `count` scores (1 to 25) over `all_time`, a `week` or
`today`, of every player (`global`) or the player's `friends`, and `show_achievements` and
`show_leaderboards` show the platform's screens over the game; all three need the player signed
in.

| Event | ID | Data | When |
| --- | --- | --- | --- |
| `signed_in` | The player's ID | `name` | The player signed in |
| `sign_in_failed` | | `error` | They didn't, or there is no games backend |
| `achievements_loaded` | | `unlocked`: names | Their progress arrived after signing in |
| `achievement_unlocked` | The achievement | | It unlocked now |
| `achievement_failed` | The achievement | `error` | The platform refused its progress |
| `score_submitted` | The leaderboard | `score` | The score is on the leaderboard |
| `score_failed` | The leaderboard | `error` | The leaderboard refused it |
| `scores_loaded` | The leaderboard | `time`, `collection`, `entries` (each `rank`, `player`, `name`, `score`), `player` (the player's own entry, if any), `total` | `load_scores` is done |
| `scores_failed` | The leaderboard | `error` | Loading them failed |
| `games_ui_closed` | | | The player closed the achievements or leaderboards screen |

### Steam

The engine's `steamworks` package is a games backend for Windows, macOS and Linux games sold on
Steam. It links the developer's own copy of the [Steamworks SDK](https://partner.steamgames.com/doc/sdk),
downloaded from Steamworks (behind its login) and found through `STEAMWORKS_SDK`, the SDK's
`sdk` folder, at export time; `steam_api64.dll` and `libsteam_api` ship beside the game.

```bash
slash-cli sdk add steamworks --project my-game
STEAMWORKS_SDK=~/steamworks/sdk slash-cli export windows --project my-game
```

| Service | Through Steam |
| --- | --- |
| Signing in | The Steam user running the game, by Steam ID and persona name. Steam signs them in, so it fails only when Steam isn't running or the game wasn't started from it (outside Steam, a `steam_appid.txt` with the app id beside the game lets it start) |
| Achievements | By their names, which must be their API names in Steamworks. `steps` show as Steam's progress notification and unlock the achievement when all are done; Steam keeps the counts in stats of its own, so `achievements_loaded` gives unlocked ones only |
| Leaderboards | By their names, which must be their names in Steamworks, with scores kept by the leaderboard's own sort. Scores are 32-bit; `load_scores` loads `all_time` only, with the player's own entry, and `friends` gives the player's friends with their global ranks |
| Screens | `show_achievements` opens the overlay's achievements page and `show_leaderboards` its stats page; `games_ui_closed` arrives when the overlay closes |
| Cloud saves | Steam Auto-Cloud, which needs no code: in Steamworks, sync the game's user folder, the one named after `project.json`'s `name` under the roots `WinAppDataRoaming`, `MacAppSupport` and `LinuxXdgDataHome` |

The backend's name is `steam`. Steam calls finish through the SDK's manual callback dispatch,
polled at the start of each tick on the game's thread.

### Epic Games Store

The engine's `eos` package is a games and online backend for Windows, macOS and Linux (x86_64)
games, sold
on the Epic Games Store or anywhere else, through Epic Online Services. It links the developer's
own copy of the [EOS SDK](https://dev.epicgames.com/docs/epic-online-services), downloaded from
the Epic Developer Portal and found through `EOS_SDK`, the SDK's `SDK` folder, at export time;
the `EOSSDK` library ships beside the game. The game's ids come from the environment at export
time, from the product's pages in the Portal: `EOS_PRODUCT_ID`, `EOS_SANDBOX_ID`,
`EOS_DEPLOYMENT_ID`, and `EOS_CLIENT_ID` and `EOS_CLIENT_SECRET` of a client with the GameClient
policy made for the game, whose secret Epic expects to ship in it (never the BuildPatchTool
client that [publish epic](cli.md#publish) uploads with). `EOS_PRODUCT_NAME` names the game in
EOS's logs.

```bash
slash-cli sdk add eos --project my-game
EOS_SDK=~/eos/SDK EOS_PRODUCT_ID=... EOS_SANDBOX_ID=... EOS_DEPLOYMENT_ID=... \
    EOS_CLIENT_ID=... EOS_CLIENT_SECRET=... slash-cli export windows --project my-game
```

| Service | Through Epic Online Services |
| --- | --- |
| Signing in | The Epic account, then the game's services with that account's ID token, by product user id and display name; a player new to the game gets a product user. A game the Epic Games Launcher starts signs in with the launcher's exchange code (`-AUTH_PASSWORD` with `-AUTH_TYPE=exchangecode`); elsewhere the login EOS kept from the last time signs the player in, and when the game asks (`interactive`), Epic's account portal opens |
| Achievements | By their names, which must be their ids in the Portal. `steps` go to the stat named like the achievement (make it with the `LATEST` or `MAX` aggregation, and give the achievement a threshold on it), and all of them unlock it; `achievements_loaded` gives unlocked ones and ones with progress |
| Leaderboards | By their names, which must be their ids in the Portal, each ranking the stat named like it; a score is ingested into that stat, so the stat's aggregation keeps the best. Scores are 32-bit; `load_scores` loads `all_time` (the time window set in the Portal) `global` ranks, with the player's own entry |
| Screens | EOS has no achievements or leaderboards screens, so `show_achievements` and `show_leaderboards` report `games_ui_closed` at once; games draw their own |
| [Lobbies](#lobbies-and-voice-chat) | EOS lobbies, joined by ID, public ones found by `bucket` (a lobby made with none goes in `default`) and attributes. EOS lobbies show no names, so each member's name is their `name` member attribute, which the player sets to their display name on entering. The online service logs in quietly when it starts; when that fails, the game's `sign_in` logs it in too |
| Voice | A lobby made with `voice` has an EOS RTC room: `voice_talking` follows its participants' speaking, `set_mic_muted` turns the player's sending off and `set_player_muted` their receiving of one member |

Both backends are named `epic` and share one EOS platform and login. EOS calls finish in their
callbacks, which `EOS_Platform_Tick` runs at the start of each tick on the game's thread. Exported without the ids, EOS doesn't start
and every call fails, naming the keys to set.

### GOG

The engine's `galaxy` package is a games backend for Windows and macOS games sold on GOG. It
links the developer's own copy of the [GOG Galaxy SDK](https://docs.gog.com/sdk/), downloaded
from the GOG Developer Portal and found through `GOG_GALAXY_SDK`, the SDK's folder (with
`Include` and `Libraries`), at export time; `Galaxy64.dll` and `libGalaxy64.dylib` ship beside
the game. The game's client comes from the environment at export time, from its page in the
Portal: `GOG_GALAXY_CLIENT_ID` and `GOG_GALAXY_CLIENT_SECRET`, which GOG expects to ship in the
game.

```bash
slash-cli sdk add galaxy --project my-game
GOG_GALAXY_SDK=~/gog/galaxy-sdk GOG_GALAXY_CLIENT_ID=... GOG_GALAXY_CLIENT_SECRET=... \
    slash-cli export windows --project my-game
```

| Service | Through GOG Galaxy |
| --- | --- |
| Signing in | The GOG Galaxy client's player, by Galaxy ID and persona name. Galaxy signs them in, so it fails only when the game wasn't started from GOG Galaxy, or Galaxy isn't running and signed in |
| Achievements | By their names, which must be their API keys in the Portal. `steps` go to the stat named like the achievement, and all of them unlock it; `achievements_loaded` gives unlocked ones and ones with steps in their stat |
| Leaderboards | By their names, which must be their API keys in the Portal, with scores kept by the leaderboard's own sort: a score no better than the player's best is reported as submitted and leaves the best. Scores are 32-bit; `load_scores` loads `all_time` `global` ranks, with the player's own entry |
| Screens | GOG's overlay has no achievements or leaderboards screens, so `show_achievements` and `show_leaderboards` report `games_ui_closed` at once; games draw their own |

The backend's name is `gog`. Galaxy calls finish in listeners, which `galaxy::api::ProcessData`
runs at the start of each tick on the game's thread.

## Lobbies and voice chat

A game's players meet in lobbies and talk in their voice rooms through
`slash/services/online.hpp`, as Epic Online Services' Lobby and RTC interfaces: the player logs
in to the online service when the services start, creates a lobby other players find by its
`bucket` and attributes, or joins one, sees who is in it and who is talking, and leaves. Each
request fails at once when it can't work (the player isn't logged in, isn't in that lobby, or
isn't its owner), and otherwise ends in an event at a later tick:

```cpp
#include "slash/services/online.hpp"

services::LobbySpec spec;
spec.bucket = "race:eu";
spec.max_members = 4;
spec.attributes = {{"track", json::Value("canyon")}};
if (auto made = services::create_lobby(world, spec); !made) {
    log::warn("no lobby", {{"error", made.error().message}});
}

for (const services::OnlineEvent& event : services::online_events(world)) {
    if (event.kind == "member_joined") {
        // event.data["name"] joined lobby event.id
    }
}
```

| Call | What it does |
| --- | --- |
| `create_lobby(world, spec)` | A lobby the player owns: `bucket`, `max_members` (1 to 64), `access` (`Public`, which searches find, or `InviteOnly`), `voice` (a voice room for its members) and `attributes` |
| `find_lobbies(world, query)` | Public lobbies in `bucket` with room for the player whose attributes equal `attributes`, at most `max_results` (10) |
| `join_lobby(world, id)`, `leave_lobby(world, id)` | Joins or leaves a lobby by ID |
| `set_lobby_attribute(world, id, key, value)` | The owner changes the lobby's attributes; a null value removes one |
| `set_member_attribute(world, id, key, value)` | The player changes their own attributes in the lobby, such as their car or team |
| `kick_member(world, id, player)` | The owner removes a member |
| `set_mic_muted(world, id, muted)`, `set_player_muted(world, id, player, muted)` | Mutes the player's microphone in a lobby's voice room, or another member for the player only |
| `lobbies(world)`, `lobby(world, id)`, `found_lobbies(world)` | The lobbies the player is in, with their members (each one's `talking` and `muted`), and those the last search found |
| `online_status(world)`, `online_player_id(world)` | The login: `LoggedOut`, `LoggingIn`, `LoggedIn` or `Failed` |

Attribute keys are names as analytics events' (a letter, then letters, digits and `_`, at most
40), and values strings of at most 256 bytes, numbers or booleans. Events, also world events of
the same kind with the lobby or player as their ID: `online_logged_in` (`name`),
`online_login_failed` (`error`), `lobby_joined` (`owner`, `members`), `member_joined` and
`member_left` (`player`, `name`), `lobby_updated`, `lobby_left` (`why`: `left`, `kicked`,
`closed` or the service's error), `lobby_failed` (`error`), `lobbies_found` (`lobbies`, their
IDs), `lobby_search_failed` (`error`) and `voice_talking` (`player`, `talking`).

The `online` system (priority -799, after `services`) takes what the backend reported since the
last tick. Sessions run the test online service: it logs the player in at once, with no event,
as `test-player` (named `player`, "Player"), or refuses them when `accept_login` is off; answers each request after `ticks` (1), hosts
the `lobbies` other players made (IDs `hosted-1`, `hosted-2` and so on, their first member the
owner), has the `joiners` join each lobby the player creates, one every `join_ticks` (60), and has
the `talkers` start talking a tick after they share a voice lobby with the player.
[`online.test`](commands.md#onlinetest) sets all that and makes the calls a game would;
[`online.state`](commands.md#onlinestate) shows the login and lobbies. Exported games with no
online backend fail every request with `no online backend`.

An SDK package's backend implements `OnlineBackend` (`create_lobby`, `find_lobbies`,
`join_lobby`, `leave_lobby`, `set_lobby_attribute`, `set_member_attribute`, `kick`,
`set_input_muted`, `set_player_muted`), as the `eos` package's does
([Epic Games Store](#epic-games-store)), and reports to the `OnlineReports` its `start` gets:
`logged_in` or `login_failed`, `lobby_joined`, `lobby_updated` (the whole lobby each time; the
engine works out who joined and left), `lobby_left`, `lobby_failed`, `lobbies_found`,
`search_failed` and `talking`. It goes in `Backends::online`, in C++ only.

## Consent

`ConsentState` holds two answers, each `unknown`, `granted` or `denied`: `analytics` gates
sending events, and `personalized_ads` tells ad backends whether they may personalize ads.
Both start as `project.json`'s `services.consent` (`unknown` unless set). The game asks the
player, keeps the answer in its save data and calls `set_consent` at each start; backends get
it at once.

```cpp
(void)services::request_tracking(world); // Apple's prompt, once, while the game is in front
for (const services::ServiceEvent& event : services::events(world)) {
    if (event.kind == "tracking_status") {
        // services::tracking_status(world) has the answer
    }
}
```

On iOS and macOS, a game that tracks the player across other companies' apps and websites (an
ad network's advertising ID, say) must first ask with Apple's App Tracking Transparency prompt,
as Unity's iOS 14 Support package's `RequestAuthorizationTracking` does. `request_tracking` shows
it; Apple shows it once per install, so later calls answer at once with what the player said.
The prompt shows `project.json`'s `services.consent.tracking_usage`, which exports put in the
app's `Info.plist` as `NSUserTrackingUsageDescription`, and without which `request_tracking`
fails there. The answer arrives as a `tracking_status` event with `status` (`authorized`,
`denied` or `restricted`), and `tracking_status(world)` keeps it, starting from what the player
said in an earlier run. Anything but `authorized` turns a granted `personalized_ads` consent to
`denied`. Other platforms have no prompt: the answer is `unavailable` a tick later, and consent
stays as the game set it. The test backend answers as `services.test`'s `tracking` says.

## The test backend

Sessions run every service on the test backend. It loads ads after `load_ticks` (1), or
fails them with `no fill`; shows interstitial and rewarded ads for `show_ticks` (1) and rewards
rewarded ones if `watch_to_end`; ends purchases after `purchase_ticks` (1) as `outcome` says
(`purchased`, `pending`, `cancelled` or `failed` with `error`); prices products at $0.99 unless
`prices` says otherwise; and gives transactions the IDs `test-1`, `test-2` and so on. Its games
service signs the player in after `games_ticks` (1) as `test-player`, named `player` ("Player"),
unless `accept_sign_in` is off; keeps their progress and best scores; ranks each leaderboard's
scores among the other players' `scores` gives it (`friends` holds only the player); and shows
its screens for `show_ticks`.
`complete_pending` ends pending purchases, as a parent approving or declining them. Its state is
part of the world's, so a failed command or a dry run leaves it as it was, and resetting the world
(as replays do) starts a fresh test store.

Exported games never use the test backend: it would hand out purchases for free.

## Writing a backend

A backend is a class an SDK package's [glue code](sdk-format.md#glue-code) adds, over the
vendor's SDK. Exports call the package's `register` function when the game starts, and C++ code
can set backends itself:

```cpp
class MyAnalytics : public services::AnalyticsBackend {
public:
    std::string_view name() const override { return "my_analytics"; }
    void log_event(std::string_view name, const json::Value& params) override {
        // Call the vendor's SDK.
    }
};

services::Backends backends;
backends.analytics.push_back(std::make_unique<MyAnalytics>());
services::set_backends(world, std::move(backends));
```

`start` hands a backend a `Reports` object, which it keeps and calls from any thread when the
SDK calls back: `ad_loaded`, `ad_failed`, `ad_shown`, `ad_rewarded`, `ad_closed`, `products`,
`products_failed`, `purchase`, `finish_failed`, `restore_finished`, `signed_in`, `sign_in_failed`,
`achievements`, `achievement_failed`, `score_submitted`, `score_failed`, `scores`,
`scores_failed` and `games_ui_closed`. The `services` system (priority -800, after
input and the GUI) takes the reports at the start of the next tick and turns them into events,
so the game sees them on its own thread, in order. `poll` runs at the start of each tick on the
game's thread, for SDKs that must be polled.

| Interface | Calls | Reports |
| --- | --- | --- |
| `AdsBackend` | `load`, `show` and `hide` an `AdUnit`: the placement, its format, its ad unit ID on this platform from the placement's `ids` and a banner's `position`; `move` a banner that shows (by default it hides it and shows it again) | `ad_loaded` or `ad_failed`; `ad_shown`, then `ad_rewarded` if earned and `ad_closed` |
| `AnalyticsBackend` | `log_event`, `set_user_property`, `set_user_id`, `flush` | Nothing |
| `PurchasesBackend` | `fetch_products` with the catalog, `purchase`, `finish` (acknowledge, or consume a consumable), `restore` | `products` or `products_failed`, then any unfinished purchases; each purchase's outcome; `finish_failed` if `finish` fails; restored purchases, then `restore_finished` |
| `GamesBackend` | `sign_in` (`interactive` is false at start), `load_achievements`, `unlock` and `set_steps` an `AchievementUnit` (its name, its ID on this platform and its steps), `submit_score` and `load_scores` on a `LeaderboardUnit`, `show_achievements`, `show_leaderboards` | `signed_in` or `sign_in_failed`; the player's progress with `achievements`; `achievement_failed` if the platform refuses progress; `score_submitted` or `score_failed`; `scores` or `scores_failed`; `games_ui_closed` |

Every backend also gets `set_consent` after `start` and whenever consent changes. Analytics
backends get `flush` when the game goes to the background (a phone may stop it there) and when
it quits, before the game lets go of its backends.

SDKs with only a Java or Objective-C API get backends in that language: a Java class
implementing `org.slashengine.services.AdsBackend`, `AnalyticsBackend`, `PurchasesBackend` or
`GamesBackend`, or an Objective-C class conforming to `SlashAdsBackend`,
`SlashAnalyticsBackend`, `SlashPurchasesBackend` or `SlashGamesBackend`
(`slash/services/apple.h`), which an SDK package names in its `backends`. The same calls reach
them, through JNI or the Objective-C runtime, and they report to a `Reports` (Java) or
`SlashServiceReports` (Objective-C) object from any thread. A banner shows through
`showBanner(placement, unitId, position)` (Java) or `showBanner:unitID:position:`
(Objective-C) and moves through `moveBanner`, which by default call `show`, and `hide` then
`showBanner`.

## Engine notes: Ads, analytics, purchases and achievements

`engine/services` is ads, analytics, in-app purchases, achievements and leaderboards behind one
API, as Unity's services and Social API
([docs/reference/services.md](services.md)). `project.json`'s `services` names
ad placements (banner, interstitial or rewarded, with each platform's ad unit ID and a banner's
`position`, as Unity's `BannerPosition`, which `set_banner_position` moves), products
(consumable, non-consumable or subscription), achievements (unlocked at once or in `steps`) and
leaderboards (`high_to_low` or `low_to_high`); games call `show_ad`, `log_event`, `buy`,
`finish`, `unlock_achievement`, `increment_achievement` and `submit_score` by those names and
read what happened from `services::events(world)` (also world events), which the `services`
system (priority -800) makes from what backends reported since the last tick. Backends
implement `AdsBackend`, `AnalyticsBackend`, `PurchasesBackend` and `GamesBackend` and report
through a thread-safe `Reports`; `set_backends` installs them. The player signs in at start,
as on Play Games and Game Center; progress and best scores made while signed out are kept and
sent once they sign in. Sessions run on the test backend (`use_test_backend`), whose ads,
purchases, sign-in and leaderboards behave as `services.test` says, and put its state back with
the world when a command fails or is a dry run; games with no backend fail ads, purchases and
sign-in and only keep events, progress and scores. Analytics events are checked against the
strictest common rules and sent only with the player's consent (`set_consent`); the steps of
`analytics.funnels` reached in order are `funnel_step` events, and `request_tracking` asks
Apple's App Tracking Transparency prompt (`src/apple.mm`; `src/tracking.hpp` elsewhere answers
`unavailable`), whose refusal denies personalized ads. With `analytics.endpoint`,
windowed games also send them to a server the developer runs: `src/endpoint.cpp`
(`make_endpoint_analytics`) batches them as the engine's JSON or PostHog's, with Firebase's
sessions, keeps what is unsent in the user folder and retries, POSTing through the
`HttpPoster` that `main.cpp` builds on `ai::post_in_background` (`SLASH_GAME_ANALYTICS`).
Stores are the engine's own SDK packages in `export/sdks/`, which `sdk add` copies in by name
(`exporter::builtin_sdk`): `storekit` (`SlashStoreKitPurchases.m`, StoreKit 1, which reaches
iOS 14 and macOS 11) and `play-billing` (`PlayBillingPurchases.java` over Play Billing Library 8,
fetched and pinned by `sdk lock`); CI exports both and checks the backend each game reports.
`services.state` shows it all. `examples/services` is a shop selling coins for watched ads and
purchases, `examples/achievements-and-leaderboards` a race with lap achievements and a
best-lap leaderboard, and `examples/analytics-endpoint` a tutorial funnel sent to a collector.

`src/online.cpp` is lobbies and voice chat (`online.hpp`): `services::install` adds its state and the `online` system
(priority -799), `set_backends` hands `Backends::online` over and `use_test_backend` runs its
`TestOnline`, an in-memory lobby service whose players join and talk as `online.test` says; the
engine keeps the lobbies the player is in and works out `member_joined` and `member_left` from
each whole lobby a backend reports.
