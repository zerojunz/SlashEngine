#pragma once

// The sys commands of multiplayer packets (multiplayer.cpp) that prediction (prediction.cpp) also
// sends.

#include <cstdint>

namespace slash::net {

// SceneMultiplayer::SysCommands.
enum SysCommand : std::uint8_t {
    kSysAuth,
    kSysAddPeer,
    kSysDelPeer,
    kSysRelay,
    // Prediction (prediction.cpp), each with compact JSON after the peer ID: a controller's
    // inputs, the server's state of a predicted entity, and the tick a client shows.
    kSysPredictInput,
    kSysPredictState,
    kSysPredictSeen,
};

} // namespace slash::net
