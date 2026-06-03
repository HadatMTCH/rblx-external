#pragma once
/*
 * menu.h - ImGui menu interface
 */

namespace Menu {
    /* Toggle menu visibility */
    void Toggle();

    /* Check if menu is visible */
    bool IsVisible();

    /* Render the menu (call inside ImGui frame) */
    void Render();

    /* Apply dark accent theme to ImGui */
    void ApplyTheme();
}
