/*
 * roblox.cpp - Roblox data model traversal
 *
 * Traverses: DataModel -> Players -> Characters -> HumanoidRootPart/Head
 * Also reads the Camera ViewMatrix for world-to-screen projection.
 */

#include "roblox.h"
#include "driver.h"
#include "console.h"
#include "esp.h"
#include "../Offsets/Offsets.hpp"
#include <TlHelp32.h>
#include <cmath>
#include <map>
#include <cctype> /* isdigit */
#include <thread>
#include <atomic>
#include <mutex>

static std::atomic<bool> g_scannerRunning = false;
static std::thread g_scannerThread;
static std::mutex g_playerListMutex; // Protects g_playerCache

static DWORD       g_pid = 0;
static uintptr_t   g_base = 0;
static HWND        g_hwnd = NULL;
static float        g_viewMatrix[16] = {};
static std::vector<PlayerData> g_players;
static int          g_screenW = 0;
static int          g_screenH = 0;

/* ── Globals for Game State & Caching ──────────────────────────── */
static uintptr_t    g_lastLocalPlayer = 0;
static uintptr_t    g_localHumanoid = 0;
static uintptr_t    g_lastCharacter = 0;
static uintptr_t    g_currentDataModel = 0;
static uintptr_t    g_playersService = 0;
static uintptr_t    g_workspaceService = 0;
static DWORD        g_lastPlayerUpdate = 0;
static DWORD        g_lastEntityUpdate = 0;
static std::map<long long, std::string> g_idToName;

/* ── Helper: Find Roblox PID ───────────────────────────────────── */

static DWORD FindRobloxPID() {
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);

    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return pid;
}

/* ── Helper: Find Roblox Window ────────────────────────────────── */

struct EnumData { DWORD pid; HWND result; };

