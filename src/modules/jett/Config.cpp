#include "modules/jett/Config.h"

#include <algorithm>
#include <cctype>

#include "baritone/Settings.h"

namespace jett {

namespace {

Rgb fromBaritone(const baritone::Color& c) { return {c.r, c.g, c.b}; }
baritone::Color toBaritone(const Rgb& c) { return {c.r, c.g, c.b}; }

void addList(std::string& out, const char* tag, const std::vector<std::string>& list) {
    out += tag;
    out += '=';
    for (const auto& s : list) {
        out += s;
        out += ',';
    }
    out += '\n';
}

}  // namespace

std::string normalizeBlock(std::string name) {
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name.find(':') == std::string::npos) name = "minecraft:" + name;
    return name;
}

std::string stripNamespace(const std::string& name) {
    if (name.starts_with("minecraft:")) return name.substr(10);
    return name;
}

Config readSettings() {
    const auto& s = baritone::Settings::get();
    Config c;
    c.seedMode = s.jettSeedMode;
    c.seed = s.jettSeed;
    c.blockEsp = s.jettBlockEsp;
    c.blockEspKey = s.jettBlockEspKey;
    c.blockEspMaxDistance = s.jettBlockEspMaxDistance;

    c.espContainers = s.jettEspContainers;
    c.espContainersColor = fromBaritone(s.jettEspContainersColor);
    c.espContainersMaxDistance = s.jettEspContainersMaxDistance;
    c.espContainersBlocks = s.jettEspContainersBlocks;

    c.espShulkers = s.jettEspShulkers;
    c.espShulkersColor = fromBaritone(s.jettEspShulkersColor);
    c.espShulkersMaxDistance = s.jettEspShulkersMaxDistance;
    c.espShulkerBlocks = s.jettEspShulkerBlocks;

    c.espBudding = s.jettEspBudding;
    c.espBuddingColor = fromBaritone(s.jettEspBuddingColor);
    c.espBuddingMaxDistance = s.jettEspBuddingMaxDistance;
    c.espBuddingBlocks = s.jettEspBuddingBlocks;

    c.espCustom = s.jettEspCustom;
    c.espCustomColor = fromBaritone(s.jettEspCustomColor);
    c.espCustomMaxDistance = s.jettEspCustomMaxDistance;
    c.espCustomBlocks = s.jettEspCustomBlocks;

    c.espWater = s.jettEspWater;
    c.espWaterColor = fromBaritone(s.jettEspWaterColor);
    c.espWaterMaxDistance = s.jettEspWaterMaxDistance;
    c.espWaterUndergroundOnly = s.jettEspWaterUndergroundOnly;
    c.espWaterMinY = s.jettEspWaterMinY;
    c.espWaterMaxY = s.jettEspWaterMaxY;
    c.espWaterMaxBody = s.jettEspWaterMaxBody;

    c.xray = s.jettXray;
    c.xrayKey = s.jettXrayKey;
    c.xrayMaxDistance = s.jettXrayMaxDistance;
    c.xrayBlocks = s.jettXrayBlocks;

    c.pearlEsp = s.jettPearlEsp;
    c.pearlEspKey = s.jettPearlEspKey;
    c.pearlColor = fromBaritone(s.jettPearlColor);
    c.pearlMaxDistance = s.jettPearlMaxDistance;

    c.guiKey = s.jettGuiKey;
    return c;
}

void applySettings(const Config& c) {
    auto& s = baritone::Settings::get();
    s.jettSeedMode = c.seedMode;
    s.jettSeed = c.seed;
    s.jettBlockEsp = c.blockEsp;
    s.jettBlockEspKey = c.blockEspKey;
    s.jettBlockEspMaxDistance = c.blockEspMaxDistance;

    s.jettEspContainers = c.espContainers;
    s.jettEspContainersColor = toBaritone(c.espContainersColor);
    s.jettEspContainersMaxDistance = c.espContainersMaxDistance;
    s.jettEspContainersBlocks = c.espContainersBlocks;

    s.jettEspShulkers = c.espShulkers;
    s.jettEspShulkersColor = toBaritone(c.espShulkersColor);
    s.jettEspShulkersMaxDistance = c.espShulkersMaxDistance;
    s.jettEspShulkerBlocks = c.espShulkerBlocks;

    s.jettEspBudding = c.espBudding;
    s.jettEspBuddingColor = toBaritone(c.espBuddingColor);
    s.jettEspBuddingMaxDistance = c.espBuddingMaxDistance;
    s.jettEspBuddingBlocks = c.espBuddingBlocks;

    s.jettEspCustom = c.espCustom;
    s.jettEspCustomColor = toBaritone(c.espCustomColor);
    s.jettEspCustomMaxDistance = c.espCustomMaxDistance;
    s.jettEspCustomBlocks = c.espCustomBlocks;

    s.jettEspWater = c.espWater;
    s.jettEspWaterColor = toBaritone(c.espWaterColor);
    s.jettEspWaterMaxDistance = c.espWaterMaxDistance;
    s.jettEspWaterUndergroundOnly = c.espWaterUndergroundOnly;
    s.jettEspWaterMinY = c.espWaterMinY;
    s.jettEspWaterMaxY = c.espWaterMaxY;
    s.jettEspWaterMaxBody = c.espWaterMaxBody;

    s.jettXray = c.xray;
    s.jettXrayKey = c.xrayKey;
    s.jettXrayMaxDistance = c.xrayMaxDistance;
    s.jettXrayBlocks = c.xrayBlocks;

    s.jettPearlEsp = c.pearlEsp;
    s.jettPearlEspKey = c.pearlEspKey;
    s.jettPearlColor = toBaritone(c.pearlColor);
    s.jettPearlMaxDistance = c.pearlMaxDistance;

    s.jettGuiKey = c.guiKey;
}

std::string classificationKey(const Config& c) {
    std::string out;
    out += "seedmode=" + std::to_string(c.seedMode) + '\n';
    out += "seed=" + std::to_string(c.seed) + '\n';
    addList(out, "cont", c.espContainersBlocks);
    addList(out, "shulk", c.espShulkerBlocks);
    addList(out, "bud", c.espBuddingBlocks);
    addList(out, "custom", c.espCustomBlocks);
    addList(out, "xray", c.xrayBlocks);
    out += "water=" + std::to_string(c.espWaterUndergroundOnly) + ',' + std::to_string(c.espWaterMinY) + ',' +
           std::to_string(c.espWaterMaxY) + '\n';
    return out;
}

}  // namespace jett
