/*
 * esp.cpp - ESP rendering with world-to-screen projection
 */

#include "esp.h"
#include "roblox.h"
#include "aimbot.h"
#include "imgui.h"
#include "menu.h" // Added for IsVisible check
#include "overlay.h" // Added for window handle
#include <cmath>
#include <cstdio>

static ESPSettings g_settings;

ESPSettings& ESP::Settings() { return g_settings; }

/* ── World to Screen using 4x4 ViewProjection matrix ─────────── */


/* ── World to Screen using 4x4 ViewProjection matrix ─────────── */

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

    /* Basic screen clipping to prevent garbage lines when points are way off-screen */
    return (out[0] > -1000.0f && out[0] < screenW + 1000.0f && out[1] > -1000.0f && out[1] < screenH + 1000.0f);
}

/* ── Distance between two 3D points ──────────────────────────── */

static float Distance3D(const float a[3], const float b[3]) {
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = a[2] - b[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

/* ── Get color from health percentage ────────────────────────── */

static ImU32 HealthColor(float health, float maxHealth) {
    if (maxHealth <= 0.0f) return IM_COL32(255, 255, 255, 255);
    float pct = health / maxHealth;
    if (pct > 1.0f) pct = 1.0f;
    if (pct < 0.0f) pct = 0.0f;

    /* Green to red gradient */
    int r = (int)((1.0f - pct) * 255.0f);
    int g = (int)(pct * 255.0f);
    return IM_COL32(r, g, 0, 255);
}

/* ── Render ──────────────────────────────────────────────────── */

void ESP::Render() {
    if (!g_settings.enabled) return;

    const float* vm = Roblox::GetViewMatrix();
    const auto& players = Roblox::GetPlayers();
    float sw = (float)Roblox::GetScreenWidth();
    float sh = (float)Roblox::GetScreenHeight();

    if (sw <= 0.0f || sh <= 0.0f) return;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    if (!draw) return;

    /* We need local player position for distance calc */
    float localPos[3] = { 0, 0, 0 };
    uintptr_t localID = 0;

    for (auto& p : players) {
        if (p.isLocalPlayer) {
            memcpy(localPos, p.rootPos, sizeof(localPos));
            localID = p.ptr;
            break;
        }
    }

    for (auto& player : players) {
        if (player.isLocalPlayer || player.ptr == localID) continue; /* Robust self-check */
        if (!player.valid) continue;

        /* Filter dead players/objects */
        if (!g_settings.showDead && player.health <= 0.1f) continue;

        /* Filter garbage positions (0,0,0 or extreme values) */
        if (player.rootPos[0] == 0.0f && player.rootPos[1] == 0.0f && player.rootPos[2] == 0.0f) continue;
        if (abs(player.rootPos[0]) > 50000.0f || abs(player.rootPos[1]) > 50000.0f || abs(player.rootPos[2]) > 50000.0f) continue;

        float dist = Distance3D(localPos, player.rootPos);
        if (dist > g_settings.maxDistance) continue;
        
        /* Select Color (Global) */
        ImU32 color = IM_COL32((int)(g_settings.espCol[0]*255), (int)(g_settings.espCol[1]*255), (int)(g_settings.espCol[2]*255), 255);

        float boxX, boxY, boxW, boxH;
        float headScreen[2], feetScreen[2];

        if (player.hasLimbs) {
            /* ── Dynamic Box from Limbs (Wide Model Support) ─────── */
            float screenPoints[6][2];
            bool  validPoints[6];
            int   validCount = 0;

            const float* worldPoints[6] = { 
                player.headPos, player.rootPos, 
                player.lFoot, player.rFoot, 
                player.lHand, player.rHand 
            };

            /* Project all available points */
            for (int i = 0; i < 6; i++) {
                float wp[3] = { worldPoints[i][0], worldPoints[i][1], worldPoints[i][2] };
                if (i == 0) wp[1] += 0.8f; // Head top padding
                if (i == 2 || i == 3) wp[1] -= 0.5f; // Feet bottom padding

                validPoints[i] = WorldToScreen(wp, vm, sw, sh, screenPoints[i]);
                if (validPoints[i]) validCount++;
            }

            /* 
               Strict Clipping: If essential points are behind camera, or 
               if we have too few valid points to form a reliable box, skip.
            */
            if (!validPoints[0] || !validPoints[1] || validCount < 4) continue;

            float minX = 10000.0f, minY = 10000.0f;
            float maxX = -10000.0f, maxY = -10000.0f;

            for (int i = 0; i < 6; i++) {
                if (!validPoints[i]) continue;
                if (screenPoints[i][0] < minX) minX = screenPoints[i][0];
                if (screenPoints[i][0] > maxX) maxX = screenPoints[i][0];
                if (screenPoints[i][1] < minY) minY = screenPoints[i][1];
                if (screenPoints[i][1] > maxY) maxY = screenPoints[i][1];
            }

            /* Add padding */
            float padX = (maxX - minX) * 0.02f;
            float padY = (maxY - minY) * 0.02f;
            
            boxX = minX - padX;
            boxY = minY - padY;
            boxW = (maxX - minX) + (padX * 2.0f);
            boxH = (maxY - minY) + (padY * 2.0f);

            /* Set head/feet screen for snaplines/text */
            headScreen[0] = boxX + boxW * 0.5f;
            headScreen[1] = boxY;
            feetScreen[0] = boxX + boxW * 0.5f;
            feetScreen[1] = boxY + boxH;

        } else {
            /* ── Fallback: Static Height-Width ───────────────────── */
            /* For obfuscated PF rigs where head/root may be same part or very close,
               estimate a full character height: ~5.5 studs total */
            float feetPos[3] = { player.rootPos[0], player.rootPos[1] - 3.0f, player.rootPos[2] };
            float headTopPos[3] = { player.rootPos[0], player.rootPos[1] + 2.5f, player.rootPos[2] };

            if (!WorldToScreen(headTopPos, vm, sw, sh, headScreen)) continue;
            if (!WorldToScreen(feetPos, vm, sw, sh, feetScreen)) continue;

            boxH = feetScreen[1] - headScreen[1];
            if (abs(boxH) < 1.0f) continue; /* Too small or glitch */

            boxW = boxH * 0.45f;
            boxX = headScreen[0] - boxW * 0.5f;
            boxY = headScreen[1];
        }

        /* Sanity check box dimensions to prevent full screen bugs (stretching) */
        if (boxW > sw * 0.9f || boxH > sh * 0.9f || boxW < 0.1f || boxH < 0.1f) continue; 
        if (boxX < -sw || boxX > sw*2 || boxY < -sh || boxY > sh*2) continue;

        /* ── Bounding Box ──────────────────────────────────────── */
        if (g_settings.showFilledBox) {
            ImU32 filledColor = IM_COL32((int)(g_settings.espCol[0]*255), (int)(g_settings.espCol[1]*255), (int)(g_settings.espCol[2]*255), 60);
            draw->AddRectFilled(
                ImVec2(boxX, boxY),
                ImVec2(boxX + boxW, boxY + boxH),
                filledColor
            );
        }

        if (g_settings.showBox) {
            /* Outline */
            draw->AddRect(
                ImVec2(boxX - 1, boxY - 1),
                ImVec2(boxX + boxW + 1, boxY + boxH + 1),
                IM_COL32(0, 0, 0, 200), 0.0f, 0, 2.0f
            );
            /* Main box */
            draw->AddRect(
                ImVec2(boxX, boxY),
                ImVec2(boxX + boxW, boxY + boxH),
                color, 0.0f, 0, 1.0f
            );
        }

        /* ── Snapline ──────────────────────────────────────────── */
        if (g_settings.showSnapline) {
            draw->AddLine(
                ImVec2(sw * 0.5f, sh),
                ImVec2(headScreen[0], feetScreen[1]),
                IM_COL32(255, 255, 255, 255), 1.0f
            );
        }

        /* ── Skeleton ──────────────────────────────────────────── */
        if (g_settings.showSkeleton && player.hasLimbs) {
            float sHead[2], sRoot[2], sLFoot[2], sRFoot[2], sLHand[2], sRHand[2];
            bool vHead = WorldToScreen(player.headPos, vm, sw, sh, sHead);
            bool vRoot = WorldToScreen(player.rootPos, vm, sw, sh, sRoot);
            bool vLFoot = WorldToScreen(player.lFoot, vm, sw, sh, sLFoot);
            bool vRFoot = WorldToScreen(player.rFoot, vm, sw, sh, sRFoot);
            bool vLHand = WorldToScreen(player.lHand, vm, sw, sh, sLHand);
            bool vRHand = WorldToScreen(player.rHand, vm, sw, sh, sRHand);

            if (vHead && vRoot) {
                // Spine
                draw->AddLine(ImVec2(sHead[0], sHead[1]), ImVec2(sRoot[0], sRoot[1]), color, 1.5f);
                // Legs
                if (vLFoot) draw->AddLine(ImVec2(sRoot[0], sRoot[1]), ImVec2(sLFoot[0], sLFoot[1]), color, 1.5f);
                if (vRFoot) draw->AddLine(ImVec2(sRoot[0], sRoot[1]), ImVec2(sRFoot[0], sRFoot[1]), color, 1.5f);
                // Arms
                // We'll connect arms to roughly the upper chest area, but since we don't have UpperTorso position cached separately
                // we'll approximate it as halfway between Head and Root.
                float sChest[2] = { (sHead[0] + sRoot[0]) * 0.5f, (sHead[1] + sRoot[1]) * 0.5f };
                if (vLHand) draw->AddLine(ImVec2(sChest[0], sChest[1]), ImVec2(sLHand[0], sLHand[1]), color, 1.5f);
                if (vRHand) draw->AddLine(ImVec2(sChest[0], sChest[1]), ImVec2(sRHand[0], sRHand[1]), color, 1.5f);
            }
        }

        /* ── Player Name ───────────────────────────────────────── */
        if (g_settings.showNames && !player.name.empty()) {
            ImVec2 textSize = ImGui::CalcTextSize(player.name.c_str());
            float textX = headScreen[0] - textSize.x * 0.5f;
            float textY = boxY - textSize.y - 4.0f;

            /* Shadow */
            draw->AddText(ImVec2(textX + 1, textY + 1), IM_COL32(0, 0, 0, 200), player.name.c_str());
            draw->AddText(ImVec2(textX, textY), IM_COL32(255, 255, 255, 255), player.name.c_str());
        }

        /* ── Health Bar ────────────────────────────────────────── */
        if (g_settings.showHealth) {
            float barW = 3.0f;
            float barX = boxX - barW - 3.0f;
            float healthPct = (player.maxHealth > 0.1f) ? (player.health / player.maxHealth) : 0.0f;
            if (healthPct > 1.0f) healthPct = 1.0f;
            if (healthPct < 0.0f) healthPct = 0.0f;

            float filledH = boxH * healthPct;

            /* Background */
            draw->AddRectFilled(
                ImVec2(barX, boxY),
                ImVec2(barX + barW, boxY + boxH),
                IM_COL32(0, 0, 0, 180)
            );
            /* Health fill (from bottom up) */
            draw->AddRectFilled(
                ImVec2(barX, boxY + boxH - filledH),
                ImVec2(barX + barW, boxY + boxH),
                HealthColor(player.health, player.maxHealth)
            );
            /* Outline */
            draw->AddRect(
                ImVec2(barX, boxY),
                ImVec2(barX + barW, boxY + boxH),
                IM_COL32(0, 0, 0, 255)
            );
        }

        /* ── Distance ──────────────────────────────────────────── */
        if (g_settings.showDistance) {
            char distText[32];
            snprintf(distText, sizeof(distText), "[%.0fm]", dist);
            ImVec2 textSize = ImGui::CalcTextSize(distText);
            float textX = headScreen[0] - textSize.x * 0.5f;
            float textY = boxY + boxH + 2.0f;

            draw->AddText(ImVec2(textX + 1, textY + 1), IM_COL32(0, 0, 0, 200), distText);
            draw->AddText(ImVec2(textX, textY), IM_COL32(200, 200, 200, 255), distText);
        }
    }

    /* ── Aimbot FOV Circle ─────────────────────────────────── */
    if (Aimbot::settings.enabled && Aimbot::settings.drawFov) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(Overlay::GetWindow(), &p);
        
        draw->AddCircle(
            ImVec2((float)p.x, (float)p.y),
            Aimbot::settings.fov,
            IM_COL32(255, 255, 255, 255),
            64, 1.0f
        );
    }
}
