/*
 * menu.cpp - Custom ImGui Menu Design (Dark + Purple Theme)
 * Custom Widgets Implementation
 */

#define IMGUI_DEFINE_MATH_OPERATORS

#include "menu.h"
#include "esp.h"
#include "aimbot.h"
#include "overlay.h"
#include "imgui.h"
#include "../imgui/imgui_internal.h"
#include <string>
#include <algorithm> // For clamp
#include <cstdio>

static bool g_visible = false;
static int g_tab = 0; // 0: Aim, 1: Visuals, 2: Settings
static bool g_streamProof = true;

/* ── Custom Theme Colors ── */
static ImVec4 g_accentColor = ImVec4(0.70f, 0.40f, 1.00f, 1.00f); // Purple
static ImVec4 g_textColor = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
static ImVec4 g_bgColor = ImVec4(0.05f, 0.05f, 0.05f, 1.00f);
static ImVec4 g_childColor = ImVec4(0.09f, 0.09f, 0.11f, 1.00f);

void Menu::Toggle() {
    g_visible = !g_visible;
}

bool Menu::IsVisible() {
    return g_visible;
}

void Menu::ApplyTheme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 0.0f;
    style.FrameRounding = 0.0f;
    style.WindowPadding = ImVec2(0, 0);
    style.FramePadding = ImVec2(8, 6);
    style.ItemSpacing = ImVec2(8, 8);
    style.ScrollbarSize = 6.0f;
    style.AntiAliasedLines = true;
    style.AntiAliasedFill = true;
    
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg]       = g_bgColor;
    colors[ImGuiCol_ChildBg]        = g_childColor;
    colors[ImGuiCol_Border]         = ImVec4(0.20f, 0.20f, 0.20f, 0.50f);
    colors[ImGuiCol_Text]           = g_textColor;
    colors[ImGuiCol_Header]         = ImVec4(g_accentColor.x, g_accentColor.y, g_accentColor.z, 0.20f);
    colors[ImGuiCol_HeaderHovered]  = ImVec4(g_accentColor.x, g_accentColor.y, g_accentColor.z, 0.30f);
    colors[ImGuiCol_HeaderActive]   = ImVec4(g_accentColor.x, g_accentColor.y, g_accentColor.z, 0.40f);
    colors[ImGuiCol_Button]         = g_childColor; // Tabs use this
    colors[ImGuiCol_ButtonHovered]  = ImVec4(0.15f, 0.15f, 0.18f, 1.00f);
    colors[ImGuiCol_ButtonActive]   = ImVec4(0.20f, 0.20f, 0.24f, 1.00f);
    // Standard widgets fallback
    colors[ImGuiCol_CheckMark]      = g_accentColor;
    colors[ImGuiCol_SliderGrab]     = g_accentColor;
    colors[ImGuiCol_FrameBg]        = ImVec4(0.12f, 0.12f, 0.14f, 1.00f);
}

/* ── Custom Widgets ────────────────────────────────────────── */

// Minimalist Checkbox: Small square logic
bool CustomCheckbox(const char* label, bool* v) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;

    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 label_size = ImGui::CalcTextSize(label, NULL, true);
    
    const float square_sz = 14.0f; // Small size request
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect total_bb(pos, ImVec2(pos.x + square_sz + style.ItemInnerSpacing.x + label_size.x, pos.y + square_sz)); // total size
    
    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(total_bb, id)) return false;

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);
    if (pressed) {
        *v = !(*v);
        ImGui::MarkItemEdited(id);
    }

    ImDrawList* draw = window->DrawList;
    
    // Draw Box
    ImRect check_bb(pos, ImVec2(pos.x + square_sz, pos.y + square_sz));
    draw->AddRectFilled(check_bb.Min, check_bb.Max, ImGui::GetColorU32(ImVec4(0.15f, 0.15f, 0.18f, 1.0f))); // Bg
    
    // Draw Check/Fill
    if (*v) {
        // Full fill style (reference image)
        draw->AddRectFilled(ImVec2(check_bb.Min.x + 2, check_bb.Min.y + 2), 
                            ImVec2(check_bb.Max.x - 2, check_bb.Max.y - 2), 
                            ImGui::GetColorU32(g_accentColor));
    }

    // Draw Label
    if (label_size.x > 0.0f) {
        ImGui::RenderText(ImVec2(check_bb.Max.x + style.ItemInnerSpacing.x, check_bb.Min.y), label);
    }

    return pressed;
}

