#pragma once

#include <Windows.h>

enum class TargetPart {
    Head = 0,
    Torso = 1,  /* RootPart */
    Legs = 2    /* Feet/Legs */
};

namespace Aimbot {

    struct Settings {
        bool enabled = false;
        int  key = VK_RBUTTON;  /* Default Right Click */
        float fov = 150.0f;     /* FOV Circle Radius */
        float smooth = 5.0f;    /* Smoothing factor (1.0 = instant, higher = slower) */
        TargetPart part = TargetPart::Head;
        bool drawFov = true;

    };

    extern Settings settings;

    void Update();  /* Called every frame */
}
