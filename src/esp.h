#pragma once
/*
 * esp.h - ESP rendering (boxes, names, health bars)
 */

#include <Windows.h>

/* Settings exposed to the menu */
struct ESPSettings {
    bool enabled = true;
    bool showNames = true;
    bool showHealth = false;
    bool showDistance = true;
    bool showBox = true;
    bool showSnapline = false;
    bool showDead = false;
    bool showSkeleton = false;
    bool showFilledBox = false;

    float espCol[3] = { 0.70f, 0.40f, 1.00f }; /* Purple */

    float maxDistance = 1000.0f;
};

namespace ESP {
    /* Get mutable settings reference */
    ESPSettings& Settings();

    /* Draw ESP for all players (call inside ImGui render) */
    void Render();
}
