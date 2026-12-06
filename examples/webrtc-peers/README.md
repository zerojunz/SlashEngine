# WebRTC peers

WebRTC on one machine ([docs/reference/networking.md](../../docs/reference/networking.md)).
[main.cpp](main.cpp) plays both sides itself, with a mailbox in place of the signaling server a
game would run (a WebSocket server, say):

- The host makes a `lobby` channel with the `chat` protocol, and both sides make a negotiated
  `positions` channel on stream 5, unordered and never resent. The host offers; each side sets
  what it made as its local description and posts it, with its ICE candidates, to the other.
- The guest takes the offer and answers by itself; once ICE, DTLS and SCTP are up, both are
  connected and the guest is handed the `lobby` channel.
- Text and bytes each arrive as what they were sent as (`was_string_packet()`); the position
  arrives on the negotiated channel.
- The host closes `lobby`, which closes on the guest's side too, then the connection, which
  closes the guest's channels.
- Three worlds then play over `WebRtcMultiplayerPeer`: the server adds a connection for each
  client and the clients one for the server, the clients hear of each other through the
  server, and alice's remote call reaches bob through the server's relay.

Natively, connections are ICE over UDP, DTLS by Mbed TLS and SCTP by usrsctp; web games get the
browser's RTCPeerConnection and the same calls. Candidates change each run, so the output only
says both sides sent some.
