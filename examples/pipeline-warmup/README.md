# Pipeline warm-up

Shader pipeline warm-up, as Unreal's PSO caches. A GPU device makes each pipeline the first time a
frame needs it, which stalls that frame: a hitch the first time a level shows a material. Here
[project.json](project.json)'s `rendering.warm_up` names [game.warmup.json](game.warmup.json),
the pipelines a run of the game's frame made, so a device made now makes them before its first
frame.

[main.cpp](main.cpp) draws the frame (an opaque card, a glass one that adds its light, a 2D
marker) on a device with no warm-up, which makes its pipelines as it draws, then on one warmed
from the file with `runtime::warm_up_pipelines`, whose frame makes none. Recording that run with
`runtime::save_pipelines`, as `slash-cli run --record-warmup game.warmup.json` does when a game
stops, adds nothing the file lacks ([expected.txt](expected.txt)).

It draws on the GPU device where one starts and else on the software device, which makes no
pipelines, so the lines it prints are the same everywhere; what each device made goes to stderr:

```text
vulkan, cold: the first frame made 3 pipelines on demand
vulkan, warmed: made 3 before the first frame, 0 waiting, 0 failed
```

A game records its file by playing: `slash-cli run --record-warmup game.warmup.json`, once a level
or through an Autopilot run, adds what each run made. See
[project-format.md](../../docs/reference/project-format.md#pipeline-warm-up).
