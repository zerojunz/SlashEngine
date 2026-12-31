# Game projects and exports

Game projects and exports: project.json, presets and building for each platform.

Status: current · Updated: 2026-11-26

A game is a folder with a `project.json` (name, version, main scene; `$cli schema project`) and
its scenes. `slash-cli init` creates one. `engine/runtime` runs it: `Game` loads the main scene
and ticks it, and `src/main.cpp` is every game's entry point, built on SDL's main callbacks so
the same loop works on the web and on phones.

```bash
game=./build/dev/tools/slash-game/slash-game
$game --data tests/data/game --headless --ticks 60     # run a project as its export would
$game --data tests/data/game --server                  # run it as a dedicated server
$cli project validate tests/data/game
$cli export linux --project path/to/game --test        # build, lay out and run headless
```

`slash-cli export <preset>` validates the project, its presets and every scene, prefab, texture,
font, sound, `.frames.json`, `.material.json`, `.particles.json`, `.audio.json` and
`.bus_layout.json` file, stages them as the game's data, configures
`export/CMakeLists.txt` with the engine sources, builds, signs and installs into
`<project>/build/export/<preset>`. The data carries the engine's notices in
`licenses/slashengine/` (its license, `THIRD_PARTY.md` and each dependency's license file,
`cmake/stage_notices.cmake`) and each SDK package's in `licenses/<package>/`. When the project
contains any `.character.json` or `.face.json` using `"head": "standard"`, staging bakes each
standard head into `<stem>.head.glb`, sets `"baked"` in the staged recipe so the exported game
loads it directly with no face-base cache, copies the `ict-facekit-light` and `momentum-human-rig`
licence files into `licenses/<package>/`, and adds their notice lines to `licenses/NOTICES.txt`
(if real face data is missing and `SLASH_FACE_DATA=stand_in` is not set, export fails at the
`validate` step naming `slash-cli data install face`; projects with only procedural heads stage no
face licence files; `$cli project validate` checks standard faces against the stand-in when face
data is absent). Its work folder
and full build log are in `<project>/.slash/export/<preset>/`; a failure reports the step and the
end of the log. A Mac builds every platform: macOS and iOS with Xcode's tools, Windows and Linux
with llvm-mingw and a glibc 2.31 Debian sysroot that the first such export downloads
(`$cli toolchain install` gets them ahead of time, into `SLASH_TOOLCHAINS_DIR` or
`~/.slash/toolchains`). Linux games run on X11 or Wayland (X11 first unless
`window.linux_display_driver` says `wayland`); SDL's Wayland code comes from Wayland 1.18's
scanner, built into slash-cli and slash-mcp (`slash-cli wayland-scanner`) to fit the sysroot's
headers, and pkg-config must be installed. Linux machines build Linux and Windows the same way,
and Windows machines build Windows with MSVC. Web exports use an activated emsdk (`EMSDK` set) or else download pinned
Emscripten, Node.js and (on macOS and Windows) Python toolchains. Android exports, on any host,
use the Android SDK, NDK and JDK in `ANDROID_HOME` and `JAVA_HOME` or the ones
`$cli toolchain install android --accept-android-sdk-license` installs (it accepts Google's
Android SDK license, so an agent asks its person first). CI exports and runs an empty game for macOS, Windows, Linux, web,
Android (on an emulator) and iOS (in the Simulator) on every PR, cross-exports Windows and Linux
(x86_64 and arm64) from macOS and runs them on Windows and Ubuntu 20.04 (on X11 and Wayland
compositors there), and `slash-cli init` writes
the per-platform workflow into new games.

App icons come from one square image, `project.json`'s `icon`, or the engine's own drawn in code
(`runtime::default_icon`). `tools/exporter/src/icons.cpp` resizes it with `render::resize_image`
(Lanczos) into each platform's files: an `.icns` (macOS, an opaque icon drawn into Apple's
rounded square), an `.ico` resource (Windows), an adaptive icon (Android,
`android.icon_foreground` and `icon_background` in presets), an asset catalog compiled with
`actool` (iOS, flattened onto `ios.icon_background`) and a favicon (web). A preset's `icon`
replaces the project's; `check_icons` backs exports and `$cli project validate`. Windowed games
and `slash-cli run` show it with `Platform::set_icon`. `examples/app-icons` prints every
platform's files.

