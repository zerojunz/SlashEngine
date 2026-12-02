# Sound graph

A laser made as it plays, by a `.audio.json` file's `graph` ([sfx/laser.audio.json](sfx/laser.audio.json)):
a square wave whose frequency an envelope drops from the graph's `pitch` input to a quarter of
it, shaped by a second envelope, softened by a low-pass filter and echoed by a delay. No sound
file is committed. [calls.jsonl](calls.jsonl) sends the calls an agent makes over MCP or
JSON-RPC and [results.jsonl](results.jsonl) holds the replies:

1. `audio.analyze` plays the graph on its own and measures it: its loudness, peaks and octave
   bands, at the default pitch of 880 Hz and with `parameters` setting it to 220, where the
   energy moves to the lower bands. A misspelt parameter fails with "did you mean".
2. A `SoundPlayer` plays the graph with its `parameters` setting the pitch to 440, and
   `audio.state` shows it playing, then finished once the graph's `length` of 0.6 seconds is
   over.

The graph's members and node types are in [scene-format](../../docs/reference/scene-format.md#sound-graphs).
