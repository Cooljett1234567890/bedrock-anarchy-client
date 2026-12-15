// Click GUI for the Jett modules. An in-process Win32 window (no external process, no
// ImGui dependency) with its own message thread. Every edit goes straight through
// jett::pushConfig, which the game thread writes to baritone::Settings + settings.txt.
#include "modules/jett/Internal.h"

#include <Windows.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/Log.h"

namespace jett::gui {

namespace {

constexpr UINT WM_APP_OPEN = WM_APP + 17;
constexpr UINT_PTR kTimerId = 1;

enum class Target { Containers = 0, Shulkers = 1, Budding = 2, Custom = 3, Xray = 4 };
constexpr int kTargetCount = 5;
const wchar_t* const kTargetLabels[kTargetCount] = {L"Containers", L"Shulkers", L"Budding", L"Custom", L"Xray"};
const char* const kTargetIds[kTargetCount] = {"containers", "shulkers", "budding", "custom", "xray"};

enum class Kind { Toggle, Slider, ColorSwatch, Rebind, PickerTarget, PageRow, Block, Search, SeedField, SeedApply };

struct Widget {
    Kind kind;
    RECT rect;
    std::string key;
    int minValue = 0;
    int maxValue = 0;
    std::string text;  // block name for Block widgets
};

struct WindowState {
    HWND hwnd = nullptr;
    HWND gameHwnd = nullptr;
    HINSTANCE hinst = nullptr;
    HDC memDC = nullptr;
    HBITMAP memBmp = nullptr;
    int bmpW = 0, bmpH = 0;
    UINT dpi = 96;
    HFONT fontTitle = nullptr, fontH2 = nullptr, fontBody = nullptr, fontBold = nullptr, fontSmall = nullptr;