Closed vendor SDKs (ads, stores, Steamworks) come in as SDK packages: a folder with an `sdk.json`
(`$cli schema sdk`; `tools/exporter/src/sdk.cpp`) naming per platform the libraries, frameworks,
defines, files, Info.plist, entitlement and Android manifest entries and `.jar` files, with the
vendor's binaries downloaded by URL and SHA-256 into `~/.slash/sdks` or found at a local path,
and API keys as environment variables. `project.json`'s `sdks` lists them and a preset's `sdks`
picks which it links. Exports build each package's own CMake project with the game's compilers,
write `slash_game_sdk()` calls into `<build>/sdks.cmake` for `export/CMakeLists.txt`, ship shared
libraries where each platform's loader looks and define `SLASH_SDK_<NAME>` for the game's code.
Android packages also list `.aar` files and library folders, and Maven coordinates that `$cli sdk
lock` resolves without Gradle (`src/maven.cpp`, POMs read with `src/xml.cpp`) and pins by SHA-256
in `sdk.lock.json`; Android exports merge the libraries' manifests, resources, code and native
libraries into the APK (`src/android_library.cpp`). `$cli sdk add`, `sdk check` and `sdk lock`
(and the `sdk.add`, `sdk.check` and `sdk.lock` commands) add, check and lock packages;
`examples/sdk-package` has a stand-in SDK built from source, which CI links into every platform's
export. A package's glue code (`sources`, compiled into the game; `java` on Android) implements
`engine/services`' backends, and its `register` function and `backends` (Java or Objective-C
classes, made through `slash/services/bridges.hpp`: `src/android.cpp` over JNI, `src/apple.mm`
over the Objective-C runtime) go into the `<build>/sdk_register.cpp` exports write, which the
game calls at start.

Textures ship in the forms `project.json`'s `rendering.textures` asks for: as their files
(`lossless`, the default), BC7 or ASTC 4x4 blocks for each platform's GPUs (`vram_compressed`) or
RGBA8 (`vram_uncompressed`), each a KTX2 file beside where the texture was
(`render::texture_form_path`). `tools/exporter/src/forms.cpp` makes them once with
`slash::texture_encoder` (bc7enc_rdo, astc-encoder) into the asset library's `forms/3/` cache;
`texture.forms` makes and reports them, and games read the form their GPU samples through
`canvas::with_texture_forms`.

The export code is the `tools/exporter` library, shared by slash-cli and slash-mcp. It also
registers `export.run`, the one command that needs the `build` capability; a running game leaves
it out because an export would stall its loop.

Presets live in `export_presets.json` (`$cli schema presets`): a platform, an output folder, a
debug flag, signing settings and, for Linux, the CPU architecture. A preset named after a platform
replaces that platform's defaults. Secrets never go in the file:

