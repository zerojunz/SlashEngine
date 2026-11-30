# Net prediction

Client-side prediction and lag compensation over a slow link, as Unreal's predicted character
movement. [main.cpp](main.cpp) runs three worlds in one program, a server and two clients, on a
[local network](../../docs/reference/networking.md#local-networks) with 6 ticks (100 ms) of lag
each way, so every run prints the same ([expected.txt](expected.txt)).

The player has a `NetPredict`: the first client, the driver, controls it, and its `walk`
function, which every peer registers with `add_prediction`, moves it a unit a tick and stops it
at the gate while the gate is shut. A `NetRewind` has the server keep where it was.

- The driver gives an input each tick with `Multiplayer::input`. It moves at once on the driver's
  screen; the server runs the inputs as they arrive, 6 ticks later, and sends its state back. The
  watcher, the second client, shows the player 0.1 seconds behind the newest state it has heard,
  moving smoothly every tick.
- The watcher shoots where it sees the player, and the shot reaches the server 6 ticks later. The
  server has the player further on by then, so the shot misses there; `rewind` to the tick the
  watcher showed (`view_tick`) puts the player back where the watcher saw it, and the shot hits.
- The server shuts the gate at tick 95 of the walk, when the driver has already walked past x 93,
  where the gate stops the player. The driver doesn't know yet and walks on through it, but the
  server's state stops at the gate: the driver takes the server's word, replays the inputs since,
  and emits `prediction_corrected`, until the gate's `NetSync` reaches it and its own prediction
  stops there too.
