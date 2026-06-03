/*
 * main.cpp - Entry point for Roblox External
 *
 * Flow:
 *   1. Init debug console
 *   2. Init driver communication (NullKDriver)
 *   3. Attach to Roblox process
 *   4. Create transparent DX11 overlay
 *   5. Main render loop (menu + ESP)
 */

#include "console.h"
#include "driver.h"
#include "roblox.h"
#include "overlay.h"
#include "menu.h"
#include "esp.h"
#include "aimbot.h"

#include <Windows.h>

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    (void)hInstance; (void)hPrevInstance; (void)lpCmdLine; (void)nCmdShow;

    /* ── 1. Init Debug Console ───────────────────────────────── */
    Console::Init();
    Console::Log("Starting Roblox External...");

    /* ── 2. Init Driver Communication ────────────────────────── */
    Console::Log("Connecting to driver...");
    if (!Driver::Init()) {
        Console::Error("Failed to connect to NullKDriver. Make sure the driver is loaded.");
        Console::Log("Press ENTER to exit...");
        getchar();
        return 1;
    }

    /* ── 3. Attach to Roblox ─────────────────────────────────── */
    Console::Log("Looking for Roblox process...");

    /* Wait for Roblox to start if not running yet */
    int retries = 0;
    while (!Roblox::Init()) {
        retries++;
        if (retries > 30) {
            Console::Error("Roblox not found after 30 retries. Exiting.");
            Console::Log("Press ENTER to exit...");
            getchar();
            return 1;
        }
        Console::Warn("Waiting for Roblox... (attempt %d/30)", retries);
        Sleep(2000);
    }

    /* ── 4. Create Overlay ───────────────────────────────────── */
    Console::Log("Creating overlay...");
    if (!Overlay::Init()) {
        Console::Error("Failed to create overlay window");
        Console::Log("Press ENTER to exit...");
        getchar();
        return 1;
    }

    /* Start Background Scanner */
    Roblox::StartScanner();

    /* Apply menu theme */
    Menu::ApplyTheme();
    Console::Success("Overlay ready!");
    Console::Log("Press INSERT to toggle menu");
    Console::Log("Press END to exit");

    /* ── 5. Main Loop ────────────────────────────────────────── */
    bool running = true;

    while (running) {
        /* Check hotkeys */
        if (GetAsyncKeyState(VK_INSERT) & 1) {
            Menu::Toggle();
            Overlay::SetClickThrough(!Menu::IsVisible());
            Console::Log("Menu %s", Menu::IsVisible() ? "shown" : "hidden");
        }

        if (GetAsyncKeyState(VK_END) & 1) {
            running = false;
            break;
        }

        /* Check if Roblox is still running */
        HANDLE hCheck = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Roblox::GetPID());
        if (!hCheck) {
            Console::Warn("Roblox process closed. Exiting.");
            break;
        }
        CloseHandle(hCheck);

        /* Match overlay to Roblox window */
        HWND robloxWnd = Roblox::GetWindow();
        if (robloxWnd) {
            Overlay::MatchWindow(robloxWnd);
        }

        /* Update Roblox data */
        Roblox::Update();

        /* Begin ImGui frame */
        if (!Overlay::BeginFrame()) break;

        /* Render menu */
        Menu::Render();

        /* Render ESP */
        ESP::Render();

        /* Update Aimbot */
        Aimbot::Update();

        /* End frame */
        Overlay::EndFrame();
    }

    /* ── Cleanup ─────────────────────────────────────────────── */
    Console::Log("Shutting down...");
    Overlay::Shutdown();
    FreeConsole();

    return 0;
}
