#pragma once
/*
 * roblox.h - Roblox data model traversal
 */

#include <Windows.h>
#include <cstdint>
#include <string>
#include <vector>

struct PlayerData {
    std::string name;
    float headPos[3];       /* x, y, z world position of head */
    float rootPos[3];       /* x, y, z world position of HumanoidRootPart */
    float health;
    float maxHealth;
    /* Limb positions for dynamic bounding box */
    float lFoot[3];
    float rFoot[3];
    float lHand[3];
    float rHand[3];
    bool  hasLimbs;
    bool  isLocalPlayer;
    uintptr_t ptr;          /* Raw Player Pointer */
    uintptr_t humanoid;     /* Cached Humanoid Pointer */
    bool  valid;
};

namespace Roblox {

    /* Initialize - find process, get base address */
    bool Init();

    /* Update all game data (call each frame) */
    void Update();

    /* ── Multithreaded Scanner ───────────────────────── */
    void StartScanner();
    void StopScanner();

    /* Getters */
    DWORD GetPID();
    uintptr_t GetBase();
    const float* GetViewMatrix();    /* 4x4 float matrix */
    const std::vector<PlayerData>& GetPlayers();
    int GetScreenWidth();
    int GetScreenHeight();
    HWND GetWindow();
}