static BOOL CALLBACK EnumWindowProc(HWND hwnd, LPARAM lp) {
    EnumData* data = (EnumData*)lp;
    DWORD wndPid = 0;
    GetWindowThreadProcessId(hwnd, &wndPid);

    if (wndPid == data->pid && IsWindowVisible(hwnd)) {
        char title[256] = {};
        GetWindowTextA(hwnd, title, 256);
        if (strlen(title) > 0) {
            data->result = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

static HWND FindRobloxWindow(DWORD pid) {
    EnumData data{ pid, NULL };
    EnumWindows(EnumWindowProc, (LPARAM)&data);
    return data.result;
}

/* ── Helper: Get class name ──────────────────────────────────────── */

static std::string GetRobloxClassName(DWORD pid, uintptr_t instance) {
    if (!instance) return "";

    uintptr_t classDesc = Driver::Read<uintptr_t>(pid, instance + Offsets::Instance::ClassDescriptor);
    if (!classDesc) return "";

    /* 
       ClassDescriptor + 0x8 contains a POINTER to the string struct.
       We must dereference it first.
    */
    uintptr_t stringPtr = Driver::Read<uintptr_t>(pid, classDesc + Offsets::Instance::ClassName);
    if (!stringPtr) return "";

    return Driver::ReadRobloxString(pid, stringPtr, 0);
}

/* ── Helper: Get position from a Part (CFrame) ────────────────── */

static bool GetPartPosition(DWORD pid, uintptr_t part, float outPos[3]) {
    if (!part) return false;

    uintptr_t primitive = Driver::Read<uintptr_t>(pid, part + Offsets::BasePart::Primitive);
    if (!primitive) return false;

    /* CFrame at Primitive + CFrame offset. Position is at CFrame + 0x0C*3 = the translation part */
    /* CFrame layout: 3x3 rotation matrix (9 floats) then 3 position floats */
    /* So position is at CFrame + 36 bytes (9 * 4) = offset 0x24 from CFrame start */
    /* Actually in Roblox, the CFrame stores rotation 3x3 then position xyz */

    float cframe[12] = {};
    Driver::ReadRaw(pid, primitive + Offsets::Primitive::Rotation, cframe, sizeof(cframe));

    /* CFrame memory layout: [r00, r01, r02, r10, r11, r12, r20, r21, r22, px, py, pz] */
    outPos[0] = cframe[9];   /* X */
    outPos[1] = cframe[10];  /* Y */
    outPos[2] = cframe[11];  /* Z */

    return (outPos[0] != 0.0f || outPos[1] != 0.0f || outPos[2] != 0.0f);
}

/* ── Helper: Get children list ─────────────────────────────────── */

static std::vector<uintptr_t> GetChildren(DWORD pid, uintptr_t parent) {
    std::vector<uintptr_t> result;
    if (!parent) return result;

    /* 
       Roblox Children Vector Structure:
       instance + 0x70 -> Pointer to [begin, end, cap]
       Each entry is 16 bytes (shared_ptr): [instance_ptr, control_block_ptr]
    */
    uintptr_t vectorStruct = Driver::Read<uintptr_t>(pid, parent + Offsets::Instance::ChildrenStart);
    if (!vectorStruct) return result;

    uintptr_t begin = Driver::Read<uintptr_t>(pid, vectorStruct + 0x0);
    uintptr_t end = Driver::Read<uintptr_t>(pid, vectorStruct + 0x8);

    if (!begin || !end || end <= begin) return result;

    size_t bytes = end - begin;
    size_t count = bytes / 16;
    
    if (count > 10000) count = 10000; // Cap at 10k to prevent crazy memory usage
    if (count == 0) return result;

    /* Bulk Read Optimization */
    std::vector<unsigned char> buffer(count * 16);
    if (Driver::ReadRaw(pid, begin, buffer.data(), buffer.size())) {
        for (size_t i = 0; i < count; i++) {
            // Child pointer is at offset 0 of each 16-byte chunk
            uintptr_t child = *reinterpret_cast<uintptr_t*>(&buffer[i * 16]);
            if (child) result.push_back(child);
        }
    }

    return result;
}

static uintptr_t FindChildByClass(DWORD pid, uintptr_t parent, const std::string& className) {
    auto children = GetChildren(pid, parent);
    // Debug log only for rare events or first run
    static int logCount = 0;
    bool debug = (logCount < 50 && (className == "Players" || className == "Workspace"));

    if (debug) Console::Log("FindChildByClass: Searching for '%s' in %llX (Children: %d)", className.c_str(), parent, (int)children.size());

    for (auto& child : children) {
        std::string cls = GetRobloxClassName(pid, child);
        if (debug && logCount < 50) {
             Console::Log("  > Arg: %llX | Class: '%s' vs '%s'", child, cls.c_str(), className.c_str());
        }
        if (cls == className) {
            if (debug) {
                Console::Success("  > MATCH! Found %llX", child);
                logCount++;
            }
            return child;
        }
    }
    if (debug) logCount++;
    return 0;
}

static uintptr_t FindChildByName(DWORD pid, uintptr_t parent, const std::string& name) {
    auto children = GetChildren(pid, parent);
    for (auto& child : children) {
        // Indirect Name Scan: Ptr -> String
        uintptr_t namePtr = Driver::Read<uintptr_t>(pid, child + Offsets::Instance::Name);
        if (namePtr) {
            std::string s = Driver::ReadRobloxString(pid, namePtr, 0);
            if (s == name) return child;
        }
    }
    return 0;
}

/* ── Public API ──────────────────────────────────────────────────── */

/* ── Performance Caching Structs ─────────────────────────────── */

struct CachedPart {
    uintptr_t ptr;
    uintptr_t primitive; /* Optimization: Cache Primitive to skip 1 read level */
};

struct CachedPlayer {
    uintptr_t ptr;
    std::string name;
    uintptr_t character; /* Current ModelInstance */
    uintptr_t humanoid;  /* Cached Humanoid Instance */
    
    /* Cached Parts (Valid if character != 0) */
    CachedPart rootPart;
    CachedPart head;
    CachedPart lFoot, rFoot, lHand, rHand;
    
    bool hasLimbs;
    bool valid;
    bool isEntity; /* True if found via Workspace scan (not in Players service) */
};

static std::vector<CachedPlayer> g_playerCache;
static DWORD g_lastCacheUpdate = 0;
static DWORD g_lastDebugUpdate = 0;
static bool  g_debugEnabled = true; // Enable debug by default for troubleshooting

/* ── Helper: Get Position from Cached Part ───────────────────── */

static bool GetPartPositionCached(DWORD pid, const CachedPart& part, float outPos[3]) {
    if (!part.primitive) return false;

    float cframe[12] = {};
    if (!Driver::ReadRaw(pid, part.primitive + Offsets::Primitive::Rotation, cframe, sizeof(cframe))) return false;

    outPos[0] = cframe[9];
    outPos[1] = cframe[10];
    outPos[2] = cframe[11];

    return (outPos[0] != 0.0f || outPos[1] != 0.0f || outPos[2] != 0.0f);
}

/* ── Helper: Cache a Part ────────────────────────────────────── */

static CachedPart CachePart(DWORD pid, uintptr_t partPtr) {
    CachedPart cp = { 0, 0 };
    if (partPtr) {
        cp.ptr = partPtr;
        cp.primitive = Driver::Read<uintptr_t>(pid, partPtr + Offsets::BasePart::Primitive);
    }
    return cp;
}

/* ── Public API ──────────────────────────────────────────────── */

bool Roblox::Init() {
    g_pid = FindRobloxPID();
    if (!g_pid) {
        Console::Error("Roblox process not found");
        return false;
    }
    Console::Success("Found Roblox PID: %d", g_pid);

    g_base = Driver::GetModuleBase(g_pid, L"RobloxPlayerBeta.exe");
    if (!g_base) {
        Console::Error("Failed to get Roblox module base");
        return false;
    }
    Console::Success("Roblox base: 0x%llX", g_base);

    g_hwnd = FindRobloxWindow(g_pid);
    if (!g_hwnd) {
        Console::Warn("Roblox window not found yet");
    } else {
        Console::Success("Roblox window found: 0x%p", g_hwnd);
    }

    return true;
}

/* ── Update Logic ────────────────────────────────────────────── */

static std::string g_localPlayerName = "";

void Roblox::Update() {
    if (!g_pid || !g_base) return;

    DWORD now = GetTickCount();
    uintptr_t localPlayer = 0;

    /* Re-find window if needed */
    if (!g_hwnd || !IsWindow(g_hwnd)) {
        g_hwnd = FindRobloxWindow(g_pid);
    }
    if (g_hwnd) {
        RECT r;
        GetClientRect(g_hwnd, &r);
        g_screenW = r.right - r.left;
        g_screenH = r.bottom - r.top;
    }

    /* ── Standard Update Logic ──────────────────────────────────── */
    uintptr_t visualEngine = Driver::Read<uintptr_t>(g_pid, g_base + Offsets::VisualEngine::Pointer);
    if (visualEngine) {
        Driver::ReadRaw(g_pid, visualEngine + Offsets::VisualEngine::ViewMatrix, g_viewMatrix, sizeof(g_viewMatrix));
    }

    uintptr_t fakeDataModel = Driver::Read<uintptr_t>(g_pid, g_base + Offsets::FakeDataModel::Pointer);
    if (fakeDataModel) {
        uintptr_t dataModel = Driver::Read<uintptr_t>(g_pid, fakeDataModel + Offsets::FakeDataModel::RealDataModel);
        if (dataModel) {
            if (dataModel != g_currentDataModel) {
                /* DataModel Changed (Server Switch) - Reset Everything */
                Console::Warn("[Roblox] DataModel mismatch (0x%llX -> 0x%llX). Resetting cache.", g_currentDataModel, dataModel);
                g_currentDataModel = dataModel;
                
                std::lock_guard<std::mutex> lock(g_playerListMutex);
                g_playersService = 0;
                g_workspaceService = 0;
                g_localHumanoid = 0;
                g_lastLocalPlayer = 0;
                g_lastCharacter = 0;
                g_playerCache.clear();
                g_idToName.clear();
                g_localPlayerName = "";
            }

            /* ── Find LocalPlayer ── */
            if (!g_playersService) g_playersService = FindChildByClass(g_pid, dataModel, "Players");
            if (g_playersService) {
                localPlayer = Driver::Read<uintptr_t>(g_pid, g_playersService + Offsets::Player::LocalPlayer);
                if (localPlayer) {
                    if (localPlayer != g_lastLocalPlayer) {
                        g_lastLocalPlayer = localPlayer;
                        g_localHumanoid = 0;
                        g_lastCharacter = 0;
                        g_localPlayerName = "";
                        
                        uintptr_t namePtr = Driver::Read<uintptr_t>(g_pid, localPlayer + Offsets::Instance::Name);
                        if (namePtr) g_localPlayerName = Driver::ReadRobloxString(g_pid, namePtr, 0);
                    }
                    
                    uintptr_t character = Driver::Read<uintptr_t>(g_pid, localPlayer + Offsets::Player::ModelInstance);
                    if (character != g_lastCharacter) {
                        g_lastCharacter = character;
                        g_localHumanoid = 0; 
                    }

                    if (!g_localHumanoid && character) {
                        g_localHumanoid = FindChildByClass(g_pid, character, "Humanoid");
                    }
                }
            }
        }
    }

    /* ── Update Existing Players (High Frequency) ────────────── */
    {
        std::lock_guard<std::mutex> lock(g_playerListMutex); // Thread-Safe Access
        g_players.clear();

        for (auto& cp : g_playerCache) {
        if (!cp.ptr) continue;

        PlayerData pd = {};
        pd.ptr = cp.ptr;
        pd.name = cp.name;
        pd.humanoid = cp.humanoid;

        /* PF Robust Self Check */
        pd.isLocalPlayer = (cp.ptr == localPlayer) || (cp.ptr == g_lastCharacter) || (cp.character == g_lastCharacter);
        
        // As a last resort for custom rig games, if character names match EXACTLY, it's likely us
        if (!pd.isLocalPlayer && !cp.name.empty() && !g_localPlayerName.empty()) {
             if (cp.name == g_localPlayerName) pd.isLocalPlayer = true;
        }
        
        /* 
           Keep LocalPlayer in the list so ESP can find its position for distance calculation.
           ESP loop will skip drawing based on isLocalPlayer flag.
        */
        // if (pd.isLocalPlayer) continue;

        pd.valid = false;

        /* Check Character */
        uintptr_t currentCharacter = 0;
        
        if (cp.isEntity) {
            // For entities, pointer IS the character
            currentCharacter = cp.ptr;
        } else {
            // For players, read Character property
            currentCharacter = Driver::Read<uintptr_t>(g_pid, cp.ptr + Offsets::Player::ModelInstance);
        }
        
        if (currentCharacter != cp.character || (cp.isEntity && !cp.valid)) { // Only update fields if character changed or invalid
             
             if (currentCharacter != cp.character) {
                  // Reset if changed
                  cp.character = currentCharacter;
                  cp.valid = false;
                  cp.hasLimbs = false;
             }

             if (currentCharacter) {
                  /* PF Root Discovery: fall through standard -> custom rig parts */
                  uintptr_t root = FindChildByName(g_pid, currentCharacter, "HumanoidRootPart");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "humanoid_root_part"); // Deadline custom rig
                if (!root) root = FindChildByName(g_pid, currentCharacter, "Torso");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "Head");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "head"); // Deadline
                
                if (!root) root = FindChildByName(g_pid, currentCharacter, "LowerTorso");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "UpperTorso");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "Body");
                if (!root) root = FindChildByName(g_pid, currentCharacter, "Head");
                  
                  uintptr_t head = FindChildByName(g_pid, currentCharacter, "Head");
                  
                  /* Tier 3 fallback: class-based discovery for obfuscated PF rigs */
                  if (!root) {
                      auto charChildren = GetChildren(g_pid, currentCharacter);
                      uintptr_t firstPart = 0;
                      uintptr_t partWithChildren = 0;  // HRP typically has Motor6D joints as children
                      uintptr_t partNoChildren = 0;    // Head typically has 0 children
                      
                      for (auto cc : charChildren) {
                          std::string ccCls = GetRobloxClassName(g_pid, cc);
                          if (ccCls == "Part" || ccCls == "MeshPart") {
                              if (!firstPart) firstPart = cc;
                              auto partCh = GetChildren(g_pid, cc);
                              if (partCh.size() >= 3 && !partWithChildren) {
                                  partWithChildren = cc;  // Likely HumanoidRootPart or Torso (has joints)
                              }
                              if (partCh.size() == 0 && !partNoChildren) {
                                  partNoChildren = cc;    // Likely Head (no children)
                              }
                          }
                      }
                      
                      root = partWithChildren ? partWithChildren : firstPart;
                      if (!head) head = partNoChildren ? partNoChildren : firstPart;
                  }
                  
                  /* Only fully re-cache if root is missing or changed, or first run */
                  if (!cp.valid || cp.rootPart.ptr != root) {
                     cp.rootPart = CachePart(g_pid, root);
                     cp.head = CachePart(g_pid, head ? head : root);

                     /* Scan Limbs (will fail on obfuscated rigs - that's OK, just no skeleton) */
                     auto GetLimb = [&](const char* r15, const char* r6) {
                         uintptr_t p = FindChildByName(g_pid, currentCharacter, r15);
                         if (!p) p = FindChildByName(g_pid, currentCharacter, r6);
                         return CachePart(g_pid, p);
                     };

                     cp.lFoot = GetLimb("LeftFoot", "Left Leg");
                     cp.rFoot = GetLimb("RightFoot", "Right Leg");
                     cp.lHand = GetLimb("LeftHand", "Left Arm");
                     cp.rHand = GetLimb("RightHand", "Right Arm");

                     cp.hasLimbs = (cp.lFoot.ptr && cp.rFoot.ptr);
                     
                     cp.humanoid = FindChildByClass(g_pid, currentCharacter, "Humanoid");
                     cp.valid = (root != 0);
                 }
             }
        }

        if (!cp.character || !cp.valid) continue;

        /* Read Positions directly from Cached Primitives */
        if (GetPartPositionCached(g_pid, cp.rootPart, pd.rootPos)) {
             pd.valid = true;
             
             if (!GetPartPositionCached(g_pid, cp.head, pd.headPos)) {
                 /* Fallback head */
                 memcpy(pd.headPos, pd.rootPos, sizeof(pd.rootPos));
                 pd.headPos[1] += 1.5f;
             }
             
             if (cp.hasLimbs) {
                 pd.hasLimbs = true;
                 GetPartPositionCached(g_pid, cp.lFoot, pd.lFoot);
                 GetPartPositionCached(g_pid, cp.rFoot, pd.rFoot);
                 GetPartPositionCached(g_pid, cp.lHand, pd.lHand);
                 GetPartPositionCached(g_pid, cp.rHand, pd.rHand);
             }

             /* Health Reading */
             if (cp.humanoid) {
                 pd.health = Driver::Read<float>(g_pid, cp.humanoid + Offsets::Humanoid::Health);
                 pd.maxHealth = Driver::Read<float>(g_pid, cp.humanoid + Offsets::Humanoid::MaxHealth);
             } else {
                 /* Custom Health Logic */
                 uintptr_t healthVal = FindChildByName(g_pid, cp.character, "Health");
                 if(!healthVal) healthVal = FindChildByName(g_pid, cp.character, "health");
                 if(!healthVal) healthVal = FindChildByName(g_pid, cp.character, "hp");
                 
                 if (healthVal) {
                     // Read Value from 0xD0
                     float h = Driver::Read<float>(g_pid, healthVal + Offsets::Misc::Value); // Assuming float, technically might be int/double
                     // If it reads weird, we might need Double check. But float is safe start.
                     pd.health = h;
                     pd.maxHealth = 100; // Hard to find MaxHealth without Humanoid
                 } else {
                     pd.health = 100; pd.maxHealth = 100;
                 }
             }
             
             g_players.push_back(pd);
        }
    }
}
}

