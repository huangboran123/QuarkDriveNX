#pragma once

#include <functional>

#include "qdnx_input.hpp"

namespace qdnx {

struct BorealisCallbacks {
    std::function<const View&()> view;
    std::function<bool(std::uint64_t, std::uint64_t, std::uint64_t, TouchAction)> tick;
    std::function<void(Tick, Tick, Tick)> presented;
    std::function<void()> closing;
    // Draw the video before NanoVG's overlay. The active edition supplies
    // either the Deko draw or wiliwili's OpenGL texture quad, never both.
    std::function<bool(float)> drawGpu{};

    bool drawVideoLayer(bool audioOnly, float windowScale = 1.f) const {
        return !audioOnly && drawGpu && drawGpu(windowScale);
    }
};

int runBorealis(Renderer& legacy, const BorealisCallbacks& app);

}
