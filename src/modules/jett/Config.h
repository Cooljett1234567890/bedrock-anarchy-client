#pragma once
// Jett modules configuration. The live values live in baritone::Settings (settings.txt);
// this struct is the thread-safe copy exchanged between the game thread and the GUI.
#include <cstdint>
#include <string>
#include <vector>

namespace jett {

struct Rgb {
    int r = 255, g = 255, b = 255;
    bool operator==(const Rgb&) const = default;
};

struct Config {
    // Seed Mode (global toggle): OFF = original live chunk-snapshot scan for base hunting and
    // mining alike; ON = mining ore view keyed to `seed` (both Block ESP and Xray show the
    // Xray/ore block list instead of the Block ESP categories).
    bool seedMode = false;
    int64_t seed = -2537589530939630286;

    // Block ESP
    bool blockEsp = false;
    int blockEspKey = 0x75;  // VK_F6
    int blockEspMaxDistance = 96;

    bool espContainers = true;
    Rgb espContainersColor{255, 170, 0};
    int espContainersMaxDistance = 96;
    std::vector<std::string> espContainersBlocks{"minecraft:chest", "minecraft:trapped_chest", "minecraft:ender_chest",
                                                 "minecraft:barrel"};

    bool espShulkers = true;
    Rgb espShulkersColor{170, 90, 255};
    int espShulkersMaxDistance = 96;
    std::vector<std::string> espShulkerBlocks{
        "minecraft:undyed_shulker_box",  "minecraft:white_shulker_box",      "minecraft:orange_shulker_box",
        "minecraft:magenta_shulker_box", "minecraft:light_blue_shulker_box", "minecraft:yellow_shulker_box",
        "minecraft:lime_shulker_box",    "minecraft:pink_shulker_box",       "minecraft:gray_shulker_box",
        "minecraft:light_gray_shulker_box", "minecraft:cyan_shulker_box",    "minecraft:purple_shulker_box",
        "minecraft:blue_shulker_box",    "minecraft:brown_shulker_box",      "minecraft:green_shulker_box",
        "minecraft:red_shulker_box",     "minecraft:black_shulker_box"};

    bool espBudding = true;
    Rgb espBuddingColor{255, 60, 220};
    int espBuddingMaxDistance = 96;
    std::vector<std::string> espBuddingBlocks{"minecraft:budding_amethyst"};

    bool espCustom = false;
    Rgb espCustomColor{80, 255, 120};
    int espCustomMaxDistance = 64;
    std::vector<std::string> espCustomBlocks{};

    bool espWater = true;
    Rgb espWaterColor{60, 150, 255};
    int espWaterMaxDistance = 48;
    bool espWaterUndergroundOnly = true;
    int espWaterMinY = -64;
    int espWaterMaxY = 32;
    int espWaterMaxBody = 24;

    // Xray (through-wall highlight of the selected blocks)
    bool xray = false;
    int xrayKey = 0x76;  // VK_F7
    int xrayMaxDistance = 96;
    std::vector<std::string> xrayBlocks{
        "minecraft:diamond_ore",          "minecraft:deepslate_diamond_ore",   "minecraft:ancient_debris",
        "minecraft:emerald_ore",          "minecraft:deepslate_emerald_ore",   "minecraft:gold_ore",
        "minecraft:deepslate_gold_ore",   "minecraft:iron_ore",                "minecraft:deepslate_iron_ore",
        "minecraft:coal_ore",             "minecraft:deepslate_coal_ore",      "minecraft:lapis_ore",
        "minecraft:deepslate_lapis_ore",  "minecraft:redstone_ore",            "minecraft:deepslate_redstone_ore",
        "minecraft:chest"};

    // Ender pearl ESP
    bool pearlEsp = false;
    int pearlEspKey = 0x77;  // VK_F8
    Rgb pearlColor{0, 230, 200};
    int pearlMaxDistance = 64;

    // Click GUI
    int guiKey = 0xA1;  // VK_RSHIFT

    bool operator==(const Config&) const = default;
};

// Game thread: copy baritone::Settings into a Config / write a Config back to Settings.
Config readSettings();
void applySettings(const Config& cfg);

std::string normalizeBlock(std::string name);
std::string stripNamespace(const std::string& name);

// Cheap key that changes whenever block classification or water filtering inputs change.
std::string classificationKey(const Config& cfg);

}  // namespace jett
