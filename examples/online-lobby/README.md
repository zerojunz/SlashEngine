# Online lobby

Players meeting in a lobby and talking in its voice room, as Epic Online Services' lobbies and
voice chat, on the test online service sessions run. [calls.jsonl](calls.jsonl) sends the calls
an agent makes over MCP or JSON-RPC and [results.jsonl](results.jsonl) holds the replies:

1. `online.test` names the player Sam and has other players host three lobbies in the
   `race:eu` bucket: Kim and Lee's on the canyon track, Max and Noa's (full) on the canyon too,
   and Ola's on the coast. Kim talks once someone shares a voice room with them. The test service
   starts over and logs Sam in at once.
2. Sam searches for canyon lobbies with room: only Kim and Lee's, `hosted-1`, is found. Sam joins
   it, and a tick later Kim starts talking.
3. Sam sets their own `car` attribute and mutes Lee for themselves. Changing the lobby's `track`
   fails at once: only its owner, Kim, may.
4. `online.state` shows the lobby with its three members, who is talking and who Sam muted; Sam
   leaves, and `events.read` lists `lobbies_found`, `lobby_joined`,
   `voice_talking`, `lobby_updated` and `lobby_left` as they happened.

A game makes the same calls through `slash/services/online.hpp`; in an exported game an SDK
package's online backend does the work. See
[services](../../docs/reference/services.md#lobbies-and-voice-chat).
