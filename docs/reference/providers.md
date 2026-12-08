# Language model providers

A game, a tool or an agent calls a language model through `ai::Provider`, the engine's one
interface over any vendor's API. `providers.json`, beside `project.json`, names the providers a
project can call and the role each feature uses, such as `dialogue` or `assistant`, so code asks
for a role and the project decides which model answers. Nothing in the engine depends on one
vendor. [examples/ai-provider](../../examples/ai-provider/) has a shopkeeper who talks through
one, and [examples/ai-dialogue](../../examples/ai-dialogue/) a baker who talks from gameplay
code.

Status: current · Updated: 2026-12-07

```json
{
  "providers": {
    "local": {"type": "openai", "model": "llama3.2", "url": "http://localhost:11434/v1"},
    "hosted": {"type": "anthropic", "model": "<model id>", "api_key_env": "ANTHROPIC_API_KEY"}
  },
  "roles": {
    "default": "local",
    "dialogue": {
      "provider": "local",
      "system": "You write lines for the characters of Hollow Vale.",
      "temperature": 0.8
    }
  },
  "replay": {"file": "tests/ai.replay.jsonl"}
}
```

`slash-cli schema providers` prints the JSON Schema, `slash-cli project validate` checks the file,
and [`ai.providers`](commands.md#aiproviders) lists what it configures.

## Providers

Each provider is an adapter `type` and a `model`, keyed by a name the roles use.

| Type | API | Default URL |
| --- | --- | --- |
| `openai` | OpenAI's chat completions, which Ollama, llama.cpp's server, vLLM, LM Studio and OpenRouter also serve | `https://api.openai.com/v1` |
| `openai-responses` | OpenAI's Responses API, which OpenAI's newer reasoning models need for tools; reasoning goes back encrypted (`store` off), and `stop` and `seed` aren't sent | `https://api.openai.com/v1` |
| `anthropic` | Anthropic's Messages API | `https://api.anthropic.com` |
| `gemini` | Google's Gemini API | `https://generativelanguage.googleapis.com/v1beta` |

| Field | Meaning |
| --- | --- |
| `type` | `openai`, `openai-responses`, `anthropic` or `gemini` |
| `model` | The model's ID, as the provider names it |
| `url` | The API's base URL, such as `http://localhost:11434/v1` for Ollama. Default: the vendor's |
| `api_key_env` | The environment variable that holds the key. Leave it out for servers that take none |
| `headers` | Headers sent with every request. Never put a key here |
| `capabilities` | What the model can do: `tools`, `json_schema_output`, `vision` and `streaming`, each `true` unless set, and `context_tokens` |
| `max_tokens` | Sent when a request sets none. Anthropic's API needs one, so it defaults to 16000 there |
| `max_tokens_param` | `openai` only: `max_tokens` (the default) or `max_completion_tokens`, as the server takes it |
| `timeout_seconds` | How long to wait for a reply. Default: 600 |
| `max_retries` | Retries after a rate limit (429), a timeout (408), a conflict (409) or a server error (5xx), waiting as `Retry-After` says or 1, 2, 4... seconds. Default: 2 |

Keys come only from the environment, never from the file, and no command returns one. A provider
whose key is not set fails only when a request has to call its model, with `-32003`, so replaying
recorded answers needs no key.

## Connections

URLs are `http://`, for models on the machine or the local network (Ollama, llama.cpp, LM Studio
and vLLM), or `https://`, for hosted APIs. An `https://` server's certificate is checked against
the certificates the system trusts: the platform decides on macOS and iOS (as Safari would), and
the system's store or CA bundle is read on Windows, Linux and Android.

Web exports send requests with the browser's `fetch`, so the browser's certificates and proxies
apply and the variables below don't. The browser also applies its CORS rules: a page may call
another site only if that server allows it (`Access-Control-Allow-Origin`), which hosted APIs
mostly don't and local servers need turning on for (`OLLAMA_ORIGINS` for Ollama). A web game's
`url` should name the developer's own server, which adds the key and allows the game's site.

Connections read the same environment variables curl reads:

| Variable | Does |
| --- | --- |
| `SSL_CERT_FILE` | A PEM file of the certificates to trust instead of the system's, for a proxy or server that a private authority signs |
| `https_proxy`, `HTTPS_PROXY` | The proxy for `https://` URLs, as `http://[user:password@]host:port` |
| `http_proxy` | The proxy for `http://` URLs (never `HTTP_PROXY`, which a web server's scripts get from a request's header) |
| `no_proxy`, `NO_PROXY` | Comma-separated hosts reached directly: `*`, a host, a domain and everything in it (`example.com`, `.example.com` or `*.example.com`) or a network (`10.0.0.0/8`) |

This machine's own addresses (`localhost`, `127.x.x.x`, `::1`) never go through a proxy. A
connection that fails says why: a certificate the system doesn't trust or that names another
host, a proxy that refused it, or a server that could not be reached.

## Roles

A role is the provider a feature uses: a provider's name, or an object that also sets what the
role adds to every request.

| Field | Meaning |
| --- | --- |
| `provider` | The provider's name |
| `model` | In place of the provider's model |
| `system` | Instructions put before every request's messages |
| `max_tokens`, `temperature`, `stop`, `seed` | Used where a request sets none |

A request names a role or a provider directly. With neither, it uses the `default` role, or the
only provider when there is one. Engine features that call a model take a `role` param the same
way, such as [`storyboard.review`](commands.md#storyboardreview), which checks new material
against the storyboard, and [`l10n.translate`](commands.md#l10ntranslate), which drafts
translations; a `review` role keeps its model apart from the one a game talks with. The
[editor](editor.md#prompts)'s prompt panel uses the `assistant` role, or the default without one;
it sends images, so that model should take them.

## Requests and replies

A request holds messages (`system`, `user` with text and images, `assistant` with text and tool
calls, and `tool` with a call's result), the tools the model may call, an optional
`output_schema` and params. A reply holds the assistant's message, the parsed output, why the
model stopped (`end`, `tool_calls`, `max_tokens`, `stop_sequence`, `refused` or `other`), the
tokens it used and whether it came from the replay file.

- **Structured output.** `output_schema` asks for a JSON value. Providers whose capabilities
  include `json_schema_output` are held to the schema; the others get it in their instructions.
  Either way the reply is parsed (with any Markdown code fence taken off) and checked against the
  schema, and a reply that does not match fails with its JSON Pointer.
- **Tools.** Tool calls come back with their arguments as JSON; the caller runs them and sends
  each result back as a `tool` message. `ai::command_tools` makes tools of engine commands,
  named as MCP names them, and `ai::run_tool_calls` runs a reply's calls as those commands in a
  session.
- **Reasoning.** Replies keep what the provider needs back in later turns unchanged (Anthropic's
  thinking blocks, OpenAI's encrypted reasoning items and Gemini's thought signatures) in the message's `native` field, which only
  an adapter of the same type reads, so a conversation can move to another provider. Anthropic
  binds thinking blocks to the tools of the request that made them, so its adapter keeps a hash of
  them and leaves the blocks out once the tools have changed, as when an MCP client's
  `tools_load` adds some.
- **Streaming.** A request given a sink receives the reply's text as it arrives. `ai::Call` runs a
  request on its own thread, so a game keeps ticking while the model answers, and cancels it when
  destroyed, without waiting for its thread.

## Replay

`replay` records each answer in a JSON lines file in the project, keyed by the model and the whole
request, so tests that use a model run the same everywhere with no model at all.

| Mode | Does |
| --- | --- |
| `auto` (default) | Answers from the file what it has, and calls the model and records the rest |
| `record` | Calls the model every time and records the answer |
| `replay` | Answers only from the file; a request it has no recording of fails with `-32001` |

The `SLASH_AI_REPLAY` environment variable overrides the mode (`replay`, `record`, `auto` or
`off`). CI sets `replay`, so a changed prompt fails the test instead of calling a model; record it
again with `auto`. The file is rewritten sorted by key, one line per recording, so it diffs well.
Sessions that run tests (`test.run`) record nothing.

## Generators

`generators` names the image, sound, music and model generators the [asset library](commands.md#asset-library)
calls, as `providers` names language models: by name, each with a `type`, and a `model`, `url`,
`api_key_env` and `headers` where the type takes them. `license` is the terms its outputs come
under, recorded with every asset it makes; `options` are merged into every request's body, as the
service names them; and `timeout_seconds` and `max_retries` work as a provider's do (a 408, 409,
429 or 5xx reply is tried again).

```json
{
  "generators": {
    "art": {"type": "openai-image", "api_key_env": "OPENAI_API_KEY", "license": "OpenAI terms of use",
            "options": {"quality": "medium", "background": "transparent"}},
    "local": {"type": "automatic1111", "license": "CreativeML Open RAIL-M",
              "options": {"steps": 25, "negative_prompt": "blurry, text"}},
    "voices": {"type": "openai-speech", "api_key_env": "OPENAI_API_KEY",
               "options": {"voice": "marin", "instructions": "A tired old innkeeper."}},
    "sfx": {"type": "elevenlabs-sound", "api_key_env": "ELEVENLABS_API_KEY"},
    "score": {"type": "stability-audio", "api_key_env": "STABILITY_API_KEY",
              "license": "Stability AI Community License", "options": {"output_format": "wav"}},
    "sculptor": {"type": "stability-3d", "api_key_env": "STABILITY_API_KEY",
                 "license": "Stability AI Community License",
                 "options": {"texture_resolution": 1024, "remesh": "quad"}},
    "trellis": {"type": "fal-trellis", "api_key_env": "FAL_KEY", "license": "MIT (TRELLIS)",
                "options": {"texture_size": "1024", "mesh_simplify": 0.95}},
    "rigger": {"type": "meshy-rig", "api_key_env": "MESHY_API_KEY", "license": "Meshy terms of use"}
  }
}
```

| Type | Makes | Refines | Default model and URL |
| --- | --- | --- | --- |
| `openai-image` | Images, through OpenAI's Images API (`/images/generations`), or a server that copies it | Yes, through `/images/edits` | `gpt-image-1`, `https://api.openai.com/v1` |
| `gemini-image` | Images, through Gemini's `generateContent` with image output | Yes, with the image in the request | `gemini-2.5-flash-image`, `https://generativelanguage.googleapis.com/v1beta` |
| `automatic1111` | Images, through a Stable Diffusion web UI's API (`/sdapi/v1/txt2img`): AUTOMATIC1111 or a fork that keeps it, started with `--api` | Yes, through `/sdapi/v1/img2img` | The checkpoint it has loaded (`model` names another), `http://127.0.0.1:7860` |
| `openai-speech` | Spoken lines, through OpenAI's text to speech; the prompt is the line spoken | No | `gpt-4o-mini-tts`, `https://api.openai.com/v1` |
| `elevenlabs-sound` | Sound effects, through ElevenLabs' sound generation | No | `eleven_text_to_sound_v2`, `https://api.elevenlabs.io` |
| `elevenlabs-music` | Music, through ElevenLabs' music generation (`/v1/music`), instrumental | No | `music_v1`, `https://api.elevenlabs.io` |
| `stability-audio` | Music, through Stability AI's Stable Audio 2 and 2.5 (`/v2beta/audio/stable-audio-2/text-to-audio`) | No | `stable-audio-2.5`, `https://api.stability.ai` |
| `stability-3d` | Models (`.glb`) from a concept image, through Stability AI's Stable Fast 3D or, with `model` `stable-point-aware-3d`, Stable Point Aware 3D (`/v2beta/3d/<model>`) | No | `stable-fast-3d`, `https://api.stability.ai` |
| `fal-trellis` | Textured models (`.glb`) from a concept image, through Microsoft's TRELLIS as fal.ai runs it (`https://fal.run/<model>`) | No | `fal-ai/trellis`, `https://fal.run` |
| `meshy-rig` | Rigs (skeletons and skins) for `.glb` models of humanoid figures, through Meshy's rigging API (`/openapi/v1/rigging`) | Rigs only | `https://api.meshy.ai` |
| `blender` | Models (`.glb`) built by a Blender Python script, by the artist's own Blender run in the background (see [Blender scripts](commands.md#blender-scripts)). Always there as `blender`, even with no `generators`; `options.program` names the Blender to run, else it is found as for `.blend` files, and `timeout_seconds` stops it (600 by default) | With new parameters or a new script | The Blender version that ran it |
| `test` | Placeholder images, tones, music and models made on the machine, the same on every platform, for tests and CI, and placeholder rigs. Always there as `test`, even with no `generators` | Yes, but not models | |

Services make images at their own sizes, so the library fits each one to the `width` and `height`
asked for (a refine's parent's when it asks for none): the middle of the image at that shape,
scaled with each pixel the average of those it covers, weighted by alpha so transparent edges
stay clean. It asks for the size the model makes closest to that shape: 1024x1024, 1536x1024 or
1024x1536 for GPT Image models, the nearest aspect ratio for Gemini, and for Stable Diffusion the
shape doubled until its short side is at least 512. Images are always kept as PNG files, so an
`output_format` option for images is replaced.

`openai-speech` asks for raw 24 kHz samples and keeps them as a `.wav` file; `voice` defaults to
`alloy`. `elevenlabs-sound` sends `seconds` as `duration_seconds` (0.5 to 30) and its
`output_format` option in the URL: `mp3_44100_128` by default, or an `mp3_`, `wav_` or `pcm_`
format (raw samples become a `.wav` file). `automatic1111` sends `api_key_env`'s value, as
`user:password`, as basic authentication, for a web UI started with `--api-auth`, and records the
seed it drew with.

Music services take the tempo, meter, key and loop asked for in words, so the library adds them to
the prompt ("Tempo: 140 BPM. Meter: 3/4. Key: D minor. It loops seamlessly: its end leads straight
back into its start."), then measures what comes back with [`audio.analyze`](commands.md#audioanalyze)
and keeps what it measures (see [music](commands.md#music)). `seconds` defaults to 30.
`elevenlabs-music` sends it as `music_length_ms` (3 s to 10 minutes) with `force_instrumental`, and
its `output_format` option in the URL as `elevenlabs-sound` does. `stability-audio` sends a form:
the prompt, `model`, `duration` (1 to 190 s), the seed and its options (`steps`, `cfg_scale`,
`output_format`: `mp3` by default, or `wav`). Stable Audio 3's asynchronous API isn't supported
yet. The `test` generator's music is a chord progression in the key asked for (A minor for
prompts with words such as "dark" or "boss", C major otherwise) at the tempo asked for (120 bpm by
default), with whole bars that loop on the beat; refining its music with "faster", "slower",
"higher", "lower", "longer" or "shorter" changes that, and anything else makes a variation.

`stability-3d` sends a form: the concept image (PNG, JPEG or WebP) as `image`, the seed for Stable
Point Aware 3D (Stable Fast 3D takes none) and its options (`texture_resolution`,
`foreground_ratio`, `remesh`, `vertex_count`, or Stable Point Aware 3D's `target_type` and
`target_count`). The prompt isn't sent: the image is the request. It keeps the `.glb` file it gets
back. The `test` generator's models are reliefs of the concept image (see
[`asset.generate`](commands.md#models-from-a-concept-image)).

`fal-trellis` sends the concept image (PNG, JPEG or WebP) as a data URI (`image_url`) with the
seed and its options (`ss_guidance_strength`, `ss_sampling_steps`, `slat_guidance_strength`,
`slat_sampling_steps`, `mesh_simplify`, `texture_size`), with the key as `Authorization: Key
<key>`, as fal's API takes it. fal answers once the model is made with where its `.glb` file is
(`model_mesh.url`), which the library fetches without the key, or with the file itself as a data
URI when `options.sync_mode` is set. The prompt isn't sent, and the seed is kept with the asset.
TRELLIS makes detailed, textured scenery (rocks, props, furniture, buildings) from one picture,
which `asset.generate`'s `image` names, so `model.cleanup` and the storyboard's budgets decide
how much of it a game keeps. `model` names another of fal's TRELLIS endpoints, such as
`fal-ai/trellis/multi` for several views.

`meshy-rig` rigs a figure as a task: it sends the `.glb` file as a data URI (`model_url`) with the
figure's height in meters (`height_meters`, from the size the library measured) and its options,
asks how the task is going every 5 seconds, and fetches the rigged `.glb` from the address the
finished task names, without the key, since that address is signed. A task still running after
`timeout_seconds` is an error, and a failed one reports Meshy's message. Meshy rigs textured
figures of humanoids standing and facing +z, which is the way the humanoid profile faces. The
`test` generator's rigs are placed by a standing figure's average proportions
(`scene3d::rig_humanoid`): good enough to try animations on, not to ship. Either way the library
retargets the rig to the humanoid skeleton before keeping it (see
[`asset.refine`](commands.md#rigging-a-figure)).

`asset.generate` uses the one generator that makes the type asked for, or the one its `generator`
param names, and `asset.refine`'s `rig` the one that rigs. [`ai.providers`](commands.md#aiproviders) lists them, with whether each one's key is
set. A key that isn't set fails only when a request would be sent.

## Team library

`library` names the library a team hosts, which every teammate's
[asset library](commands.md#team-sharing) searches and adds to, so a teammate's request finds
assets someone else already made. Nothing goes to a service the engine runs.

| Field | Default | Meaning |
| --- | --- | --- |
| `team` | required | A folder every teammate reaches, such as a network share or a folder a sync service keeps the same (`~/` for the home folder, relative to the project otherwise), or the `http://` or `https://` URL of a library server |
| `token_env` | `SLASH_LIBRARY_TOKEN` | The environment variable holding the library server's token |
| `timeout_seconds` | `60` | How long to wait for the library server |

```json
{"library": {"team": "/Volumes/Studio/slash-library"}}
```

```json
{"library": {"team": "https://library.studio.example", "token_env": "STUDIO_LIBRARY_TOKEN"}}
```

`SLASH_LIBRARY_TEAM` names the team's library on one machine, in place of `team`. A folder must
exist, since a missing one is a share that isn't mounted; it holds a library laid out as the
machine's. A library server is [`slash-cli library serve`](cli.md#library-serve) over such a
folder; requests are `POST <url>/v1/library/<op>` with `Authorization: Bearer <token>` and a
JSON body (`search`, `get`, `read`, `request`, `put`, `feedback` and `missing`, described in
`engine/library/include/slash/library/team.hpp`), and files travel base64 encoded. Over the
internet, put the server behind HTTPS.

## Gameplay

Gameplay code asks a role's model and hears back through world events, as it hears input and
physics, so a game never waits on a model:

```cpp
#include "slash/ai/world.hpp"

const auto asked = slash::ai::ask(world, "dialogue", "The player asks Mira for bread.");
// At a later tick:
for (const slash::world::Event& event : world.events()) {
    if (event.kind == "ai_reply" && event.id == asked.value()) {
        show(event.data.find("text")->as_string());
    }
}
```

`ai::ask(world, role, request)` takes a `Request` or one user message, starts it streaming on
its own thread and returns its ID: `ai_1`, `ai_2` and so on. An unknown role or a missing
`providers.json` fails right away. The `ai` system (priority 1150, after particles) then emits
one event for it:

| Event | Data |
| --- | --- |
| `ai_reply` | `role`, `text`, `message` (the reply, to put back in the next request of the conversation with `ai::message_from_json`), `output` (with an `output_schema`), `stop`, `usage` |
| `ai_failed` | `role`, `code` (such as `permission_denied` or `invalid_argument`) and `message` |

`ai::reply_text` shows a reply as it streams, `ai::pending` says whether its event is still to
come and `ai::cancel` stops it. Agents read the events with
[`events.subscribe`](commands.md#eventssubscribe) and `events.read`.

- **Games.** A game whose project has a `providers.json` installs this when it starts, reading
  the file from its data; [exports](cli.md#export) stage it without its `replay` settings, and
  Android exports get the `INTERNET` permission. A shipped game holds no key, so a hosted
  provider's `url` should name the developer's own server, which adds the key, or players set the
  variable themselves on a computer. A project without the file leaves the AI code out of its
  exports.
- **Same ticks, same replies.** Headless games and sessions wait at each tick for the replies to
  the requests asked before it, so a reply arrives at the same tick on every run. Windowed games
  never wait; a reply comes at whichever tick it finishes by. Neither do web games, headless ones
  included: the browser answers between frames, so a game can't wait for it in one.
- **Sessions.** A session calls models only with the `network` capability. Without it, requests
  are answered from the replay file and others fail with `permission_denied`, so an agent can
  play a game that talks to a model with no model at all. A failed command or a dry run cancels
  the requests it asked and gives their IDs out again; `providers.json` is read again when it
  changes.

## In C++

Link `slash::ai`; games link it already. Gameplay code uses `ai::ask` above; tools call providers
directly, and `slash::ai_commands` adds the commands and the command tools.

```cpp
#include "slash/ai/config.hpp"

const slash::ai::Config config = slash::ai::load_config(".").value();
const slash::ai::Opened dialogue = slash::ai::open(config, "dialogue").value();
slash::ai::Request request;
request.messages.push_back({.role = slash::ai::Role::User, .text = "Greet the player."});
slash::ai::Call call(dialogue.provider, request, /*stream=*/true);
// Each tick: show call.text(); once call.done(), call.result() holds the reply or the error.
```

`ai::make_adapter(type, options)` makes an adapter with no file, and `ai::ReplayProvider` wraps
any provider, a game's own included. `ai::make_http_transport` takes `HttpOptions` (a
certificate file, a proxy and where to read the environment) for an adapter's `transport`, and
`ai::proxy_for` says which proxy a URL would go through.

`Call` runs `Provider::complete` on a thread of its own, except on the web, which has none: there
it calls `Provider::start`, which returns at once and hands over the reply later from the
browser's event loop. The adapters, roles and replay files start requests with
`Transport::post_async` and wait to retry with `Transport::later`, which the web's transport
does with `fetch` and timers. A provider or transport of a game's own can override them too;
by default they call `complete` and `post`, then hand over the outcome before returning.

## Engine notes: AI providers

`engine/ai` calls language models through `ai::Provider`, one interface over any vendor
([docs/reference/providers.md](providers.md)). Adapters translate a `Request`
(messages with text, images, tool calls and tool results; tools; an `output_schema`; params) and
the reply for OpenAI's chat completions (also Ollama, llama.cpp, vLLM, LM Studio and OpenRouter),
OpenAI's Responses API, Anthropic's Messages API and Gemini (`src/openai.cpp`,
`src/openai_responses.cpp`, `src/anthropic.cpp`, `src/gemini.cpp` on
`src/http_provider.cpp`, which retries and streams server-sent events). A reply keeps what its
provider needs back in later turns (thinking blocks, thought signatures) in `Message::native`.
`fit_request` puts an output schema in the prompt for models that can't take one, and
`parse_output` checks every reply against it. `providers.json` (`ai::load_config`,
`$cli schema providers`) names providers and roles; keys come from the environment variables it
names, never from the file. `ai::open` gives a role's provider, wrapped in a `ReplayProvider`
when the file names a replay file: answers keyed by the model and the whole request, recorded
once and replayed after, so tests run offline (`SLASH_AI_REPLAY=replay` in CI). `ai::Call` runs
a request on its own thread so games never wait on a model. Gameplay code calls `ai::ask`
(`src/world.cpp`), and the `ai` system (priority 1150) emits `ai_reply` or `ai_failed` world
events; sessions and games with a `providers.json` install it (`SLASH_GAME_AI` in exports, which
stage the file without its replay settings), headless runs wait for each reply so they repeat,
and a session without the `network` capability answers only from the replay file. `slash_ai_commands` adds
`command_tools` and `run_tool_calls` (engine commands as a model's tools) and the `ai.providers`
and `ai.complete` commands, which need the `network` capability. Tests talk to a fake
`ai::Transport` or a local server, never a real model. `src/transport.cpp` is the HTTP client:
httplib with Mbed TLS, which checks `https://` servers against the system's certificates
(SecTrust on Apple platforms, which `apple_trusts` asks through `platform::system_trusts`), or `SSL_CERT_FILE`'s, and reaches them
through the proxies curl's variables name (`ai::proxy_for`). Its tests make their certificates
when they run, so no key is committed. The web has no threads, so there `Call` uses
`Provider::start`, which the adapters, roles and replay files run on `Transport::post_async` and
`Transport::later`: the web's transport calls the browser's `fetch` through `EM_JS` and reads
the body as it streams, and retries wait on browser timers (`DeferredTransport` in
`tests/test_ai.cpp` tests the same path natively). `examples/ai-provider` is a shopkeeper who talks through a
model, and `examples/ai-dialogue` a baker who talks from gameplay code.
