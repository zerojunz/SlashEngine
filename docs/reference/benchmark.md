# Agent benchmark

The benchmark measures what standard agent tasks cost: how many tool calls each takes and how
many tokens a model writes and reads doing it. Commands are meant to be cheap for agents, and
this is how a change that makes them dearer gets caught. `slash-cli bench` plays each task's
calls through the MCP server, as slash-mcp serves them, and `ctest` holds every pull request to
the numbers in `bench/baseline.json`.

Status: current · Updated: 2026-12-20

```bash
slash-cli bench                                         # run every task in bench/tasks
slash-cli bench --baseline bench/baseline.json          # and compare with the baseline
slash-cli bench --baseline bench/baseline.json --update # write the new numbers
```

## Tasks

A task is a folder in `bench/tasks` with a `task.json` and the project it starts from, in
`project/`. Each run copies the project to `<work>/<task>` first, so tasks never change their
own files.

```json
{
  "format": 1,
  "prompt": "Move every rigid body in scenes/level.scene.json 32 pixels up, and save the scene.",
  "solution": [
    {"tool": "scene_open", "arguments": {"path": "scenes/level.scene.json"}},
    {"tool": "world_query", "arguments": {"with": ["RigidBody2D"], "include": ["Transform2D"]}},
    {"tool": "batch", "arguments": {"commands": ["..."]}},
    {"tool": "scene_save", "arguments": {}}
  ],
  "checks": [
    {"command": "scene.open", "params": {"path": "scenes/level.scene.json"}},
    {"command": "entity.get", "params": {"id": "crate_1"},
     "expect": {"components": {"Transform2D": {"position": [100, 168]}}}},
    {"step": 2, "expect": {"entities": [{}, {}, {}, {}]}}
  ]
}
```

