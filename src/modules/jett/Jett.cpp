// Jett add-on modules: shared config state, keybinds, per-frame/per-tick registration.
#include "modules/jett/Internal.h"

#include <Windows.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "baritone/Baritone.h"
#include "baritone/process/PathingControlManager.h"
#include "baritone/process/Process.h"
#include "core/Bot.h"
#include "core/Chat.h"
#include "core/Log.h"
#include "platform/PathRenderer.h"
#include "sdk/Game.h"

namespace jett {

namespace {

std::mutex gConfigMutex;
std::shared_ptr<const Config> gPublished = std::make_shared<const Config>();
std::optional<Config> gPending;
std::atomic<uint64_t> gVersion{1};

Config gLastSeen;
bool gLastSeenInit = false;

std::mutex gStatusMutex;
std::string gStatus = "Idle";

std::atomic<uint64_t> gSuppressUntil{0};
std::unordered_map<int, bool> gWasDown;

// Caller holds gConfigMutex.
void publishLocked(Config cfg) {
    if (gPublished && *gPublished == cfg) return;
    gPublished = std::make_shared<const Config>(std::move(cfg));
    gVersion.fetch_add(1, std::memory_order_release);
}

// Game thread: write pending GUI/keybind changes into baritone::Settings and save settings.txt.
void applyPending() {
    std::optional<Config> pending;
    {
        std::lock_guard lock(gConfigMutex);
        if (!gPending) return;
        pending.swap(gPending);
    }
    applySettings(*pending);
    Bot::get().saveSettings();
    Config confirmed = readSettings();
    {
        std::lock_guard lock(gConfigMutex);
        publishLocked(confirmed);
    }
    gLastSeen = std::move(confirmed);
    gLastSeenInit = true;
}

// Game thread: pick up changes made through #set or the upstream control panel.
void syncFromSettings() {
    Config now = readSettings();
    if (gLastSeenInit && now == gLastSeen) return;
    gLastSeen = now;
    gLastSeenInit = true;
    std::lock_guard lock(gConfigMutex);
    publishLocked(std::move(now));
}

bool keyDown(int vk) { return vk > 0 && vk < 256 && (GetAsyncKeyState(vk) & 0x8000) != 0; }

void pollKeys() {
    const auto cfg = currentConfig();
    const int keys[4] = {cfg->guiKey, cfg->blockEspKey, cfg->xrayKey, cfg->pearlEspKey};
    bool down[4] = {false, false, false, false};
    for (int i = 0; i < 4; ++i) down[i] = keyDown(keys[i]);
    const bool suppressed = GetTickCount64() < gSuppressUntil.load(std::memory_order_relaxed);
    bool edge[4] = {false, false, false, false};
    for (int i = 0; i < 4; ++i) {
        const auto it = gWasDown.find(keys[i]);
        const bool was = it != gWasDown.end() && it->second;
        edge[i] = !suppressed && down[i] && !was;
        gWasDown[keys[i]] = down[i];
    }
    if (suppressed) return;

    if (gui::isOpen()) {
        if (edge[0]) gui::setOpen(false);
        return;  // no module hotkeys while the GUI has the keyboard
    }
    if (edge[0]) {
        gui::setOpen(true);
        return;
    }
    if (edge[1]) {
        Config next = *currentConfig();
        const bool on = !next.blockEsp;
        next.blockEsp = on;
        pushConfig(next);
        applyPending();
        chat::info(on ? "Block ESP enabled" : "Block ESP disabled");
    }
    if (edge[2]) {
        Config next = *currentConfig();
        const bool on = !next.xray;
        next.xray = on;
        pushConfig(next);
        applyPending();
        chat::info(on ? "Xray enabled" : "Xray disabled");
    }
    if (edge[3]) {
        Config next = *currentConfig();
        const bool on = !next.pearlEsp;
        next.pearlEsp = on;
        pushConfig(next);
        applyPending();
        chat::info(on ? "Pearl ESP enabled" : "Pearl ESP disabled");
    }
}

}  // namespace

std::shared_ptr<const Config> currentConfig() {
    std::lock_guard lock(gConfigMutex);
    return gPublished;
}

void pushConfig(Config cfg) {
    std::lock_guard lock(gConfigMutex);
    gPending = cfg;
    publishLocked(std::move(cfg));
}

uint64_t configVersion() { return gVersion.load(std::memory_order_acquire); }

std::string statusText() {
    std::lock_guard lock(gStatusMutex);
    return gStatus;
}

void setStatus(std::string text) {
    std::lock_guard lock(gStatusMutex);
    gStatus = std::move(text);
}

void suppressKeys(uint32_t milliseconds) {
    gSuppressUntil.store(GetTickCount64() + milliseconds, std::memory_order_relaxed);
}

std::string keyName(int vk) {
    switch (vk) {
        case 0: return "None";
        case VK_BACK: return "Backspace";
        case VK_TAB: return "Tab";
        case VK_RETURN: return "Enter";
        case VK_ESCAPE: return "Esc";
        case VK_SPACE: return "Space";
        case VK_PRIOR: return "Page Up";
        case VK_NEXT: return "Page Down";
        case VK_END: return "End";
        case VK_HOME: return "Home";
        case VK_INSERT: return "Insert";
        case VK_DELETE: return "Delete";
        case VK_SHIFT: return "Shift";
        case VK_LSHIFT: return "Left Shift";
        case VK_RSHIFT: return "Right Shift";
        case VK_CONTROL: return "Ctrl";
        case VK_LCONTROL: return "Left Ctrl";
        case VK_RCONTROL: return "Right Ctrl";
        case VK_MENU: return "Alt";
        case VK_LMENU: return "Left Alt";
        case VK_RMENU: return "Right Alt";
        case VK_CAPITAL: return "Caps Lock";
        case VK_NUMLOCK: return "Num Lock";
        case VK_SCROLL: return "Scroll Lock";
        case VK_OEM_1: return ";";
        case VK_OEM_PLUS: return "=";
        case VK_OEM_COMMA: return ",";
        case VK_OEM_MINUS: return "-";
        case VK_OEM_PERIOD: return ".";
        case VK_OEM_2: return "/";
        case VK_OEM_3: return "`";
        case VK_OEM_4: return "[";
        case VK_OEM_5: return "\\";
        case VK_OEM_6: return "]";
        case VK_OEM_7: return "'";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, static_cast<char>(vk));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num " + std::to_string(vk - VK_NUMPAD0);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "VK 0x%02X", static_cast<unsigned>(vk));
    return buf;
}

void init() {
    const Config initial = readSettings();
    {
        std::lock_guard lock(gConfigMutex);
        gPublished = std::make_shared<const Config>(initial);
        gPending.reset();
        gVersion.fetch_add(1, std::memory_order_release);
    }
    gLastSeen = initial;
    gLastSeenInit = true;
    setStatus("Idle");
    gui::start();
    logger::info("Jett modules loaded: Block ESP, Xray, Ender Pearl ESP, click GUI (keys can be changed in the GUI)");
}

void shutdown() {
    gui::stop();
    std::lock_guard lock(gConfigMutex);
    gPending.reset();
}

void onFrame() {
    applyPending();
    syncFromSettings();

    // Release the mouse while the click GUI is open; restore the game's grabbed state on close.
    static bool wasOpen = false;
    static bool savedGrab = false;
    const bool open = gui::isOpen();
    if (auto* client = sdk::ClientInstance::get(); client && client->minecraftGame()) {
        bool& grabbed = client->cursorGrabbedFlag();
        if (open) {
            if (!wasOpen) savedGrab = grabbed;
            grabbed = false;
        } else if (wasOpen) {
            grabbed = savedGrab;
        }
        wasOpen = open;
    }

    pollKeys();
}

void onTick() {
    // Publish the upstream Auto Mine / pathing status for the module list (every tick; cheap).
    auto& bot = Bot::get();
    auto* process = bot.baritone().control().mostRecentInControl();
    std::string status = process ? process->displayName() : std::string("Idle");
    if (status.empty()) status = "Idle";
    setStatus(std::move(status));
    tickEsp();
}

void render(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen) { renderEsp(renderer, screen); }

}  // namespace jett
