#pragma once

#include <cstdint>

namespace qdnx {

// libnx rejects a second socketInitialize call while the soc: device exists.
// Preserve the real initialization result if the pre-launch hook did not install it.
template<class IsRegistered, class Initialize>
std::uint32_t reuseOrInitializeSockets(IsRegistered isRegistered, Initialize initialize) {
    return isRegistered() ? 0 : initialize();
}

}
