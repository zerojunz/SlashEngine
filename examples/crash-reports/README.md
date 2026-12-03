# Crash reports

A game catches its own crashes and writes a report, and `crash.analyze` groups reports and names
the likely cause in the game's code. [main.cpp](main.cpp) starts this project headless, which
installs the handler, writes a report as a crash would, then analyzes this project's reports and
the ones a player sent for [player-game/](player-game/).

```text
handler: installed, reports in .slash/crashes/ (headless)
...
crash.analyze of a player's reports for player-game/:
reports: 3 in 2 groups
  SIGSEGV x2, versions ["1.3.0"]
    cause: cave::Bat::update at src/enemy.cpp:7 (frame 0)
...
```

- `runtime::Game::start` installs the handler (`platform::install_crash_handler`) with the
  project's name and version: a running game's reports go in the player's folder for the game
  (`platform::user_crash_folder`), a headless run's or a test's in the project's
  `.slash/crashes/`.
- A fatal signal or, on Windows, an unhandled exception writes
  `crash-<time>-<process>.crash.json` (the reason, the stack as module and offset with exported
  symbols, the last log lines, the game's and engine's versions and the platform), then the
  process dies as it would have. `platform::write_crash_report(reason)` writes one now.
- `crash.analyze` groups the reports in a folder by reason and the top of the stack, most
  reports first, and gives each group's cause: the first frame in a function the game's sources
  (`gameplay.sources`) define. With `symbols` (a build with debug information) a symbolizer names
  the crashing file and line.
- [player-game/crashes/](player-game/crashes/) holds three reports a player sent: two segfaults
  in `cave::Bat::update`, which reads the player it chases after they are gone, and an abort in
  the C library, with no frame in the game's code.

See [commands.md](../../docs/reference/commands.md#crash-reports) and
[game-projects.md](../../docs/reference/game-projects.md#crash-reports).