// Minimalist Slider: Thin line, circle grab
bool CustomSlider(const char* label, float* v, float v_min, float v_max, const char* format) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;

    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
    
    // Layout: Label (Top Left) -- Value (Top Right) -- Slider (Bottom)
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = 24.0f; // total height
    
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect total_bb(pos, ImVec2(pos.x + w, pos.y + h));
    
    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(total_bb, id)) return false;
    
    // Draw Label
    ImGui::RenderText(pos, label);
    
    // Draw Value
    char value_buf[64];
    sprintf_s(value_buf, format, *v);
    const ImVec2 value_sz = ImGui::CalcTextSize(value_buf);
    ImGui::RenderText(ImVec2(pos.x + w - value_sz.x, pos.y), value_buf);

    // Slider Interaction Area
    const float slider_y = pos.y + 18.0f;
    const ImRect slider_bb(ImVec2(pos.x, slider_y - 4), ImVec2(pos.x + w, slider_y + 4));

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(slider_bb, id, &hovered, &held);
    
    if (held || pressed) {
        float mouse_x = g.IO.MousePos.x;
        float normalized = (mouse_x - slider_bb.Min.x) / (slider_bb.Max.x - slider_bb.Min.x);
        normalized = std::clamp(normalized, 0.0f, 1.0f);
        
        float new_val = v_min + normalized * (v_max - v_min);
        // Snap/Round if needed? usually fine for float
        *v = new_val;
        ImGui::MarkItemEdited(id);
    }
    
    // Draw Slider Logic
    float fraction = (*v - v_min) / (v_max - v_min);
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    
    ImDrawList* draw = window->DrawList;
    
    // Track Bg
    ImVec2 track_p1(slider_bb.Min.x, slider_y);
    ImVec2 track_p2(slider_bb.Max.x, slider_y);
    draw->AddLine(track_p1, track_p2, ImGui::GetColorU32(ImVec4(0.25f, 0.25f, 0.30f, 1.0f)), 2.0f);
    
    // Track Active
    ImVec2 active_p2(slider_bb.Min.x + (slider_bb.Max.x - slider_bb.Min.x) * fraction, slider_y);
    draw->AddLine(track_p1, active_p2, ImGui::GetColorU32(g_accentColor), 2.0f);
    
    // Grab Circle
    draw->AddCircleFilled(active_p2, 5.0f, ImGui::GetColorU32(g_accentColor));
    
    return pressed;
}


/* Helper for tab buttons */
static void DrawTabButton(const char* label, int tabIndex, float width, float height) {
    if (g_tab == tabIndex) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, g_accentColor);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.6f, 1.0f));
    }
    
    if (ImGui::Button(label, ImVec2(width, height))) {
        g_tab = tabIndex;
    }
    
    if (g_tab == tabIndex) {
        ImVec2 p_min = ImGui::GetItemRectMin();
        ImVec2 p_max = ImGui::GetItemRectMax();
        p_min.y = p_max.y - 2;
        ImGui::GetWindowDrawList()->AddRectFilled(p_min, p_max, ImGui::GetColorU32(g_accentColor));
    }
    
    ImGui::PopStyleColor(2);
}