| Field | Meaning |
| --- | --- |
| `format` | `1` |
| `prompt` | The task as a person would ask an agent for it |
| `solution` | The MCP tool calls an agent that knows the engine well makes for it, in order: each a `tool` name (dots become `_`) and its `arguments` |
| `checks` | What must hold afterwards, so a task that stops doing what it says fails |
| `answer` | Text a [live run](#live-runs)'s final reply must contain, for a task that asks a question, or a list of texts it must contain one of, for a question with more than one fair answer (optional) |

Each check is either a `command` with `params`, run in the same session once the solution has
run, or a `step` (from 1) whose reply to check. `expect` works as in a
[`.test.json` step](scene-format.md#tests): objects need only the members given, arrays the same
number of items, and other values must be equal. A command check with no `expect` only needs
the command to succeed.

`slash-cli schema bench` prints the JSON Schema for `task.json`. The tasks so far:

| Task | What the agent does |
| --- | --- |
| `add-enemy` | Adds a bat with a body, a collision shape and a position, and saves |
| `raise-crates` | Finds every rigid body and moves each one up in one batch |
| `slime-prefab` | Makes a prefab of an entity and places two more instances of it |
| `paint-island` | Paints a rectangle of terrain on a tile map layer |
| `fit-label` | Lays out a HUD, sees a label overflow its panel, turns on wrapping and checks again |
| `landing-tick` | Runs physics until a ball lands and reads the tick |
| `story-decision` | Briefs on a scene's storyboard and records a decision linked to it |

## Report

```json
{
  "failed": [],
  "setup": {"instructions": 2897, "tool_definitions": 19145, "tools": 85},
  "tasks": {
    "raise-crates": {"calls": 4, "read": 378, "tokens": 571, "written": 193}
  },
  "total": {"calls": 23, "tokens": 1581}
}
```

| Field | Meaning |
| --- | --- |
| `setup` | What an agent reads once per session: the server's `instructions` and every tool definition from `tools/list`, in tokens, and how many tools there are |
| `tasks.<name>.calls` | The solution's tool calls |
| `tasks.<name>.written` | Tokens in the calls: each tool's name and arguments |
| `tasks.<name>.read` | Tokens in what came back: the text of each reply |
| `tasks.<name>.tokens` | `written` plus `read` |
| `failed` | Each failed solution call or check: its `task`, the JSON Pointer `path` in `task.json` (or in what was expected) and a `message` |
| `regressions` | With `--baseline`: each number that grew, as `what` (`setup/tool_definitions`, `raise-crates/tokens`, `raise-crates/calls`, or a task the baseline lacks), `baseline` and `now` |

Tokens are estimated the same way on every machine, because each model's tokenizer counts
differently: a run of letters is a token for every ten, a run of digits or of punctuation one
for every three, a line break with its indent one, spaces none, and each character beyond ASCII
one. On the engine's JSON and English that comes within a tenth of a real tokenizer's count;
compare runs with each other, not with a model's bill.

## Baseline

`bench/baseline.json` is a report without `failed`. With `--baseline`, a run fails (exit code 1)
when a task's tokens or the setup's grow more than `--tolerance` above it (default `0.05`, five
percent), when a task takes more calls, or when a task is new. A failed check fails it too.

A change that makes tasks dearer on purpose, such as a new command whose definition every agent
now reads, or cheaper, which the baseline should keep, rewrites the baseline with `--update` in
the same pull request. `--update` refuses to write numbers from a run with a failed task; with
`--task`, it keeps the other tasks' numbers.

## Live runs

With `--live`, a model does each task from its prompt alone instead of playing the solution. It
gets what an agent connected to slash-mcp gets: the server's instructions as its system
message, every tool definition, then the reply to each tool call it makes, until it answers
without calling one. The role or provider comes from a [`providers.json`](providers.md) file
(`--role`, else its `default` role or its only provider), so any vendor's model, or one on your
own machine, can do the run.

```bash
slash-cli bench --live providers.json --role bench
```

```json
{"failed":[],"model":"stand-in","tasks":{"add-enemy":{"calls":3,"input_tokens":63300,"output_tokens":120,"tokens":63420,"turns":3}},"total":{"calls":3,"tokens":63420}}
```

Tokens here are the provider's own count of what the model read and wrote, setup included in
every reply's input. A task fails when a request fails, the model is still calling tools after
`--max-turns` replies (default 20), a check fails, or its final reply lacks the task's `answer`.
Checks on solution steps are skipped, since the model's steps are its own. Live runs vary with
the model, so they are not compared with the baseline.

`.github/workflows/bench.yml` runs them every week for each model the repository names, one
after another: the `BENCH_PROVIDER_TYPE` (`openai-responses` for OpenAI's own models, whose
newer ones take tools only there), `BENCH_MODEL` and, for a server of your own,
`BENCH_URL` Actions variables with the `BENCH_API_KEY` secret, and a second model on Anthropic's
API with the `BENCH_ANTHROPIC_MODEL` variable and the `BENCH_ANTHROPIC_API_KEY` secret. The job
summary and log have a table of each model's task calls and tokens, and the reports are kept as
an artifact. Started by hand, it can run all the models or only one (`models`).

## Adding a task

1. Make the folder, with `project/` holding the scenes and files the task starts from.
2. Write the prompt, then the calls you would make, as few and as small as the engine allows;
   if a task needs more calls than it should, that is a command to add, not a longer solution.
3. Add checks that fail if the solution no longer does what the prompt asks.
4. For a task that asks a question, give the `answer` a live run's reply must contain.
5. Run `slash-cli bench --task <name>` until nothing fails, then `--update` the baseline.

## Runtime benchmark

`slash-cli bench runtime` runs five procedural medium/large scenes to track CPU tick time,
submission/draw time, memory, and draw counts over time.

```bash
slash-cli bench runtime --list
slash-cli bench runtime --driver null --frames 10 --warmup 2 --out build/runtime-bench.json
slash-cli bench runtime --driver software --scale 0.05 --width 128 --height 72 --frames 2 --warmup 1
slash-cli bench runtime --driver null --baseline build/runtime-bench.json --tolerance 0.05
```

| Scene | What it builds |
| --- | --- |
| `entities_10k` | 10,000 entities in a multi-level 3D transform hierarchy |
| `foliage_50k` | 50,000 foliage instances in a `Foliage3D` grid |
| `physics_1k` | 1,000 dynamic `RigidBody3D` boxes over a static floor with raycasts |
| `ui_500` | 500-control nested UI widget tree |
| `tilemap_128` | 128×128 `TileLayer2D` with a procedural atlas and panning camera |

| Option | Meaning |
| --- | --- |
| `--list` | Print available scenes as JSON and exit |
| `--scene <name>` | Run only this scene (repeatable; default: all five) |
| `--driver <name>` | `software` (default), `null`, `auto`, `vulkan`, `metal`, `d3d12`, `opengl` or `opengl_es` |
| `--width <px>` / `--height <px>` | Render target size (default `1280` × `720`) |
| `--warmup <n>` | Warmup frames run before timing (default `2`) |
| `--frames <n>` | Timed frames per scene (default `10`) |
| `--scale <float>` | Scene size multiplier in `(0, 1]` (default `1.0`) |
| `--out <file>` | Write the JSON report to `<file>` in addition to stdout |
| `--baseline <file>` | Compare against a baseline report, attach `regressions`, and exit 1 if non-empty |
| `--tolerance <fraction>` | Fraction allowed above baseline before flagging a regression (default `0.05`) |

The JSON report (`format: 1`) records `driver`, `width`, `height`, `warmup_frames`, `frames`,
`scale`, and per-scene entries under `scenes.<name>`:

| Field | Meaning |
| --- | --- |
| `entities` | Total entities in the scene |
| `load_ms` | Scene construction plus initial asset load and upload |
| `tick_ms` / `draw_ms` / `frame_ms` | Summary objects with `mean`, `median`, `p95`, `min`, and `max` in milliseconds (`draw_ms` is CPU submission time on GPU drivers) |
| `draws` / `triangles` / `meshes_culled` | Render counts from the last timed frame |
| `vram_bytes` / `transient_bytes` | Device texture and transient allocation counters |
| `rss_bytes` / `peak_rss_bytes` | Current resident set size and process high-water mark in bytes |

With `--baseline`, `runtime_regressions` checks `frame_ms/median`, `load_ms`, `draws`,
`vram_bytes`, and `peak_rss_bytes` for every scene (and flags scenes missing from the baseline as
`"new"`). Baselines should be captured with the same driver, scale, viewport size, and frame
count; zero or missing baseline metrics are skipped. In `physics_1k`, physics bodies are created
lazily on the first warmup step rather than during `load_ms`.
