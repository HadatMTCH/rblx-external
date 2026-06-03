#include "aimbot.h"
#include "roblox.h"
#include "console.h"
#include <cmath>

namespace Aimbot {

    Settings settings;

    /* Sticky Target State */
    static uintptr_t lockedPlayerPtr = 0;
    static float remainderX = 0.0f;
    static float remainderY = 0.0f;

    /* ── Helper: Get 2D distance ────────────────────────────────── */
    static float GetDistance2D(float x1, float y1, float x2, float y2) {
        return sqrtf(powf(x2 - x1, 2) + powf(y2 - y1, 2));
    }

    /* ── Helper: WorldToScreen ───────────────────────────────────── */
    static bool WorldToScreen(const float pos[3], const float* vm, float screenW, float screenH, float out[2]) {
        float x = pos[0] * vm[0] + pos[1] * vm[1] + pos[2] * vm[2] + vm[3];
        float y = pos[0] * vm[4] + pos[1] * vm[5] + pos[2] * vm[6] + vm[7];
        float w = pos[0] * vm[12] + pos[1] * vm[13] + pos[2] * vm[14] + vm[15];

        if (w < 0.1f) return false;

        float invW = 1.0f / w;
        x *= invW;
        y *= invW;

        out[0] = (screenW * 0.5f) + (x * screenW * 0.5f);
        out[1] = (screenH * 0.5f) - (y * screenH * 0.5f);

        return true;
    }

    /* ── Helper: Direct Mouse Move (SendInput) ───────────────────── */
    static void MoveMouse(float dx, float dy) {
        INPUT input = { 0 };
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_MOVE;
        input.mi.dx = (LONG)dx;
        input.mi.dy = (LONG)dy;
        SendInput(1, &input, sizeof(INPUT));
    }

    void Update() {
        if (!settings.enabled) {
            lockedPlayerPtr = 0;
            return;
        }

        if (!(GetAsyncKeyState(settings.key) & 0x8000)) {
            lockedPlayerPtr = 0;
            remainderX = 0;
            remainderY = 0;
            return;
        }

        /* Get necessary data */
        const auto& players = Roblox::GetPlayers();
        const float* vm = Roblox::GetViewMatrix();
        float sw = (float)Roblox::GetScreenWidth();
        float sh = (float)Roblox::GetScreenHeight();

        if (sw == 0 || sh == 0) return;

        POINT cursor;
        GetCursorPos(&cursor);
        /* Note: Since we are external, Roblox window offsets might apply if not fullscreen, 
           but usually SendInput works in desktop coords. */

        const PlayerData* target = nullptr;
        float targetScreen[2] = { 0, 0 };

        /* 1. Target Selection / Locking */
        if (lockedPlayerPtr != 0) {
            for (const auto& plr : players) {
                if (plr.ptr == lockedPlayerPtr && plr.valid && plr.health > 0) {
                    target = &plr;
                    break;
                }
            }
            if (!target) lockedPlayerPtr = 0; /* Target lost or died */
        }

        if (!target) {
            float closestDist = settings.fov;
            for (const auto& plr : players) {
                if (plr.isLocalPlayer || !plr.valid || plr.health <= 0) continue;

                float targetPos[3] = { 0, 0, 0 };
                if (settings.part == TargetPart::Head) memcpy(targetPos, plr.headPos, 12);
                else memcpy(targetPos, plr.rootPos, 12);

                float screen[2];
                if (WorldToScreen(targetPos, vm, sw, sh, screen)) {
                    /* Distance to mouse, not screen center */
                    float dist = GetDistance2D((float)cursor.x, (float)cursor.y, screen[0], screen[1]);
                    if (dist < closestDist) {
                        closestDist = dist;
                        target = &plr;
                        lockedPlayerPtr = plr.ptr;
                        targetScreen[0] = screen[0];
                        targetScreen[1] = screen[1];
                    }
                }
            }
        } else {
            /* Update locked target's screen position */
            float targetPos[3] = { 0, 0, 0 };
            if (settings.part == TargetPart::Head) memcpy(targetPos, target->headPos, 12);
            else memcpy(targetPos, target->rootPos, 12);

            float screen[2];
            if (WorldToScreen(targetPos, vm, sw, sh, screen)) {
                targetScreen[0] = screen[0];
                targetScreen[1] = screen[1];
            } else {
                lockedPlayerPtr = 0;
                target = nullptr;
            }
        }

        /* 2. Execute Aim Move */
        if (target) {
            float dx = targetScreen[0] - cursor.x;
            float dy = targetScreen[1] - cursor.y;

            /* Apply Smoothing */
            float smooth = (settings.smooth < 1.0f) ? 1.0f : settings.smooth;
            
            /* Sub-pixel Smoothing (Accumulation) */
            float moveX = (dx / smooth) + remainderX;
            float moveY = (dy / smooth) + remainderY;

            /* Extract integer part for the actual move */
            int actualX = (int)moveX;
            int actualY = (int)moveY;

            /* Store remainder for next frame */
            remainderX = moveX - (float)actualX;
            remainderY = moveY - (float)actualY;

            if (actualX != 0 || actualY != 0) {
                MoveMouse((float)actualX, (float)actualY);
            }
        }
    }
}