void Menu::Render() {
    if (!g_visible) return;

    ApplyTheme();

    ImGui::SetNextWindowSize(ImVec2(600, 450), ImGuiCond_FirstUseEver);
    ImGui::Begin("Roblox External", &g_visible, ImGuiWindowFlags_NoDecoration);

    ImVec2 p = ImGui::GetWindowPos();
    ImVec2 s = ImGui::GetWindowSize();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    /* ── Header ────────────────────────────────────────────────── */
    // Top purple line
    draw->AddRectFilled(p, ImVec2(p.x + s.x, p.y + 2), ImGui::GetColorU32(g_accentColor));
    
    // Title Text - Updated
    ImGui::SetCursorPos(ImVec2(10, 8));
    ImGui::TextColored(g_textColor, "RaditImut | External");
    
    /* ── Tabs ──────────────────────────────────────────────────── */
    ImGui::SetCursorPos(ImVec2(0, 30));
    float tabWidth = s.x / 3.0f;
    float tabHeight = 30.0f;
    
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    DrawTabButton("Aim", 0, tabWidth, tabHeight); ImGui::SameLine();
    DrawTabButton("Visuals", 1, tabWidth, tabHeight); ImGui::SameLine();
    DrawTabButton("Settings", 2, tabWidth, tabHeight); 
    ImGui::PopStyleVar();

    /* ── Content Area ──────────────────────────────────────────── */
    ImGui::SetCursorPos(ImVec2(10, 70));
    
    float contentW = s.x - 20;
    float contentH = s.y - 80;
    
    if (g_tab == 0) { // Aim
        Aimbot::Settings& aim = Aimbot::settings;
        
        ImGui::BeginChild("AimLeft", ImVec2(contentW * 0.5f - 5, contentH), true);
        ImGui::TextColored(g_accentColor, "Aimbot Configuration");
        ImGui::Separator();
        ImGui::Spacing();
        
        CustomCheckbox("Enable Aimbot", &aim.enabled);
        CustomCheckbox("Draw FOV Circle", &aim.drawFov);
        ImGui::Spacing();
        
        ImGui::Text("Target Part");
        const char* parts[] = { "Head", "Torso", "Legs" };
        int currentPart = (int)aim.part;
        ImGui::PushItemWidth(120);
        // Combo uses standard style, maybe we can accept that? User didn't ask for custom Combo.
        if (ImGui::Combo("##Part", &currentPart, parts, IM_ARRAYSIZE(parts))) {
            aim.part = (TargetPart)currentPart;
        }
        ImGui::PopItemWidth();
        
        ImGui::EndChild();
        ImGui::SameLine();
        
        ImGui::BeginChild("AimRight", ImVec2(contentW * 0.5f - 5, contentH), true);
        ImGui::TextColored(g_accentColor, "Extra Configuration");
        ImGui::Separator();
        ImGui::Spacing();
        
        CustomSlider("FOV Size", &aim.fov, 10.0f, 800.0f, "%.0f");
        ImGui::Spacing();
        CustomSlider("Smoothness", &aim.smooth, 1.0f, 20.0f, "%.1f");
        
        ImGui::Spacing();
        ImGui::Text("Aimbot Keybind");
        const char* keys[] = { "Right Click", "Left Alt", "X Key", "Left Click" };
        int keyIndices[] = { VK_RBUTTON, VK_LMENU, 'X', VK_LBUTTON };
        static int currentKeyIdx = 0;
        ImGui::PushItemWidth(120);
        if (ImGui::Combo("##Key", &currentKeyIdx, keys, IM_ARRAYSIZE(keys))) {
            aim.key = keyIndices[currentKeyIdx];
        }
        ImGui::PopItemWidth();
        
        ImGui::EndChild();
    }
    else if (g_tab == 1) { // Visuals (ESP)
        ESPSettings& esp = ESP::Settings();
        
        ImGui::BeginChild("VisLeft", ImVec2(contentW * 0.5f - 5, contentH), true);
        ImGui::TextColored(g_accentColor, "ESP Main");
        ImGui::Separator();
        ImGui::Spacing();
        
        CustomCheckbox("Enable ESP", &esp.enabled);
        CustomCheckbox("Show Boxes", &esp.showBox);
        CustomCheckbox("Show Names", &esp.showNames);
        CustomCheckbox("Show Health", &esp.showHealth);
        CustomCheckbox("Show Snaplines", &esp.showSnapline);
        CustomCheckbox("Show Dead/Corpse", &esp.showDead);
        CustomCheckbox("Show Skeleton", &esp.showSkeleton);
        CustomCheckbox("Filled Box (Chams)", &esp.showFilledBox);
        
        ImGui::EndChild();
        ImGui::SameLine();
        
        ImGui::BeginChild("VisRight", ImVec2(contentW * 0.5f - 5, contentH), true);
        ImGui::TextColored(g_accentColor, "ESP Settings");
        ImGui::Separator();
        ImGui::Spacing();
        
        CustomSlider("Max Distance", &esp.maxDistance, 100.0f, 5000.0f, "%.0f");
        
        ImGui::Spacing();
        ImGui::Text("ESP Color");
        ImGui::ColorEdit3("##ESPCol", esp.espCol);
        
        ImGui::EndChild();
    }
    else if (g_tab == 2) { // Settings
        ImGui::BeginChild("Sett", ImVec2(contentW, contentH), true);
        ImGui::TextColored(g_accentColor, "Menu Settings");
        ImGui::Separator();
        ImGui::Spacing();
        
        ImGui::Text("Theme Color");
        ImGui::ColorEdit3("Accent Color", (float*)&g_accentColor);
        
        ImGui::Spacing();
        ImGui::TextColored(g_accentColor, "Overlay Settings");
        ImGui::Separator();
        ImGui::Spacing();
        if (CustomCheckbox("Streamproof (Hide from OBS)", &g_streamProof)) {
            Overlay::SetStreamProof(g_streamProof);
        }

        ImGui::Dummy(ImVec2(0, 10));
        ImGui::TextDisabled("Build: External");
        
        ImGui::EndChild();
    }

    ImGui::End();
}