    int page = 0;  // 0 Block ESP, 1 Xray, 2 Pearl ESP, 3 Keybinds
    Target picker = Target::Containers;
    std::string search;
    bool searchFocused = false;
    std::string seedText;
    bool seedFocused = false;
    bool seedFresh = false;  // first keystroke replaces the whole field
    int scroll = 0;
    RECT pickerListRect{};
    std::string capturedFor;
    std::string activeSlider;
    std::string expandedColor;
    std::vector<Widget> widgets;
    std::vector<std::string> extraBlocks;  // custom names added from the search box
    uint64_t seenVersion = 0;
    std::string seenStatus;
};

WindowState g;
std::atomic<bool> gOpen{false};
std::atomic<bool> gStopping{false};
std::atomic<HWND> gHwnd{nullptr};
std::thread gThread;
std::mutex gReadyMutex;
std::condition_variable gReadyCv;
bool gCreateDone = false;

// ---- palette ---------------------------------------------------------------------------

const COLORREF C_bg = RGB(17, 19, 24);
const COLORREF C_top = RGB(13, 15, 20);
const COLORREF C_side = RGB(22, 25, 32);
const COLORREF C_panel = RGB(27, 31, 39);
const COLORREF C_card = RGB(33, 38, 48);
const COLORREF C_cardHi = RGB(42, 49, 63);
const COLORREF C_input = RGB(14, 16, 21);
const COLORREF C_border = RGB(50, 57, 72);
const COLORREF C_text = RGB(232, 236, 244);
const COLORREF C_muted = RGB(139, 148, 166);
const COLORREF C_accent = RGB(77, 163, 255);
const COLORREF C_green = RGB(61, 220, 151);
const COLORREF C_track = RGB(56, 63, 79);

int px(int v) { return MulDiv(v, static_cast<int>(g.dpi), 96); }

std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
COLORREF toColorRef(const Rgb& c) { return RGB(c.r, c.g, c.b); }

void fill(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void fillRound(HDC dc, RECT r, int radius, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ oldB = SelectObject(dc, b);
    HGDIOBJ oldP = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldP);
    SelectObject(dc, oldB);
    DeleteObject(pen);
    DeleteObject(b);
}

void strokeRound(HDC dc, RECT r, int radius, COLORREF c, int thickness) {
    HPEN pen = CreatePen(PS_SOLID, thickness, c);
    HGDIOBJ oldB = SelectObject(dc, GetStockObject(NULL_BRUSH));
    HGDIOBJ oldP = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldP);
    SelectObject(dc, oldB);
    DeleteObject(pen);
}

void text(HDC dc, const std::wstring& s, RECT r, COLORREF color, HFONT font,
          UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    if (!font) return;
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

void addWidget(Kind kind, RECT r, std::string key, int lo = 0, int hi = 0, std::string label = {}) {
    g.widgets.push_back({kind, r, std::move(key), lo, hi, std::move(label)});
}

// ---- config field helpers --------------------------------------------------------------

std::vector<std::string>& listFor(Config& c, Target t) {
    switch (t) {
        case Target::Containers: return c.espContainersBlocks;
        case Target::Shulkers: return c.espShulkerBlocks;
        case Target::Budding: return c.espBuddingBlocks;
        case Target::Custom: return c.espCustomBlocks;
        case Target::Xray: return c.xrayBlocks;
    }
    return c.espContainersBlocks;
}

const std::vector<std::string>& listFor(const Config& c, Target t) { return listFor(const_cast<Config&>(c), t); }

bool containsBlock(const std::vector<std::string>& list, const std::string& name) {
    return std::ranges::find(list, name) != list.end();
}

Rgb* colorField(Config& c, const std::string& id) {
    if (id == "containers") return &c.espContainersColor;
    if (id == "shulkers") return &c.espShulkersColor;
    if (id == "budding") return &c.espBuddingColor;
    if (id == "custom") return &c.espCustomColor;
    if (id == "water") return &c.espWaterColor;
    if (id == "pearl") return &c.pearlColor;
    return nullptr;
}

bool* toggleField(Config& c, const std::string& key) {
    if (key == "seedMode") return &c.seedMode;
    if (key == "blockEsp") return &c.blockEsp;
    if (key == "xray") return &c.xray;
    if (key == "pearlEsp") return &c.pearlEsp;
    if (key == "espContainers") return &c.espContainers;
    if (key == "espShulkers") return &c.espShulkers;
    if (key == "espBudding") return &c.espBudding;
    if (key == "espCustom") return &c.espCustom;
    if (key == "espWater") return &c.espWater;
    if (key == "waterUnderground") return &c.espWaterUndergroundOnly;
    return nullptr;
}

int* keyField(Config& c, const std::string& key) {
    if (key == "key.blockEsp") return &c.blockEspKey;
    if (key == "key.xray") return &c.xrayKey;
    if (key == "key.pearlEsp") return &c.pearlEspKey;
    if (key == "key.gui") return &c.guiKey;
    return nullptr;
}

bool setSlider(Config& c, const std::string& key, int v) {
    auto set = [&](int& field, int lo, int hi) {
        field = std::clamp(v, lo, hi);
        return true;
    };
    if (key == "blockEsp.max") return set(c.blockEspMaxDistance, 16, 256);
    if (key == "xray.max") return set(c.xrayMaxDistance, 16, 256);
    if (key == "pearl.max") return set(c.pearlMaxDistance, 8, 256);
    if (key == "cat.containers.max") return set(c.espContainersMaxDistance, 8, 256);
    if (key == "cat.shulkers.max") return set(c.espShulkersMaxDistance, 8, 256);
    if (key == "cat.budding.max") return set(c.espBuddingMaxDistance, 8, 256);
    if (key == "cat.custom.max") return set(c.espCustomMaxDistance, 8, 256);
    if (key == "cat.water.max") return set(c.espWaterMaxDistance, 8, 256);
    if (key == "water.minY") return set(c.espWaterMinY, -64, 320);
    if (key == "water.maxY") return set(c.espWaterMaxY, -64, 320);
    if (key == "water.maxBody") return set(c.espWaterMaxBody, 1, 128);
    if (key.starts_with("color.")) {
        const auto dot = key.rfind('.');
        if (dot == std::string::npos || dot <= 6 || dot + 1 >= key.size()) return false;
        Rgb* rgb = colorField(c, key.substr(6, dot - 6));
        if (!rgb) return false;
        const int value = std::clamp(v, 0, 255);
        switch (key[dot + 1]) {
            case 'r': rgb->r = value; return true;
            case 'g': rgb->g = value; return true;
            case 'b': rgb->b = value; return true;
            default: return false;
        }
    }
    return false;
}

int sliderValue(const Config& c, const std::string& key) {
    if (key == "blockEsp.max") return c.blockEspMaxDistance;
    if (key == "xray.max") return c.xrayMaxDistance;
    if (key == "pearl.max") return c.pearlMaxDistance;
    if (key == "cat.containers.max") return c.espContainersMaxDistance;
    if (key == "cat.shulkers.max") return c.espShulkersMaxDistance;
    if (key == "cat.budding.max") return c.espBuddingMaxDistance;
    if (key == "cat.custom.max") return c.espCustomMaxDistance;
    if (key == "cat.water.max") return c.espWaterMaxDistance;
    if (key == "water.minY") return c.espWaterMinY;
    if (key == "water.maxY") return c.espWaterMaxY;
    if (key == "water.maxBody") return c.espWaterMaxBody;
    if (key.starts_with("color.")) {
        const auto dot = key.rfind('.');
        if (dot == std::string::npos || dot <= 6 || dot + 1 >= key.size()) return 0;
        Config copy = c;
        const Rgb* rgb = colorField(copy, key.substr(6, dot - 6));
        if (!rgb) return 0;
        switch (key[dot + 1]) {
            case 'r': return rgb->r;
            case 'g': return rgb->g;
            case 'b': return rgb->b;
            default: return 0;
        }
    }
    return 0;
}

// ---- drawing helpers -------------------------------------------------------------------

void drawToggle(HDC dc, RECT r, bool on) {
    const int radius = (r.bottom - r.top) / 2;
    fillRound(dc, r, radius, on ? C_accent : C_track);
    const int knob = (r.bottom - r.top) - px(4);
    const int kx = on ? r.right - px(2) - knob : r.left + px(2);
    RECT kr{kx, r.top + px(2), kx + knob, r.top + px(2) + knob};
    fillRound(dc, kr, knob / 2, on ? RGB(255, 255, 255) : RGB(170, 178, 194));
}

void drawSlider(HDC dc, RECT r, const std::string& key, int value, int lo, int hi, bool active) {
    const int cy = (r.top + r.bottom) / 2;
    const int trackH = px(5);
    const double t = hi > lo ? std::clamp((static_cast<double>(value) - lo) / (hi - lo), 0.0, 1.0) : 0.0;
    RECT track{r.left, cy - trackH / 2, r.right, cy + trackH / 2};
    fillRound(dc, track, trackH / 2 + 1, C_track);
    const int fillRight = r.left + static_cast<int>(t * (r.right - r.left));
    if (fillRight > r.left) {
        RECT done{r.left, cy - trackH / 2, fillRight, cy + trackH / 2};
        fillRound(dc, done, trackH / 2 + 1, C_accent);
    }
    const int thumb = px(7);
    RECT tr{fillRight - thumb, cy - thumb, fillRight + thumb, cy + thumb};
    fillRound(dc, tr, thumb, active ? RGB(255, 255, 255) : RGB(225, 232, 245));
    RECT hit{r.left - px(4), r.top - px(4), r.right + px(4), r.bottom + px(4)};
    addWidget(Kind::Slider, hit, key, lo, hi);
}

void drawColorSwatch(HDC dc, RECT r, const std::string& key, const Rgb& color, bool expanded) {
    fillRound(dc, r, px(4), toColorRef(color));
    strokeRound(dc, r, px(4), expanded ? C_accent : C_border, expanded ? px(2) : 1);
    addWidget(Kind::ColorSwatch, r, key);
}

void drawButton(HDC dc, RECT r, const std::string& key, const std::wstring& label, bool highlight = false) {
    fillRound(dc, r, px(6), highlight ? C_accent : C_cardHi);
    strokeRound(dc, r, px(6), highlight ? C_accent : C_border, 1);
    text(dc, label, r, C_text, g.fontBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addWidget(Kind::Rebind, r, key);
}

void drawKeyCap(HDC dc, RECT r, const std::wstring& label) {
    fillRound(dc, r, px(6), C_cardHi);
    strokeRound(dc, r, px(6), C_border, 1);
    text(dc, label, r, C_text, g.fontBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

// ---- block catalogue -------------------------------------------------------------------

const char* const kBuiltinBlocks[] = {
    "minecraft:chest", "minecraft:trapped_chest", "minecraft:ender_chest", "minecraft:barrel", "minecraft:shulker_box",
    "minecraft:undyed_shulker_box", "minecraft:hopper", "minecraft:dispenser", "minecraft:dropper", "minecraft:furnace",
    "minecraft:lit_furnace", "minecraft:blast_furnace", "minecraft:smoker", "minecraft:brewing_stand",
    "minecraft:enchanting_table", "minecraft:anvil", "minecraft:crafting_table", "minecraft:cartography_table",
    "minecraft:fletching_table", "minecraft:smithing_table", "minecraft:loom", "minecraft:stonecutter_block",
    "minecraft:grindstone", "minecraft:lectern", "minecraft:composter", "minecraft:cauldron", "minecraft:beacon",
    "minecraft:spawner", "minecraft:mob_spawner", "minecraft:trial_spawner", "minecraft:vault", "minecraft:budding_amethyst",
    "minecraft:amethyst_block", "minecraft:amethyst_cluster", "minecraft:large_amethyst_bud", "minecraft:medium_amethyst_bud",
    "minecraft:small_amethyst_bud", "minecraft:diamond_ore", "minecraft:deepslate_diamond_ore", "minecraft:emerald_ore",
    "minecraft:deepslate_emerald_ore", "minecraft:gold_ore", "minecraft:deepslate_gold_ore", "minecraft:iron_ore",
    "minecraft:deepslate_iron_ore", "minecraft:coal_ore", "minecraft:deepslate_coal_ore", "minecraft:lapis_ore",
    "minecraft:deepslate_lapis_ore", "minecraft:redstone_ore", "minecraft:lit_redstone_ore", "minecraft:deepslate_redstone_ore",
    "minecraft:lit_deepslate_redstone_ore", "minecraft:copper_ore", "minecraft:deepslate_copper_ore", "minecraft:quartz_ore",
    "minecraft:nether_gold_ore", "minecraft:ancient_debris", "minecraft:netherite_block", "minecraft:diamond_block",
    "minecraft:emerald_block", "minecraft:gold_block", "minecraft:iron_block", "minecraft:lapis_block",
    "minecraft:redstone_block", "minecraft:coal_block", "minecraft:copper_block", "minecraft:raw_iron_block",
    "minecraft:raw_gold_block", "minecraft:raw_copper_block", "minecraft:quartz_block", "minecraft:debris",
    "minecraft:water", "minecraft:flowing_water", "minecraft:lava", "minecraft:flowing_lava", "minecraft:bedrock",
    "minecraft:obsidian", "minecraft:crying_obsidian", "minecraft:stone", "minecraft:deepslate", "minecraft:cobblestone",
    "minecraft:cobbled_deepslate", "minecraft:dirt", "minecraft:grass_block", "minecraft:sand", "minecraft:gravel",
    "minecraft:clay", "minecraft:granite", "minecraft:diorite", "minecraft:andesite", "minecraft:tuff", "minecraft:calcite",
    "minecraft:basalt", "minecraft:blackstone", "minecraft:netherrack", "minecraft:soul_sand", "minecraft:soul_soil",
    "minecraft:end_stone", "minecraft:nether_brick", "minecraft:prismarine", "minecraft:sponge",
    "minecraft:sculk", "minecraft:sculk_catalyst", "minecraft:sculk_shrieker", "minecraft:sculk_sensor",
    "minecraft:oak_log", "minecraft:spruce_log", "minecraft:birch_log", "minecraft:jungle_log", "minecraft:acacia_log",
    "minecraft:dark_oak_log", "minecraft:mangrove_log", "minecraft:cherry_log", "minecraft:pale_oak_log",
    "minecraft:oak_planks", "minecraft:spruce_planks", "minecraft:birch_planks", "minecraft:oak_leaves",
    "minecraft:glass", "minecraft:glass_pane", "minecraft:ice", "minecraft:packed_ice", "minecraft:blue_ice",
    "minecraft:snow_layer", "minecraft:snow", "minecraft:torch", "minecraft:soul_torch", "minecraft:redstone_torch",
    "minecraft:lantern", "minecraft:soul_lantern", "minecraft:glowstone", "minecraft:sea_lantern", "minecraft:shroomlight",
    "minecraft:redstone_wire", "minecraft:redstone_block", "minecraft:repeater", "minecraft:comparator", "minecraft:lever",
    "minecraft:piston", "minecraft:sticky_piston", "minecraft:observer", "minecraft:target", "minecraft:daylight_detector",
    "minecraft:tnt", "minecraft:rail", "minecraft:golden_rail", "minecraft:detector_rail", "minecraft:activator_rail",
    "minecraft:ladder", "minecraft:scaffolding", "minecraft:vine", "minecraft:glow_lichen", "minecraft:cobweb",
    "minecraft:portal", "minecraft:end_portal", "minecraft:end_portal_frame", "minecraft:end_gateway",
    "minecraft:bed", "minecraft:respawn_anchor", "minecraft:lodestone", "minecraft:conduit", "minecraft:campfire",
    "minecraft:soul_campfire", "minecraft:flower_pot", "minecraft:bookshelf", "minecraft:chiseled_bookshelf",
    "minecraft:jukebox", "minecraft:note_block", "minecraft:bell", "minecraft:lightning_rod", "minecraft:chain",
    "minecraft:pointed_dripstone", "minecraft:dripstone_block", "minecraft:suspicious_sand", "minecraft:suspicious_gravel",
    "minecraft:decorated_pot", "minecraft:white_shulker_box", "minecraft:orange_shulker_box", "minecraft:magenta_shulker_box",
    "minecraft:light_blue_shulker_box", "minecraft:yellow_shulker_box", "minecraft:lime_shulker_box", "minecraft:pink_shulker_box",
    "minecraft:gray_shulker_box", "minecraft:light_gray_shulker_box", "minecraft:cyan_shulker_box", "minecraft:purple_shulker_box",
    "minecraft:blue_shulker_box", "minecraft:brown_shulker_box", "minecraft:green_shulker_box", "minecraft:red_shulker_box",
    "minecraft:black_shulker_box"};

std::vector<std::string> buildCatalog(const Config& cfg) {
    std::vector<std::string> out;
    out.reserve(256);
    auto push = [&](const std::string& n) {
        if (!n.empty()) out.push_back(normalizeBlock(n));
    };
    for (const char* n : kBuiltinBlocks) push(n);
    for (const auto& n : cfg.espContainersBlocks) push(n);
    for (const auto& n : cfg.espShulkerBlocks) push(n);
    for (const auto& n : cfg.espBuddingBlocks) push(n);
    for (const auto& n : cfg.espCustomBlocks) push(n);
    for (const auto& n : cfg.xrayBlocks) push(n);
    for (const auto& n : g.extraBlocks) push(n);
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// ---- picker ----------------------------------------------------------------------------

void drawPicker(HDC dc, RECT panel, const Config& cfg) {
    fillRound(dc, panel, px(10), C_panel);
    strokeRound(dc, panel, px(10), C_border, 1);
    const int pad = px(14);
    const int x0 = panel.left + pad, x1 = panel.right - pad;
    int y = panel.top + pad;

    text(dc, L"BLOCK PICKER", {x0, y, x1, y + px(18)}, C_muted, g.fontSmall);
    const auto& selected = listFor(cfg, g.picker);
    text(dc, std::to_wstring(selected.size()) + L" selected", {x0, y, x1, y + px(18)}, C_muted, g.fontSmall,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    y += px(24);

    const int gap = px(6);
    const int btnW = (x1 - x0 - 2 * gap) / 3;
    const int btnH = px(26);
    for (int i = 0; i < kTargetCount; ++i) {
        const int row = i / 3, col = i % 3;
        RECT br{x0 + col * (btnW + gap), y + row * (btnH + gap), x0 + col * (btnW + gap) + btnW,
                y + row * (btnH + gap) + btnH};
        const bool sel = static_cast<int>(g.picker) == i;
        fillRound(dc, br, px(6), sel ? C_accent : C_card);
        if (!sel) strokeRound(dc, br, px(6), C_border, 1);
        if (sel)
            text(dc, kTargetLabels[i], br, RGB(255, 255, 255), g.fontBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        else
            text(dc, kTargetLabels[i], br, C_text, g.fontBody, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        addWidget(Kind::PickerTarget, br, "target." + std::to_string(i));
    }
    y += 2 * (btnH + gap) + px(4);

    RECT sr{x0, y, x1, y + px(28)};
    fillRound(dc, sr, px(6), C_input);
    strokeRound(dc, sr, px(6), g.searchFocused ? C_accent : C_border, 1);
    std::wstring shown = g.search.empty() ? L"Search blocks..." : widen(g.search);
    if (g.searchFocused) shown += L"|";
    text(dc, shown, {sr.left + px(9), sr.top, sr.right - px(9), sr.bottom},
         g.search.empty() && !g.searchFocused ? C_muted : C_text, g.fontBody,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    addWidget(Kind::Search, sr, "search");
    y += px(28) + px(8);

    RECT list{x0, y, x1, panel.bottom - pad};
    g.pickerListRect = list;
    fillRound(dc, list, px(6), C_input);
    strokeRound(dc, list, px(6), C_border, 1);

    const auto catalog = buildCatalog(cfg);
    const std::string q = lower(g.search);
    std::vector<std::string> visibleItems;
    for (const auto& name : catalog) {
        if (q.empty()) {
            visibleItems.push_back(name);
            continue;
        }
        const std::string full = lower(name);
        const std::string shortName = lower(stripNamespace(name));
        if (full.find(q) != std::string::npos || shortName.find(q) != std::string::npos) visibleItems.push_back(name);
    }
    std::string custom;
    if (!g.search.empty()) {
        const std::string trimmed = lower(g.search);
        if (trimmed.find(' ') == std::string::npos) {
            custom = normalizeBlock(trimmed);
            if (custom.size() <= 10) custom.clear();
        }
    }
    const bool showAdd =
        !custom.empty() && std::ranges::find(catalog, custom) == catalog.end() && custom.find(':') != std::string::npos;

    const int rowH = px(24);
    const int contentH = static_cast<int>(visibleItems.size() + (showAdd ? 1 : 0)) * rowH + px(8);
    const int listH = static_cast<int>(list.bottom - list.top);
    const int maxScroll = std::max(0, contentH - listH);
    g.scroll = std::clamp(g.scroll, 0, maxScroll);

    const int saved = SaveDC(dc);
    IntersectClipRect(dc, list.left + 1, list.top + 1, list.right - 1, list.bottom - 1);
    int ry = list.top + px(4) - g.scroll;
    if (showAdd) {
        RECT rr{list.left + px(8), ry, list.right - px(14), ry + rowH};
        if (rr.bottom > list.top && rr.top < list.bottom) {
            text(dc, L"+ Add \"" + widen(stripNamespace(custom)) + L"\" to this list", rr, C_accent, g.fontBold,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            addWidget(Kind::Block, rr, "block.add", 0, 0, custom);
        }
        ry += rowH;
    }
    const int box = px(14);
    for (const auto& name : visibleItems) {
        RECT rr{list.left + px(8), ry, list.right - px(18), ry + rowH};
        if (rr.bottom > list.top && rr.top < list.bottom) {
            const bool checked = containsBlock(selected, name);
            RECT cb{rr.left, ry + (rowH - box) / 2, rr.left + box, ry + (rowH - box) / 2 + box};
            fillRound(dc, cb, px(3), checked ? C_accent : C_card);
            strokeRound(dc, cb, px(3), checked ? C_accent : C_border, 1);
            if (checked) {
                HPEN pen = CreatePen(PS_SOLID, px(2), RGB(255, 255, 255));
                HGDIOBJ oldP = SelectObject(dc, pen);
                MoveToEx(dc, cb.left + px(3), cb.top + px(7), nullptr);
                LineTo(dc, cb.left + px(6), cb.top + px(10));
                LineTo(dc, cb.left + px(11), cb.top + px(4));
                SelectObject(dc, oldP);
                DeleteObject(pen);
            }
            RECT tr{cb.right + px(8), rr.top, rr.right, rr.bottom};
            text(dc, widen(stripNamespace(name)), tr, checked ? C_text : RGB(200, 206, 220), g.fontBody,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            addWidget(Kind::Block, rr, "block." + name, 0, 0, name);
        }
        ry += rowH;
    }
    RestoreDC(dc, saved);
    if (visibleItems.empty() && !showAdd) {
        RECT nr{list.left + px(10), list.top + px(14), list.right - px(10), list.top + px(40)};
        text(dc, L"No matching blocks", nr, C_muted, g.fontBody, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (maxScroll > 0) {
        const int trackW = px(4);
        RECT track{list.right - trackW - px(3), list.top + px(4), list.right - px(3), list.bottom - px(4)};
        fillRound(dc, track, trackW / 2, RGB(38, 44, 58));
        const int thumbH = std::max(px(24), listH * listH / std::max(1, contentH));
        const int thumbY = track.top + static_cast<int>(static_cast<double>(track.bottom - track.top - thumbH) *
                                                        g.scroll / maxScroll);
        RECT thumb{track.left, thumbY, track.right, thumbY + thumbH};
        fillRound(dc, thumb, trackW / 2, C_accent);
    }
}

// ---- pages -----------------------------------------------------------------------------

bool categoryCard(HDC dc, int& y, int L, int x1, const char* id, const wchar_t* label, bool enabled, const Rgb& color,
                  int maxDistance, const char* toggleKey) {
    const bool expanded = g.expandedColor == id;
    const int cardH = expanded ? px(94) : px(52);
    RECT card{L, y, x1, y + cardH};
    fillRound(dc, card, px(8), C_card);
    RECT nameR{card.left + px(14), card.top, card.left + px(150), card.top + px(52)};
    text(dc, label, nameR, enabled ? C_text : C_muted, g.fontBold, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT sw{card.left + px(152), card.top + px(16), card.left + px(190), card.top + px(36)};
    drawToggle(dc, sw, enabled);
    addWidget(Kind::Toggle, sw, toggleKey);
    RECT cs{card.left + px(202), card.top + px(16), card.left + px(236), card.top + px(36)};
    drawColorSwatch(dc, cs, std::string("color.") + id, color, expanded);
    RECT vr{card.left + px(246), card.top, card.left + px(280), card.top + px(52)};
    text(dc, std::to_wstring(maxDistance), vr, enabled ? C_text : C_muted, g.fontBold);
    RECT sr{card.left + px(282), card.top + px(16), card.right - px(14), card.top + px(36)};
    drawSlider(dc, sr, std::string("cat.") + id + ".max", maxDistance, 8, 256, g.activeSlider == std::string("cat.") + id + ".max");
    if (expanded) {
        const int rowY = card.top + px(54);
        const int labelW = px(18);
        const int sliderW = px(142);
        const int gap = px(16);
        int sx = card.left + px(14);
        const wchar_t* names[3] = {L"R", L"G", L"B"};
        const int values[3] = {color.r, color.g, color.b};
        const char* suffix[3] = {"r", "g", "b"};
        for (int i = 0; i < 3; ++i) {
            text(dc, names[i], {sx, rowY, sx + labelW, rowY + px(24)}, C_muted, g.fontSmall);
            const std::string key = std::string("color.") + id + "." + suffix[i];
            RECT r{sx + labelW, rowY + px(5), sx + labelW + sliderW, rowY + px(24)};
            drawSlider(dc, r, key, values[i], 0, 255, g.activeSlider == key);
            sx += labelW + sliderW + gap;
        }
    }
    y = card.bottom + px(7);
    return expanded;
}

void paintPageBlockEsp(HDC dc, const Config& cfg, RECT content) {
    const int L = content.left + px(24);
    const int R = content.right - px(24);
    int split = L + px(562);
    if (split > R - px(280)) split = R - px(280);
    int x1 = split;
    int y = content.top + px(82);

    // keybind + master distance
    text(dc, L"Keybind", {L, y, L + px(66), y + px(28)}, C_muted, g.fontSmall);
    drawKeyCap(dc, {L + px(66), y, L + px(140), y + px(28)}, widen(keyName(cfg.blockEspKey)));
    drawButton(dc, {L + px(148), y, L + px(238), y + px(28)}, "key.blockEsp",
               g.capturedFor == "key.blockEsp" ? L"Press a key..." : L"Rebind",
               g.capturedFor == "key.blockEsp");
    text(dc, L"Max distance: " + std::to_wstring(cfg.blockEspMaxDistance),
         {x1 - px(300), y, x1 - px(170), y + px(28)}, C_muted, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    drawSlider(dc, {x1 - px(160), y + px(4), x1, y + px(24)}, "blockEsp.max", cfg.blockEspMaxDistance, 16, 256,
               g.activeSlider == "blockEsp.max");
    y += px(38);

    text(dc, L"CATEGORIES", {L, y, L + px(200), y + px(16)}, C_muted, g.fontSmall);
    text(dc, L"click a color swatch to edit RGB", {x1 - px(260), y, x1, y + px(16)}, C_muted, g.fontSmall,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    y += px(20);

    categoryCard(dc, y, L, x1, "containers", L"Containers", cfg.espContainers, cfg.espContainersColor,
                 cfg.espContainersMaxDistance, "espContainers");
    categoryCard(dc, y, L, x1, "shulkers", L"Shulkers", cfg.espShulkers, cfg.espShulkersColor,
                 cfg.espShulkersMaxDistance, "espShulkers");
    categoryCard(dc, y, L, x1, "budding", L"Budding Amethyst", cfg.espBudding, cfg.espBuddingColor,
                 cfg.espBuddingMaxDistance, "espBudding");
    categoryCard(dc, y, L, x1, "custom", L"Custom blocks", cfg.espCustom, cfg.espCustomColor, cfg.espCustomMaxDistance,
                 "espCustom");
    categoryCard(dc, y, L, x1, "water", L"Water sources", cfg.espWater, cfg.espWaterColor, cfg.espWaterMaxDistance,
                 "espWater");

    // water filter card
    y += px(2);
    RECT fc{L, y, x1, y + px(98)};
    fillRound(dc, fc, px(8), C_card);
    text(dc, L"Water source filter", {fc.left + px(14), fc.top + px(6), fc.left + px(220), fc.top + px(30)}, C_text,
         g.fontBold);
    text(dc, L"Underground Y range", {fc.right - px(230), fc.top + px(10), fc.right - px(58), fc.top + px(32)},
         C_muted, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    RECT wsw{fc.right - px(48), fc.top + px(11), fc.right - px(16), fc.top + px(31)};
    drawToggle(dc, wsw, cfg.espWaterUndergroundOnly);
    addWidget(Kind::Toggle, wsw, "waterUnderground");

    const int colGap = px(12);
    const int colW = (static_cast<int>(fc.right - fc.left) - px(28) - 2 * colGap) / 3;
    struct FilterCol {
        const wchar_t* label;
        const char* key;
        int value;
        int lo, hi;
    };
    const FilterCol cols[3] = {{L"Min Y", "water.minY", cfg.espWaterMinY, -64, 320},
                               {L"Max Y", "water.maxY", cfg.espWaterMaxY, -64, 320},
                               {L"Max natural body", "water.maxBody", cfg.espWaterMaxBody, 1, 128}};
    for (int i = 0; i < 3; ++i) {
        const int cx = fc.left + px(14) + i * (colW + colGap);
        const int top = fc.top + px(42);
        text(dc, cols[i].label, {cx, top, cx + colW - px(44), top + px(18)}, C_muted, g.fontSmall,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        text(dc, std::to_wstring(cols[i].value), {cx + colW - px(44), top, cx + colW, top + px(18)}, C_text,
             g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        const std::string key = cols[i].key;
        drawSlider(dc, {cx, top + px(26), cx + colW, top + px(42)}, key, cols[i].value, cols[i].lo, cols[i].hi,
                   g.activeSlider == key);
    }
    text(dc, L"Natural bodies bigger than the limit are hidden. Underground only counts sources in Min..Max Y.",
         {fc.left + px(14), fc.bottom - px(22), fc.right - px(14), fc.bottom - px(4)}, C_muted, g.fontSmall,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Seed Mode note card (the toggle itself lives in the sidebar and on the Xray page).
    RECT note{L, fc.bottom + px(12), x1, fc.bottom + px(12) + px(88)};
    fillRound(dc, note, px(8), C_card);
    text(dc, L"SEED MODE (sidebar toggle)", {note.left + px(14), note.top + px(8), note.right - px(14), note.top + px(28)},
         cfg.seedMode ? C_accent : C_muted, g.fontSmall);
    const wchar_t* seedLinesOn[3] = {
        L"ON: mining ore view. The Block ESP categories above are ignored; Block ESP and",
        L"Xray show the Xray ore list from the live chunk snapshot (loaded chunks only).",
        L"Seed set: -2537589530939630286 (edit it on the Xray page)."};
    const wchar_t* seedLinesOff[3] = {
        L"OFF (base hunting): Block ESP categories above and Xray use the original live",
        L"chunk snapshot scan. Switch Seed Mode on in the sidebar for the mining ore view",
        L"with seed -2537589530939630286."};
    const wchar_t* const* seedLines = cfg.seedMode ? seedLinesOn : seedLinesOff;
    int ny = note.top + px(30);
    for (int i = 0; i < 3; ++i) {
        text(dc, seedLines[i], {note.left + px(14), ny, note.right - px(14), ny + px(17)}, C_text, g.fontSmall);
        ny += px(18);
    }

    RECT picker{split + px(16), content.top + px(82), R, content.bottom - px(16)};
    drawPicker(dc, picker, cfg);
}

void paintXray(HDC dc, const Config& cfg, RECT content) {
    const int L = content.left + px(24);
    const int R = content.right - px(24);
    int split = L + px(562);
    if (split > R - px(280)) split = R - px(280);
    const int x1 = split;
    int y = content.top + px(82);

    text(dc, L"Keybind", {L, y, L + px(66), y + px(28)}, C_muted, g.fontSmall);
    drawKeyCap(dc, {L + px(66), y, L + px(140), y + px(28)}, widen(keyName(cfg.xrayKey)));
    drawButton(dc, {L + px(148), y, L + px(238), y + px(28)}, "key.xray",
               g.capturedFor == "key.xray" ? L"Press a key..." : L"Rebind", g.capturedFor == "key.xray");
    text(dc, L"Max distance: " + std::to_wstring(cfg.xrayMaxDistance),
         {x1 - px(300), y, x1 - px(170), y + px(28)}, C_muted, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    drawSlider(dc, {x1 - px(160), y + px(4), x1, y + px(24)}, "xray.max", cfg.xrayMaxDistance, 16, 256,
               g.activeSlider == "xray.max");
    y += px(42);

    RECT info{L, y, x1, y + px(242)};
    fillRound(dc, info, px(8), C_card);
    text(dc, L"HOW XRAY WORKS HERE", {info.left + px(16), info.top + px(12), info.right - px(16), info.top + px(32)},
         C_muted, g.fontSmall);
    const wchar_t* lines[] = {
        L"Highlight mode: every block in the Xray list below is outlined through walls,",
        L"colored by material, within the max distance — like Block ESP for ores.",
        L"",
        L"Why not a terrain-hiding Xray: the base exposes a renderLevel hook only after",
        L"the terrain is drawn. Hiding stone needs a chunk rebuild / visibility filter hook",
        L"that this base does not expose, and signatures must never be guessed.",
        L"",
        L"Seed Mode OFF (default): base hunting — Block ESP categories + Xray live scan.",
        L"Seed Mode ON: mining ore view — Block ESP + Xray show this list only (live scan).",
        L"Use the picker on the right to choose the Xray blocks. Changes apply instantly."};
    int ly = info.top + px(38);
    for (const wchar_t* line : lines) {
        text(dc, line, {info.left + px(16), ly, info.right - px(16), ly + px(18)}, C_text, g.fontSmall);
        ly += px(19);
    }
    y = info.bottom + px(12);

    const int count = static_cast<int>(cfg.xrayBlocks.size());
    RECT sum{L, y, x1, y + px(64)};
    fillRound(dc, sum, px(8), C_card);
    text(dc, std::to_wstring(count) + L" blocks selected", {sum.left + px(16), sum.top + px(8), sum.right - px(16), sum.top + px(30)},
         C_text, g.fontBold);
    text(dc, L"Default list: diamond, deepslate diamond, ancient debris, emerald, gold, iron, coal,",
         {sum.left + px(16), sum.top + px(30), sum.right - px(16), sum.top + px(46)}, C_muted, g.fontSmall);
    text(dc, L"lapis, redstone (stone + deepslate variants) and chests.", {sum.left + px(16), sum.top + px(44), sum.right - px(16), sum.top + px(60)},
         C_muted, g.fontSmall);
    y = sum.bottom + px(12);

    // Seed Mode card: global toggle + editable world seed (default: the Realm seed).
    RECT seed{L, y, x1, y + px(172)};
    fillRound(dc, seed, px(8), C_card);
    text(dc, L"SEED MODE (MINING)", {seed.left + px(16), seed.top + px(8), seed.right - px(220), seed.top + px(26)},
         cfg.seedMode ? C_accent : C_muted, g.fontSmall);
    text(dc, cfg.seedMode ? L"ON: mining ore list (Xray blocks, live chunk scan)"
                          : L"OFF: original live chunk scan (base hunting + mining)",
         {seed.left + px(16), seed.top + px(26), seed.right - px(52), seed.top + px(44)}, C_text, g.fontSmall,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT ssw{seed.right - px(48), seed.top + px(12), seed.right - px(16), seed.top + px(32)};
    drawToggle(dc, ssw, cfg.seedMode);
    addWidget(Kind::Toggle, ssw, "seedMode");

    text(dc, L"World seed", {seed.left + px(16), seed.top + px(50), seed.left + px(92), seed.top + px(78)}, C_muted,
         g.fontSmall);
    RECT sf{seed.left + px(96), seed.top + px(50), seed.right - px(96), seed.top + px(78)};
    fillRound(dc, sf, px(6), C_input);
    strokeRound(dc, sf, px(6), g.seedFocused ? C_accent : C_border, 1);
    const std::wstring seedShown = widen(g.seedText) + (g.seedFocused ? L"|" : L"");
    text(dc, seedShown, {sf.left + px(8), sf.top, sf.right - px(8), sf.bottom}, C_text, g.fontBody,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    addWidget(Kind::SeedField, sf, "seed");
    RECT sa{seed.right - px(88), seed.top + px(50), seed.right - px(16), seed.top + px(78)};
    fillRound(dc, sa, px(6), C_cardHi);
    strokeRound(dc, sa, px(6), C_border, 1);
    text(dc, L"Apply", sa, C_text, g.fontBold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addWidget(Kind::SeedApply, sa, "seed.apply");

    const wchar_t* seedInfo[4] = {
        L"ON switches both Block ESP and Xray to the mining ore list (the Xray blocks).",
        L"OFF keeps the original live chunk-snapshot scan for base hunting and chests.",
        L"Seed prediction status: no verified public Bedrock 26.70 ore-generation",
        L"algorithm exists, so seed mode boxes ores from the live loaded chunks."};
    int sy = seed.top + px(86);
    for (const wchar_t* line : seedInfo) {
        text(dc, line, {seed.left + px(16), sy, seed.right - px(16), sy + px(17)}, C_muted, g.fontSmall);
        sy += px(18);
    }

    RECT picker{split + px(16), content.top + px(82), R, content.bottom - px(16)};
    drawPicker(dc, picker, cfg);
}

void paintPearl(HDC dc, const Config& cfg, RECT content) {
    const int L = content.left + px(24);
    const int R = content.right - px(24);
    const int x1 = std::min(L + px(700), R);
    int y = content.top + px(82);

    text(dc, L"Keybind", {L, y, L + px(66), y + px(28)}, C_muted, g.fontSmall);
    drawKeyCap(dc, {L + px(66), y, L + px(140), y + px(28)}, widen(keyName(cfg.pearlEspKey)));
    drawButton(dc, {L + px(148), y, L + px(238), y + px(28)}, "key.pearlEsp",
               g.capturedFor == "key.pearlEsp" ? L"Press a key..." : L"Rebind", g.capturedFor == "key.pearlEsp");
    text(dc, L"Max distance: " + std::to_wstring(cfg.pearlMaxDistance),
         {x1 - px(300), y, x1 - px(170), y + px(28)}, C_muted, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    drawSlider(dc, {x1 - px(160), y + px(4), x1, y + px(24)}, "pearl.max", cfg.pearlMaxDistance, 8, 256,
               g.activeSlider == "pearl.max");
    y += px(42);

    RECT card{L, y, x1, y + px(170)};
    fillRound(dc, card, px(8), C_card);
    text(dc, L"PEARL BOX COLOR", {card.left + px(16), card.top + px(12), card.right - px(16), card.top + px(32)},
         C_muted, g.fontSmall);
    const wchar_t* names[3] = {L"Red", L"Green", L"Blue"};
    const int values[3] = {cfg.pearlColor.r, cfg.pearlColor.g, cfg.pearlColor.b};
    const char* suffix[3] = {"r", "g", "b"};
    for (int i = 0; i < 3; ++i) {
        const int row = card.top + px(44) + i * px(36);
        text(dc, names[i], {card.left + px(16), row, card.left + px(80), row + px(24)}, C_muted, g.fontSmall);
        const std::string key = std::string("color.pearl.") + suffix[i];
        drawSlider(dc, {card.left + px(84), row + px(4), card.right - px(70), row + px(24)}, key, values[i], 0, 255,
                   g.activeSlider == key);
        text(dc, std::to_wstring(values[i]), {card.right - px(60), row, card.right - px(16), row + px(24)}, C_text,
             g.fontBold, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    RECT swatch{card.right - px(58), card.top + px(12), card.right - px(16), card.top + px(32)};
    fillRound(dc, swatch, px(5), toColorRef(cfg.pearlColor));

    RECT note{L, card.bottom + px(14), x1, card.bottom + px(86)};
    fillRound(dc, note, px(8), C_card);
    text(dc, L"Pearls are entities, not blocks: thrown ender pearls and dropped pearl items are read from the",
         {note.left + px(16), note.top + px(10), note.right - px(16), note.top + px(30)}, C_muted, g.fontSmall);
    text(dc, L"base's per-tick entity cache and boxed through walls while this toggle is on.",
         {note.left + px(16), note.top + px(28), note.right - px(16), note.top + px(48)}, C_muted, g.fontSmall);
}

void paintKeybinds(HDC dc, const Config& cfg, RECT content) {
    const int L = content.left + px(24);
    const int R = content.right - px(24);
    const int x1 = std::min(L + px(760), R);
    int y = content.top + px(82);

    struct Row {
        const wchar_t* title;
        const wchar_t* desc;
        const char* keyId;
        int vk;
    };
    const Row rows[4] = {
        {L"Block ESP", L"Toggle through-wall boxes for your ESP categories and block lists", "key.blockEsp", cfg.blockEspKey},
        {L"Xray", L"Toggle the through-wall highlight for the Xray block list", "key.xray", cfg.xrayKey},
        {L"Pearl ESP", L"Toggle ender pearl boxes", "key.pearlEsp", cfg.pearlEspKey},
        {L"Click GUI", L"Open or close this window (also closes on Esc or when you click the game)", "key.gui", cfg.guiKey}};
    for (const Row& row : rows) {
        RECT card{L, y, x1, y + px(66)};
        fillRound(dc, card, px(8), C_card);
        text(dc, row.title, {card.left + px(16), card.top + px(10), card.right - px(300), card.top + px(32)}, C_text,
             g.fontBold);
        text(dc, row.desc, {card.left + px(16), card.top + px(32), card.right - px(300), card.top + px(54)}, C_muted,
             g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        const bool cap = g.capturedFor == row.keyId;
        drawKeyCap(dc, {card.right - px(270), card.top + px(19), card.right - px(152), card.top + px(47)},
                   cap ? L"..." : widen(keyName(row.vk)));
        drawButton(dc, {card.right - px(142), card.top + px(19), card.right - px(16), card.top + px(47)}, row.keyId,
                   cap ? L"Press a key..." : L"Rebind", cap);
        y = card.bottom + px(10);
    }
    RECT note{L, y + px(6), x1, y + px(70)};
    fillRound(dc, note, px(8), C_card);
    text(dc, L"Keybinds are polled by the game frame hook (GetAsyncKeyState), so they work while the game window is focused.",
         {note.left + px(16), note.top + px(12), note.right - px(16), note.top + px(32)}, C_muted, g.fontSmall);
    text(dc, L"Click Rebind, then press the new key. Esc cancels. Every change is saved to settings.txt immediately.",
         {note.left + px(16), note.top + px(30), note.right - px(16), note.top + px(50)}, C_muted, g.fontSmall);
}

void paintSidebar(HDC dc, const Config& cfg, RECT content, RECT full) {
    RECT side{0, px(48), px(224), full.bottom};
    fill(dc, side, C_side);
    fill(dc, {px(223), px(48), px(224), full.bottom}, C_border);
    const int x0 = px(12), x1 = px(212);
    int y = side.top + px(12);
    const std::string status = statusText();
    const bool autoActive = status != "Idle";

    struct RowInfo {
        int page;
        const wchar_t* title;
        std::wstring sub;
        bool hasToggle;
        bool on;
        const char* toggleKey;
        bool dot;
    };
    const RowInfo rows[7] = {
        {0, L"Block ESP", widen(keyName(cfg.blockEspKey)), true, cfg.blockEsp, "blockEsp", false},
        {1, L"Xray", widen(keyName(cfg.xrayKey)), true, cfg.xray, "xray", false},
        {2, L"Pearl ESP", widen(keyName(cfg.pearlEspKey)), true, cfg.pearlEsp, "pearlEsp", false},
        {-1, L"Seed Mode", cfg.seedMode ? L"Mining ore list (live scan)" : L"Live chunk scan (base hunting)", true,
         cfg.seedMode, "seedMode", false},
        {-1, L"Auto Mine", widen(status), false, false, "", true},
        {-2, L"", L"", false, false, "", false},
        {3, L"Keybinds", L"GUI: " + widen(keyName(cfg.guiKey)), false, false, "", false}};
    for (const RowInfo& row : rows) {
        if (row.page == -2) {
            y += px(4);
            fill(dc, {x0, y, x1, y + 1}, C_border);
            y += px(12);
            continue;
        }
        RECT rr{x0, y, x1, y + px(56)};
        const bool selected = row.page >= 0 && g.page == row.page;
        fillRound(dc, rr, px(8), selected ? C_cardHi : C_card);
        if (selected) fillRound(dc, {rr.left, rr.top + px(10), rr.left + px(3), rr.bottom - px(10)}, px(1), C_accent);
        RECT tr{rr.left + px(12), rr.top + px(8), rr.right - px(48), rr.top + px(30)};
        text(dc, row.title, tr, C_text, g.fontBold, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT sr{rr.left + px(12), rr.top + px(29), rr.right - px(48), rr.top + px(50)};
        text(dc, row.sub, sr, row.dot && autoActive ? C_green : C_muted, g.fontSmall,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (row.page >= 0) addWidget(Kind::PageRow, {rr.left, rr.top, rr.right - px(48), rr.bottom},
                                     "page." + std::to_string(row.page));
        if (row.hasToggle) {
            RECT sw{rr.right - px(44), rr.top + px(18), rr.right - px(12), rr.top + px(38)};
            drawToggle(dc, sw, row.on);
            addWidget(Kind::Toggle, sw, row.toggleKey);
        } else if (row.dot) {
            RECT dot{rr.right - px(30), rr.top + px(16), rr.right - px(16), rr.top + px(30)};
            fillRound(dc, dot, px(7), autoActive ? C_green : C_track);
        }
        y = rr.bottom + px(8);
    }
    RECT foot{x0, full.bottom - px(70), x1, full.bottom - px(14)};
    text(dc, L"Settings live in settings.txt", foot, C_muted, g.fontSmall, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
    foot.top += px(16);
    text(dc, L"Every change saves immediately", foot, C_muted, g.fontSmall, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
    (void)content;
}

void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int W = rc.right - rc.left, H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }
    if (!g.memDC) g.memDC = CreateCompatibleDC(hdc);
    if (!g.memBmp || g.bmpW != W || g.bmpH != H) {
        HBITMAP next = CreateCompatibleBitmap(hdc, W, H);
        if (next) {
            if (g.memDC) SelectObject(g.memDC, next);
            if (g.memBmp) DeleteObject(g.memBmp);  // now deselected from memDC
            g.memBmp = next;
            g.bmpW = W;
            g.bmpH = H;
        }
    }
    HDC dc = g.memDC;
    const uint64_t seenVersion = configVersion();
    const auto cfgPtr = currentConfig();
    const Config& cfg = *cfgPtr;
    g.seenVersion = seenVersion;
    g.seenStatus = statusText();
    g.widgets.clear();

    fill(dc, {0, 0, W, H}, C_bg);

    // top bar
    fill(dc, {0, 0, W, px(48)}, C_top);
    fill(dc, {0, px(47), W, px(48)}, C_border);
    text(dc, L"BEDROCK ANARCHY CLIENT", {px(18), 0, px(520), px(48)}, C_text, g.fontTitle);
    text(dc, L"Bedrock 26.70  |  Block ESP  ·  Xray  ·  Pearl ESP  ·  Auto Mine", {W - px(520), 0, W - px(18), px(48)},
         C_muted, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    RECT content{px(224), px(48), W, H - px(28)};
    paintSidebar(dc, cfg, content, {0, 0, W, H - px(28)});

    // page header
    const wchar_t* titles[4] = {L"Block ESP", L"Xray", L"Pearl ESP", L"Keybinds"};
    const wchar_t* subtitles[4] = {
        L"Outline boxes through walls from the chunk snapshot, one color per category.",
        L"Through-wall highlight of the configured Xray block list (highlight mode, see below).",
        L"Box ender pearls through walls using the base's entity cache.",
        L"Rebind every module toggle and the click GUI. Keybinds are saved with the rest of the settings."};
    const int pageIdx = std::clamp(g.page, 0, 3);
    std::wstring subtitle = subtitles[pageIdx];
    if (cfg.seedMode && pageIdx == 0)
        subtitle = L"Seed Mode is ON: showing the mining ore list (Xray blocks) instead of the Block ESP categories below.";
    if (cfg.seedMode && pageIdx == 1)
        subtitle = L"Seed Mode is ON: mining ore list from the live chunk scan (no verified seed ore predictor on Bedrock 26.70).";
    if (!g.seedFocused) g.seedText = std::to_string(cfg.seed);
    text(dc, titles[pageIdx], {content.left + px(24), content.top + px(14), content.right - px(24), content.top + px(42)},
         C_text, g.fontTitle);
    text(dc, subtitle, {content.left + px(24), content.top + px(43), content.right - px(24), content.top + px(63)},
         C_muted, g.fontSmall);
    switch (pageIdx) {
        case 0: paintPageBlockEsp(dc, cfg, content); break;
        case 1: paintXray(dc, cfg, content); break;
        case 2: paintPearl(dc, cfg, content); break;
        default: paintKeybinds(dc, cfg, content); break;
    }

    // status bar
    fill(dc, {0, H - px(28), W, H}, C_top);
    fill(dc, {0, H - px(28), W, H - px(27)}, C_border);
    const std::wstring left = !g.capturedFor.empty()
                                  ? L"Press a key to bind... (Esc cancels)"
                                  : L"All changes save to settings.txt immediately";
    text(dc, left, {px(14), H - px(28), W / 2, H}, g.capturedFor.empty() ? C_muted : C_accent, g.fontSmall);
    text(dc, L"GUI key: " + widen(keyName(cfg.guiKey)), {W / 2, H - px(28), W - px(14), H}, C_muted, g.fontSmall,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    BitBlt(hdc, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    EndPaint(hwnd, &ps);
}

// ---- interaction -----------------------------------------------------------------------

void repaintNow(HWND hwnd) {
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
}

void toggleByKey(const std::string& key) {
    const auto before = currentConfig();
    Config cfg = *before;
    bool* field = toggleField(cfg, key);
    if (!field) return;
    *field = !*field;
    if (!(cfg == *before)) pushConfig(std::move(cfg));
}

void clickSwatch(const std::string& key) {
    const std::string id = key.substr(6);
    g.expandedColor = (g.expandedColor == id) ? std::string() : id;
}

void applySliderFromMouse(const Widget& w, int mouseX) {
    const int span = static_cast<int>(w.rect.right - w.rect.left) - px(8);
    const int x = mouseX - (w.rect.left + px(4));
    double t = span > 0 ? static_cast<double>(x) / span : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    int value = w.minValue + static_cast<int>(std::lround(t * (w.maxValue - w.minValue)));
    const auto before = currentConfig();
    Config cfg = *before;
    if (!setSlider(cfg, w.key, value)) return;
    if (w.key == "water.minY" && cfg.espWaterMinY > cfg.espWaterMaxY) cfg.espWaterMaxY = cfg.espWaterMinY;
    if (w.key == "water.maxY" && cfg.espWaterMaxY < cfg.espWaterMinY) cfg.espWaterMinY = cfg.espWaterMaxY;
    if (!(cfg == *before)) pushConfig(std::move(cfg));
}

void clickBlock(const std::string& key, const std::string& textValue) {
    const auto before = currentConfig();
    Config cfg = *before;
    auto& list = listFor(cfg, g.picker);
    if (key == "block.add") {
        if (textValue.empty()) return;
        if (std::ranges::find(g.extraBlocks, textValue) == g.extraBlocks.end()) g.extraBlocks.push_back(textValue);
        if (!containsBlock(list, textValue)) list.push_back(textValue);
    } else {
        const std::string name = key.substr(6);
        if (auto it = std::ranges::find(list, name); it != list.end())
            list.erase(it);
        else
            list.push_back(name);
    }
    if (!(cfg == *before)) pushConfig(std::move(cfg));
}

void commitSeed() {
    const auto before = currentConfig();
    Config cfg = *before;
    try {
        size_t used = 0;
        const long long value = std::stoll(g.seedText, &used);
        if (used != g.seedText.size()) throw std::invalid_argument("trailing characters");
        cfg.seed = static_cast<int64_t>(value);
    } catch (...) {
        g.seedText = std::to_string(before->seed);  // invalid input: restore the current seed
        return;
    }
    if (!(cfg == *before)) pushConfig(std::move(cfg));
    g.seedText = std::to_string(cfg.seed);
}

bool handleClick(int x, int y) {
    const POINT pt{x, y};
    for (auto it = g.widgets.rbegin(); it != g.widgets.rend(); ++it) {
        if (!PtInRect(&it->rect, pt)) continue;
        const Widget& w = *it;
        if (w.kind != Kind::SeedField) g.seedFocused = false;
        switch (w.kind) {
            case Kind::Toggle:
                g.searchFocused = false;
                toggleByKey(w.key);
                break;
            case Kind::Slider:
                g.searchFocused = false;
                g.activeSlider = w.key;
                SetCapture(g.hwnd);
                applySliderFromMouse(w, x);
                break;
            case Kind::ColorSwatch:
                g.searchFocused = false;
                clickSwatch(w.key);
                break;
            case Kind::Rebind:
                g.searchFocused = false;
                g.capturedFor = w.key;
                g.activeSlider.clear();
                break;
            case Kind::PickerTarget: {
                g.searchFocused = false;
                const int idx = std::atoi(w.key.c_str() + 7);
                if (idx >= 0 && idx < kTargetCount) {
                    g.picker = static_cast<Target>(idx);
                    g.scroll = 0;
                }
                break;
            }
            case Kind::PageRow: {
                g.searchFocused = false;
                const int page = std::atoi(w.key.c_str() + 5);
                if (page != g.page) {
                    g.page = std::clamp(page, 0, 3);
                    if (g.page == 0) g.picker = Target::Containers;
                    if (g.page == 1) g.picker = Target::Xray;
                    g.scroll = 0;
                    g.search.clear();
                    g.expandedColor.clear();
                }
                break;
            }
            case Kind::Block:
                g.searchFocused = false;
                clickBlock(w.key, w.text);
                break;
            case Kind::Search:
                g.searchFocused = true;
                break;
            case Kind::SeedField:
                g.searchFocused = false;
                g.seedFocused = true;
                g.seedFresh = true;  // first typed character replaces the whole value
                g.activeSlider.clear();
                break;
            case Kind::SeedApply:
                g.searchFocused = false;
                g.seedFresh = false;
                commitSeed();
                break;
        }
        return true;
    }
    g.searchFocused = false;
    g.seedFocused = false;
    return false;
}

// ---- window lifecycle ------------------------------------------------------------------

void closeFromGui(HWND hwnd, bool focusGame) {
    gOpen.store(false);
    if (!IsWindowVisible(hwnd)) return;
    if (!g.activeSlider.empty()) {
        ReleaseCapture();
        g.activeSlider.clear();
    }
    ShowWindow(hwnd, SW_HIDE);
    g.searchFocused = false;
    g.seedFocused = false;
    g.seedFresh = false;
    g.capturedFor.clear();
    if (focusGame && g.gameHwnd && IsWindow(g.gameHwnd) && g.gameHwnd != hwnd) SetForegroundWindow(g.gameHwnd);
}

void showFromGui(HWND hwnd) {
    const HWND fg = GetForegroundWindow();
    if (fg && fg != hwnd) g.gameHwnd = fg;
    ShowWindow(hwnd, SW_SHOW);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    repaintNow(hwnd);
}

void createFonts() {
    auto make = [](int pt, bool bold) {
        return CreateFontW(-MulDiv(pt, static_cast<int>(g.dpi), 72), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE,
                           FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    if (g.fontTitle) DeleteObject(g.fontTitle);
    if (g.fontH2) DeleteObject(g.fontH2);
    if (g.fontBody) DeleteObject(g.fontBody);
    if (g.fontBold) DeleteObject(g.fontBold);
    if (g.fontSmall) DeleteObject(g.fontSmall);
    g.dpi = std::max<UINT>(96, g.dpi);
    g.fontTitle = make(16, true);
    g.fontH2 = make(12, true);
    g.fontBody = make(10, false);
    g.fontBold = make(10, true);
    g.fontSmall = make(9, false);
}

void startOrCancelCapture(HWND hwnd, int vk) {
    if (vk == VK_ESCAPE) {
        g.capturedFor.clear();
    } else if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_SLEEP) {
        // ignore reserved Windows keys, keep waiting for a usable key
        return;
    } else {
        const auto before = currentConfig();
        Config cfg = *before;
        if (int* field = keyField(cfg, g.capturedFor)) {
            *field = vk;
            if (!(cfg == *before)) pushConfig(std::move(cfg));
        }
        g.capturedFor.clear();
        notifyKeyCaptured();
    }
    repaintNow(hwnd);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            HDC screenDc = GetDC(nullptr);
            g.dpi = screenDc ? static_cast<UINT>(GetDeviceCaps(screenDc, LOGPIXELSX)) : 96;
            if (screenDc) ReleaseDC(nullptr, screenDc);
            if (g.dpi < 96) g.dpi = 96;
            createFonts();
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint(hwnd);
            return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize.x = px(1160);
            info->ptMinTrackSize.y = px(740);
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerId) {
                if (configVersion() != g.seenVersion || statusText() != g.seenStatus || !g.capturedFor.empty())
                    InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_APP_OPEN:
            if (wp) {
                showFromGui(hwnd);
            } else {
                closeFromGui(hwnd, true);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            handleClick(x, y);
            repaintNow(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!g.activeSlider.empty()) {
                const int x = GET_X_LPARAM(lp);
                for (const Widget& w : g.widgets) {
                    if (w.kind == Kind::Slider && w.key == g.activeSlider) {
                        applySliderFromMouse(w, x);
                        break;
                    }
                }
                repaintNow(hwnd);
            }
            return 0;
        case WM_LBUTTONUP:
            if (!g.activeSlider.empty()) {
                g.activeSlider.clear();
                if (GetCapture() == hwnd) ReleaseCapture();
                repaintNow(hwnd);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lp) != hwnd) g.activeSlider.clear();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            if (PtInRect(&g.pickerListRect, pt)) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                g.scroll -= (delta / WHEEL_DELTA) * px(24) * 3;
                if (g.scroll < 0) g.scroll = 0;
                repaintNow(hwnd);
            }
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const int vk = static_cast<int>(wp);
            if (!g.capturedFor.empty()) {
                startOrCancelCapture(hwnd, vk);
                return 0;
            }
            if (vk == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) {
                closeFromGui(hwnd, true);
                return 0;
            }
            if (g.seedFocused) {
                if (vk == VK_ESCAPE) {
                    g.seedText = std::to_string(currentConfig()->seed);
                    g.seedFocused = false;
                    g.seedFresh = false;
                    repaintNow(hwnd);
                } else if (vk == VK_BACK) {
                    if (!g.seedText.empty()) g.seedText.pop_back();
                    g.seedFresh = false;
                    repaintNow(hwnd);
                } else if (vk == VK_RETURN) {
                    g.seedFocused = false;
                    g.seedFresh = false;
                    commitSeed();
                    repaintNow(hwnd);
                }
                return 0;  // while typing a seed, other keys (including the GUI hotkey) are ignored
            }
            if (vk == currentConfig()->guiKey) {
                // Close from the GUI thread too, so the hotkey works even if the game pauses updates.
                suppressKeys(500);
                closeFromGui(hwnd, true);
                return 0;
            }
            if (vk == VK_ESCAPE) {
                if (g.searchFocused && !g.search.empty()) {
                    g.search.clear();
                    g.scroll = 0;
                } else if (g.searchFocused) {
                    g.searchFocused = false;
                } else {
                    closeFromGui(hwnd, true);
                }
                repaintNow(hwnd);
                return 0;
            }
            if (vk == VK_BACK && g.searchFocused) {
                if (!g.search.empty()) {
                    g.search.pop_back();
                    g.scroll = 0;
                }
                repaintNow(hwnd);
                return 0;
            }
            if (vk == VK_RETURN && g.searchFocused) {
                g.searchFocused = false;
                repaintNow(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_CHAR:
            if (!g.capturedFor.empty()) return 0;
            if (g.seedFocused) {
                const wchar_t ch = static_cast<wchar_t>(wp);
                const bool digit = ch >= L'0' && ch <= L'9';
                const bool minus = ch == L'-';
                if (digit || minus) {
                    if (g.seedFresh) {
                        g.seedText.clear();
                        g.seedFresh = false;
                    }
                    if (g.seedText.size() < 21 && (!minus || g.seedText.empty()))
                        g.seedText.push_back(static_cast<char>(ch));
                    repaintNow(hwnd);
                }
                return 0;
            }
            if (g.searchFocused) {
                // Backspace/Enter are handled in WM_KEYDOWN; only printable characters here.
                const wchar_t ch = static_cast<wchar_t>(wp);
                if (ch >= 32 && ch < 127) {
                    if (g.search.size() < 64) g.search.push_back(static_cast<char>(ch));
                    g.scroll = 0;
                    repaintNow(hwnd);
                }
            }
            return 0;
        case WM_SYSCHAR:
            return 0;
        case WM_KILLFOCUS: {
            const HWND next = reinterpret_cast<HWND>(lp);
            if (next && next != hwnd) {
                DWORD pid = 0;
                GetWindowThreadProcessId(next, &pid);
                if (pid == GetCurrentProcessId()) closeFromGui(hwnd, false);  // the game window got focus
            }
            return 0;
        }
        case WM_CLOSE:
            if (gStopping.load()) {
                DestroyWindow(hwnd);
            } else {
                closeFromGui(hwnd, true);
            }
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kTimerId);
            if (g.fontTitle) DeleteObject(g.fontTitle);
            if (g.fontH2) DeleteObject(g.fontH2);
            if (g.fontBody) DeleteObject(g.fontBody);
            if (g.fontBold) DeleteObject(g.fontBold);
            if (g.fontSmall) DeleteObject(g.fontSmall);
            g.fontTitle = g.fontH2 = g.fontBody = g.fontBold = g.fontSmall = nullptr;
            // Delete the DC first so the bitmap is no longer selected and can be freed.
            if (g.memDC) DeleteDC(g.memDC);
            if (g.memBmp) DeleteObject(g.memBmp);
            g.memDC = nullptr;
            g.memBmp = nullptr;
            g.bmpW = g.bmpH = 0;
            g.hwnd = nullptr;
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void guiThreadMain() {
    HINSTANCE hinst = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&guiThreadMain), &hinst);
    g.hinst = hinst;
    constexpr const wchar_t* kClass = L"JettClickGuiWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hinst;
    // UNICODE is not defined on the DLL target, so IDC_ARROW is the ANSI MAKEINTRESOURCE; use LoadCursorA.
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClass;
    const ATOM atom = RegisterClassExW(&wc);
    bool ok = atom != 0;
    if (ok) {
        HWND hwnd = CreateWindowExW(0, kClass, L"Bedrock Anarchy Client", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                    CW_USEDEFAULT, px(1220), px(760), nullptr, nullptr, hinst, nullptr);
        ok = hwnd != nullptr;
        if (ok) {
            gHwnd.store(hwnd);
            SetTimer(hwnd, kTimerId, 200, nullptr);
        }
    }
    if (!ok) logger::error("Jett GUI: could not create the click GUI window (error {})", GetLastError());
    {
        std::lock_guard lock(gReadyMutex);
        gCreateDone = true;
    }
    gReadyCv.notify_all();
    if (ok) {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    gHwnd.store(nullptr);
    gOpen.store(false);
    if (atom) UnregisterClassW(kClass, hinst);
}

}  // namespace

void start() {
    if (gThread.joinable()) return;
    gStopping.store(false);
    {
        std::lock_guard lock(gReadyMutex);
        gCreateDone = false;
    }
    gThread = std::thread([] { guiThreadMain(); });
    std::unique_lock lock(gReadyMutex);
    if (!gReadyCv.wait_for(lock, std::chrono::seconds(3), [] { return gCreateDone; }))
        logger::warn("Jett GUI: window thread did not report ready within 3 seconds");
}

void stop() {
    gStopping.store(true);
    gOpen.store(false);
    if (gThread.joinable()) {
        if (HWND h = gHwnd.load()) PostMessageW(h, WM_CLOSE, 0, 0);
        gThread.join();
    }
}

void setOpen(bool open) {
    if (open) {
        if (!gThread.joinable() || !gHwnd.load()) return;
        if (!gOpen.exchange(true)) PostMessageW(gHwnd.load(), WM_APP_OPEN, 1, 0);
    } else {
        if (gOpen.exchange(false)) {
            if (HWND h = gHwnd.load()) PostMessageW(h, WM_APP_OPEN, 0, 0);
        }
    }
}

bool isOpen() { return gOpen.load(); }

void notifyKeyCaptured() { suppressKeys(500); }

}  // namespace jett::gui
