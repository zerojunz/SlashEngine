#pragma once


#include <cstdint>

namespace slash::net {

enum SysCommand : std::uint8_t {
    kSysAuth,
    kSysAddPeer,
    kSysDelPeer,
    kSysRelay,
    kSysPredictInput,
    kSysPredictState,
    kSysPredictSeen,
};

}
