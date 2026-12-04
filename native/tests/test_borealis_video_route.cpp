#include "qdnx_borealis.hpp"

#include <iostream>

int main() {
    qdnx::BorealisCallbacks app;
    if (app.drawVideoLayer(false)) {
        std::cerr << "A missing direct renderer must fall back to texture upload\n";
        return 1;
    }

    unsigned draws = 0;
    bool ready = false;
    app.drawGpu = [&](float scale) { ++draws; return ready && scale == 1.5f; };
    if (app.drawVideoLayer(true) || draws != 0) {
        std::cerr << "Audio-only playback must not invoke the video renderer\n";
        return 1;
    }
    if (app.drawVideoLayer(false) || draws != 1) {
        std::cerr << "The direct renderer must get one draw attempt and permit fallback\n";
        return 1;
    }
    ready = true;
    if (!app.drawVideoLayer(false, 1.5f) || draws != 2) {
        std::cerr << "Direct video output must bypass the opaque video matte and texture upload\n";
        return 1;
    }
}