/* ── Multithreaded Scanner ───────────────────────────── */

void ScannerLoop() {
    Console::Log("[Scanner] Thread Started.");
    while (g_scannerRunning) {
        if (!g_pid || !g_base) {
            Sleep(500); 
            continue;
        }

        DWORD now = GetTickCount();

        /* ── Service Validity Check (1000ms) ────────── */
        static DWORD lastServiceCheck = 0;
        if (now - lastServiceCheck > 1000) {
            lastServiceCheck = now;
            
            bool servicesInvalid = false;
            if (g_playersService && GetRobloxClassName(g_pid, g_playersService) != "Players") servicesInvalid = true;
            if (g_workspaceService && GetRobloxClassName(g_pid, g_workspaceService) != "Workspace") servicesInvalid = true;

            if (servicesInvalid) {
                Console::Warn("[Scanner] Services Invalidated - Resetting pointers.");
                std::lock_guard<std::mutex> lock(g_playerListMutex);
                g_playersService = 0;
                g_workspaceService = 0;
                g_playerCache.clear();
                g_idToName.clear();
            }
        }
    
        /* ── Update Debug Strings ────────────────────────────────── */
        // Debug inspection removed to prevent lag spikes

        /* ── Low Frequency: Workspace Entities (250ms) ───────────── */
        if (now - g_lastEntityUpdate > 250) {
            g_lastEntityUpdate = now;

            if (!g_workspaceService && g_currentDataModel) {
                g_workspaceService = Driver::Read<uintptr_t>(g_pid, g_currentDataModel + Offsets::DataModel::Workspace);
                if (g_workspaceService) {
                    Console::Success("[Scanner] Workspace found: 0x%llX", g_workspaceService);
                }
            }
            
            if (g_workspaceService) {
                /* 1. Snapshot ALL known addresses (ptr + character) to prevent duplicates */
                std::vector<uintptr_t> snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_playerListMutex);
                    snapshot.reserve(g_playerCache.size() * 2);
                    for(const auto& p : g_playerCache) {
                        snapshot.push_back(p.ptr);
                        if (p.character && p.character != p.ptr)
                            snapshot.push_back(p.character);
                    }
                }

                /* 2. Scan for NEW entities */
                std::vector<CachedPlayer> newEntities;
                size_t totalCandidates = 0;

                auto ScanRecursive = [&](auto&& self, uintptr_t folder, int depth, bool isTargetFolder) -> void {
                    if (depth > 10 || totalCandidates > 100000) return; // Scale for PF Maps
                    auto children = GetChildren(g_pid, folder);
                    
                    for (auto child : children) {
                         if (totalCandidates > 100000) return;
                         
                         uintptr_t namePtr = Driver::Read<uintptr_t>(g_pid, child + Offsets::Instance::Name);
                         std::string n = (namePtr) ? Driver::ReadRobloxString(g_pid, namePtr, 0) : "Unnamed";
                         std::string cls = GetRobloxClassName(g_pid, child);

                         /* Aggressive Blacklist (Skip map/effect geometry) */
                         if (!isTargetFolder && depth < 4) {
                             if (n == "Camera" || n == "Terrain" || n == "Baseplate" || 
                                 n == "Debris" || n == "RobloxReplicatedStorage" || 
                                 n == "Clouds" || n == "SoundService" || n == "Lighting" || 
                                 n == "CoreGui" || n == "Chat" || n == "Geometry" || 
                                 n == "Map" || n == "Scenery" || n == "ScriptContext" || 
                                 n == "Environment" || n == "Level" || n == "Static" || 
                                 n == "Props" || n == "Vegetation" || n == "Roads" || 
                                 n == "Buildings" || n == "Bricks" || n == "Floor" || n == "Wall" ||
                                 /* PF-specific: skip effect/weapon/spawn containers */
                                 n == "Misc" || n == "GunDrop" || n == "Blood" || 
                                 n == "Bullets" || n == "DeadBody" || n == "Roots" ||
                                 n == "GameModeProps" || n == "MapParts" || n == "Spawns" ||
                                 n == "Sound") 
                                 continue;
                         }

                         if (cls == "Model") {
                             /* === Workspace Rig Detection (Tier 3 ONLY) ===
                                Real players are tracked by the Players service.
                                NPCs have identical structure (HRP, Head, Torso) so
                                name-based checks CANNOT distinguish them from players.
                                We ONLY use the class-based heuristic for PF obfuscated rigs. */
                             
                             /* Skip known non-player entities by name UNLESS in target folder */
                             if (!isTargetFolder) {
                                 if (n.find("deadbody") != std::string::npos ||
                                     n.find("DeadBody") != std::string::npos ||
                                     n.find("Dummy") != std::string::npos ||
                                     n.find("NPC") != std::string::npos ||
                                     n.find("Corpse") != std::string::npos) continue;
                             }
                             
                             uintptr_t humanoid = FindChildByClass(g_pid, child, "Humanoid");
                             bool isPotentialRig = false;
                             
                             /* Tier 3: Class-based heuristic (PF obfuscated names)
                                Characters: 6-60 children, 5+ Part/MeshPart,
                                structural signature: root-like (has joints) + limb-like (no children).
                                MUST HAVE A HUMANOID to be a character (filters props/vests). */
                             if (humanoid) {
                                 if (isTargetFolder) {
                                     // Whitelisted folder -> Relax strict checks
                                     isPotentialRig = true;
                                 } else {
                                     // Strict checks for random models
                                     auto modelChildren = GetChildren(g_pid, child);
                                     size_t totalC = modelChildren.size();
                                     if (totalC >= 6 && totalC <= 60) {
                                         int partCount = 0;
                                         int partsWithChildren = 0;
                                         int partsNoChildren = 0;
                                         for (auto mc : modelChildren) {
                                             std::string mcCls = GetRobloxClassName(g_pid, mc);
                                             if (mcCls == "Part" || mcCls == "MeshPart") {
                                                 partCount++;
                                                 auto partCh = GetChildren(g_pid, mc);
                                                 if (partCh.size() >= 3) partsWithChildren++;
                                                 else if (partCh.size() == 0) partsNoChildren++;
                                             }
                                          }
                                      }
                                  }
                              }

                              /* Whitelisted folder -> Accept ANY model regardless of Humanoid */
                              if (isTargetFolder) {
                                  isPotentialRig = true;
                              }

                             if (isPotentialRig) {
                                 /* Check against snapshot AND already-found entities */
                                 bool exists = false;
                                 for (uintptr_t s : snapshot) if (s == child) { exists = true; break; }
                                 if (!exists) {
                                     for (const auto& ne : newEntities) if (ne.ptr == child) { exists = true; break; }
                                 }

                                 if (!exists) {
                                     auto rigChildren = GetChildren(g_pid, child);
                                     if (rigChildren.size() > 200) continue; 

                                     CachedPlayer newP = {};
                                     newP.ptr = child; 
                                     newP.character = child;
                                     newP.humanoid = humanoid;
                                     newP.isEntity = true; 
                                     newP.name = n;
                                     Console::Success("[Scanner] Entity Found: '%s' (In Target: %d)", n.c_str(), isTargetFolder);
                                     
                                     // ID Resolution
                                     if (!newP.name.empty() && isdigit(newP.name[0])) {
                                          try {
                                              long long id = std::stoll(newP.name);
                                              {
                                                  std::lock_guard<std::mutex> lock(g_playerListMutex);
                                                  if (g_idToName.count(id)) newP.name = g_idToName[id];
                                              }
                                          } catch(...) {}
                                     }
                                     
                                     newEntities.push_back(newP);
                                     snapshot.push_back(child);
                                 }
                             }
                             /* Do NOT recurse into Models - only Folders contain player characters.
                                Recursing into Models finds NPCs inside map geometry. */
                             totalCandidates++;
                         } 
                         else if (cls == "Folder") {
                             // Check for whitelist folders
                             bool nextIsTarget = isTargetFolder || (n == "characters" || n == "Players" || n == "Units");
                             self(self, child, depth + 1, nextIsTarget);
                         }
                    }
                };

                // Initial Call
                ScanRecursive(ScanRecursive, g_workspaceService, 0, false);

                /* Periodic Heartbeat Log */
                static DWORD lastHeartbeat = 0;
                if (now - lastHeartbeat > 5000) {
                    lastHeartbeat = now;
                    size_t cacheCount = 0;
                    { std::lock_guard<std::mutex> lock(g_playerListMutex); cacheCount = g_playerCache.size(); }
                    Console::Log("[Scanner] Cycle complete: %d items scanned, %d in cache, %d new found.", totalCandidates, cacheCount, newEntities.size());
                }

                /* 3. Merge new entities (check both ptr AND character to prevent duplicates) */
                if (!newEntities.empty()) {
                    std::lock_guard<std::mutex> lock(g_playerListMutex);
                    for(const auto& p : newEntities) {
                        bool exists = false;
                        for(const auto& cp : g_playerCache) {
                            if(cp.ptr == p.ptr) { exists = true; break; }
                            // Also check if this entity's character matches an existing player's character
                            if(cp.character && cp.character == p.character) { exists = true; break; }
                        }
                        if(!exists) g_playerCache.push_back(p);
                    }
                }
            }
        }

        /* ── Update Player Data (Standard Players) ── */
        static DWORD lastPlayerCacheUpdate = 0;
        if (now - lastPlayerCacheUpdate > 200) {
            lastPlayerCacheUpdate = now;
            
             if (!g_playersService && g_currentDataModel) g_playersService = FindChildByClass(g_pid, g_currentDataModel, "Players");
             
             if (g_playersService) {
                std::vector<uintptr_t> playerChildren = GetChildren(g_pid, g_playersService);

                /* Remove Invalid Checks (Needs Lock) */
                {
                    std::lock_guard<std::mutex> lock(g_playerListMutex);
                    for (auto it = g_playerCache.begin(); it != g_playerCache.end();) {
                        if (!it->isEntity) { 
                            // Players service: remove if player left
                            bool found = false;
                            for (auto child : playerChildren) {
                                if (child == it->ptr) { found = true; break; }
                            }
                            if (!found) {
                                it = g_playerCache.erase(it);
                                continue;
                            }
                        } else {
                            // Workspace entities: remove if Model is destroyed (0 children)
                            auto entChildren = GetChildren(g_pid, it->ptr);
                            if (entChildren.empty()) {
                                it = g_playerCache.erase(it);
                                continue;
                            }
                        }
                        ++it;
                    }
                }

                /* Add New Players */
                for (auto child : playerChildren) {
                     // We can do classname check without lock
                     if (GetRobloxClassName(g_pid, child) == "Player") {
                         bool known = false;
                         {
                             std::lock_guard<std::mutex> lock(g_playerListMutex);
                             for (const auto& cp : g_playerCache) if (cp.ptr == child) { known = true; break; }
                         }

                         if (!known) {
                             uintptr_t namePtr = Driver::Read<uintptr_t>(g_pid, child + Offsets::Instance::Name);
                             std::string pName = (namePtr) ? Driver::ReadRobloxString(g_pid, namePtr, 0) : "Unknown";
                             long long userId = Driver::Read<long long>(g_pid, child + Offsets::Player::UserId);
                             
                             // Update global map (needs lock? Map is only used here and in recursive which is same thread)
                             // Actually map is read in recursive which is same thread. So no lock needed for map.
                             if (userId > 0 && !pName.empty()) {
                                 std::lock_guard<std::mutex> lock(g_playerListMutex);
                                 g_idToName[userId] = pName;
                             }

                             CachedPlayer newP = {};
                             newP.ptr = child;
                             newP.isEntity = false;
                             newP.name = pName;
                             
                             std::lock_guard<std::mutex> lock(g_playerListMutex);
                             g_playerCache.push_back(newP);
                         }
                     }
                }
             }
        }
        
        Sleep(50); 
    }
}

void Roblox::StartScanner() {
    if (g_scannerRunning) return;
    g_scannerRunning = true;
    g_scannerThread = std::thread(ScannerLoop);
    g_scannerThread.detach(); // Detach to run independently
}

void Roblox::StopScanner() {
    g_scannerRunning = false;
    // Thread will exit on next loop, detached
}


DWORD Roblox::GetPID() { return g_pid; }
uintptr_t Roblox::GetBase() { return g_base; }
const float* Roblox::GetViewMatrix() { return g_viewMatrix; }
const std::vector<PlayerData>& Roblox::GetPlayers() { 
    // Mutex should be here but for read-heavy ESP it might flicker.
    // For now returning the vector is safe-ish if we don't clear/resize during read.
    // But better to return a COPY if possible or use mutex.
    // Let's rely on atomic/fast updates for now to avoid locking render thread.
    return g_players; 
}
int Roblox::GetScreenWidth() { return g_screenW; }
int Roblox::GetScreenHeight() { return g_screenH; }
HWND Roblox::GetWindow() { return g_hwnd; }