| Variable | Used for |
| --- | --- |
| `SLASH_APPLE_API_KEY_PATH`, `SLASH_APPLE_API_KEY_ID`, `SLASH_APPLE_API_ISSUER` | Notarizing macOS apps (App Store Connect API key) |
| `SLASH_WINDOWS_CERTIFICATE_PATH`, `SLASH_WINDOWS_CERTIFICATE_PASSWORD` | Signing Windows executables with signtool |
| `SLASH_ANDROID_KEYSTORE_PATH`, `SLASH_ANDROID_KEYSTORE_PASSWORD`, `SLASH_ANDROID_KEY_ALIAS`, `SLASH_ANDROID_KEY_PASSWORD` | Signing release APKs (the key password defaults to the keystore's) |
| `SLASH_IOS_PROVISIONING_PROFILE` | The provisioning profile for iOS device builds (default: the newest installed one for the team and bundle ID) |

macOS exports are always signed, ad hoc unless a preset names a `codesign_identity`. Android
exports are APKs for arm64-v8a and x86_64, built without Gradle: the NDK builds `libmain.so` per
ABI, then javac, d8, aapt2, zipalign and apksigner package SDL's Java activity
(`export/android/`) with the game. Debug builds, and release builds with no keystore in the
environment, are signed with the debug keystore in `~/.android`, as Android Studio does.

iOS exports build against Xcode's SDK with CMake, with no Xcode project, then codesign signs
them (`export/ios/Info.plist.in` is the app's Info.plist). By default they are ad hoc signed
`.app` bundles for the Simulator, where `--test` runs them. A preset with a `team_id` builds an
`.ipa` for iPhones and iPads instead, signed with the team's keychain identity (Apple Development
for debug builds, Apple Distribution for release) and a provisioning profile Xcode downloaded.

Games support OS versions from 2020 on: macOS 11, iOS 14, Windows 10 (an MSVC build's subsystem
version is 10.0; llvm-mingw builds keep 6.0, since Windows 11 won't start a MinGW executable
marked 10.0), Android 11 (API level 30, targeting 36), and Chrome 85, Firefox 79 and Safari 15
(pinned in `export/CMakeLists.txt`).

## Dedicated servers

A preset with `"dedicated_server": true` (`macos`, `windows` and `linux`) exports the game as a
dedicated server, for a multiplayer game's players to join over [the network](networking.md). It
runs with no window, GPU, sound or screen reader, ticking at the project's `tick_hz` in real time
until stopped (Ctrl+C, `SIGTERM`, or `--ticks` for a test), and draws nothing. Any game runs this
way with `--server` (`$game --data path/to/game --server`). Its data leaves out the files only
drawing reads, textures (and their forms), lightmaps, baked voxel lighting, splats and IES
profiles, though they are still checked; the export's result gives `dedicated_server`'s
`stripped_files` and `stripped_bytes`. On Windows it is a console program; on macOS it is still
an app bundle, run as `<binary>.app/Contents/MacOS/<binary>`. Game code asks
`world::is_dedicated_server(world)` (`slash/world/server.hpp`) to host instead of join and to skip
what only players see, and the summary a server prints when it stops has `"server": true`. Save
data goes in the user's folder, as a player's does.

## Crash reports

Every game catches its own crashes (`slash/platform/crash.hpp`): `runtime::Game::start` installs
the handler, and the game's end takes it off. A fatal signal (`SIGSEGV`, `SIGABRT`, `SIGBUS`,
`SIGFPE`, `SIGILL`, `SIGTRAP`) or, on Windows, an unhandled exception or an abort writes a report,
then the process dies as it would have, so the system's own crash reporter still sees it. The
handler runs on its own stack, so a stack overflow on the game's main thread is caught too, and
writes with the system's calls from fixed buffers, allocating nothing.

A report is `crash-<time>-<process>.crash.json`:
`{"format": 1, "reason", "time", "game", "game_version", "engine", "platform", "arch", "frames",
"log"}`. `frames` is the stack from the faulting instruction down, each frame's `module` (the
library or executable), its `offset` from the module's start and, where the module exports one,
its `symbol` (as the linker names it). `log` holds the last 32 log lines. A running game writes
to the player's folder for the game (`user_crash_folder`: `SDL_GetPrefPath` by the project's
name, then `crashes/`); a headless run or a test to the project's `.slash/crashes/`
(`project_crash_folder`). Nothing is sent anywhere: a player sends the files, and they are copied
into the project for [`crash.analyze`](commands.md#crashanalyze), which groups them and names the
likely cause in the game's code. Game code can write a report itself with
`platform::write_crash_report(reason)`, such as for a state it can't go on from. Web games write
none. `tests/test_crash.cpp` checks a report written on demand, a real fault's in a child
process, the game's folder and the command; `examples/crash-reports` writes a report and
analyzes it and a player's.
