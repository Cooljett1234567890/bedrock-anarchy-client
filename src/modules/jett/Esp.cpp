// Block ESP, Xray and pearl ESP: reads the base's chunk snapshot (WorldTracker), caches one
// scan per chunk and draws through-wall outline boxes from the base's renderLevel hook.
#include "modules/jett/Internal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "baritone/world/BlockProps.h"
#include "baritone/world/BlockStateInterface.h"
#include "baritone/world/WorldSnapshot.h"
#include "core/Bot.h"
#include "platform/WorldTracker.h"
#include "sdk/Render.h"

namespace jett {

namespace {

using baritone::BlockRegistry;
using baritone::BlockStateInterface;
using baritone::BlockType;
using baritone::ChunkData;
using baritone::Section;
using baritone::StateId;
using baritone::Vec3d;
using baritone::WorldSnapshot;

constexpr uint8_t kContainers = 1;
constexpr uint8_t kShulkers = 2;
constexpr uint8_t kBudding = 4;
constexpr uint8_t kCustom = 8;
constexpr uint8_t kWater = 16;
constexpr uint8_t kXray = 32;

// Water flood fill stops here. The GUI slider for the largest allowed body goes to 128, so
// every component bigger than 128 is stored as kWaterCap ("large natural body").
constexpr int kWaterCap = 129;
constexpr std::size_t kMaxBoxes = 2000;
constexpr int kMaxChunksPerTick = 4;
constexpr double kScanBudgetMs = 4.0;

struct RenderBox {
    double x0, y0, z0, x1, y1, z1;
    sdk::Color color;
    float width;
};

struct Hit {
    int32_t x, y, z;
    StateId id = 0;
    uint16_t waterSize = 0;
    uint8_t mask = 0;
};

struct CacheEntry {
    std::weak_ptr<const ChunkData> chunk;
    uint32_t revision = 0;
    std::vector<Hit> hits;
};

std::mutex gRenderMutex;
std::shared_ptr<const std::vector<RenderBox>> gRenderBoxes = std::make_shared<const std::vector<RenderBox>>();

std::unordered_map<int64_t, CacheEntry> gCache;
uint64_t gTick = 0;

std::array<uint32_t, 65536> gClassStamp{};
std::array<uint8_t, 65536> gClassMask{};
uint32_t gClassGen = 1;
std::unordered_map<std::string, uint8_t> gNameMask;
std::string gClassKeySeen;
bool gClassInit = false;

sdk::Color toColor(const Rgb& c, float alpha = 0.9f) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, alpha};
}

uint32_t packColorKey(const sdk::Color& c) {
    auto q = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (q(c.r) << 24) | (q(c.g) << 16) | (q(c.b) << 8) | q(c.a);
}

void rebuildClassification(const Config& c) {
    gNameMask.clear();
    auto add = [](const std::vector<std::string>& list, uint8_t bit) {
        for (const auto& raw : list) gNameMask[normalizeBlock(raw)] |= bit;
    };
    add(c.espContainersBlocks, kContainers);
    add(c.espShulkerBlocks, kShulkers);
    add(c.espBuddingBlocks, kBudding);
    add(c.espCustomBlocks, kCustom);
    add(c.xrayBlocks, kXray);
    ++gClassGen;
    if (gClassGen == 0) {
        gClassStamp.fill(0);
        gClassGen = 1;
    }
}

uint8_t classOf(StateId id) {
    if (id == 0) return 0;
    if (gClassStamp[id] == gClassGen) return gClassMask[id];
    uint8_t mask = 0;
    const auto& props = BlockRegistry::get().props(id);
    if (auto it = gNameMask.find(props.name); it != gNameMask.end()) mask |= it->second;
    // Only still water blocks with liquid_depth 0 are sources. Waterlogged blocks are not.
    if (props.name == "minecraft:water" && props.fluidLevel == 0) mask |= kWater;
    gClassStamp[id] = gClassGen;
    gClassMask[id] = mask;
    return mask;
}

struct WaterBounds {
    int lo, hi;  // inclusive
};

WaterBounds waterBounds(const Config& c, const WorldSnapshot& w) {
    const int worldLo = w.minY(), worldHi = w.maxY() - 1;
    if (!c.espWaterUndergroundOnly) return {worldLo, worldHi};
    int lo = std::min(c.espWaterMinY, c.espWaterMaxY);
    int hi = std::max(c.espWaterMinY, c.espWaterMaxY);
    return {std::clamp(lo, worldLo, worldHi), std::clamp(hi, worldLo, worldHi)};
}

// 25 bits each for x/z (Minecraft's ±30M fits with margin) and 12 bits for y + 2048.
uint64_t packPos(int x, int y, int z) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0x1FFFFFFu) << 37) |
           (static_cast<uint64_t>(static_cast<uint32_t>(z) & 0x1FFFFFFu) << 12) |
           (static_cast<uint64_t>(static_cast<uint32_t>(y + 2048) & 0xFFFu));
}

void unpackPos(uint64_t k, int& x, int& y, int& z) {
    x = static_cast<int>((k >> 37) & 0x1FFFFFFu);
    if (x & 0x1000000) x -= 0x2000000;
    z = static_cast<int>((k >> 12) & 0x1FFFFFFu);
    if (z & 0x1000000) z -= 0x2000000;
    y = static_cast<int>(k & 0xFFFu) - 2048;
}

bool isWaterAt(BlockStateInterface& bsi, int x, int y, int z) {
    if (y < bsi.minY() || y >= bsi.maxY()) return false;
    const auto& p = bsi.props(x, y, z);
    return p.type == BlockType::Water && p.name == "minecraft:water";
}

std::vector<Hit> scanChunk(const std::shared_ptr<const WorldSnapshot>& world, const ChunkData& chunk,
                           const WaterBounds& bounds) {
    std::vector<Hit> hits;
    std::unordered_map<uint64_t, StateId> waterSources;
    const int minY = chunk.minY();
    const int baseX = chunk.cx() << 4;
    const int baseZ = chunk.cz() << 4;
    for (int s = 0; s < chunk.numSections(); ++s) {
        const Section* sec = chunk.section(s);
        if (!sec) continue;
        for (int ly = 0; ly < 16; ++ly) {
            const int y = minY + (s << 4) + ly;
            const int rowBase = ly << 8;
            for (int z = 0; z < 16; ++z) {
                const int colBase = rowBase | (z << 4);
                for (int x = 0; x < 16; ++x) {
                    const StateId id = sec->ids[colBase | x];
                    if (id == 0) continue;
                    const uint8_t mask = classOf(id);
                    if (!mask) continue;
                    const int wx = baseX + x, wz = baseZ + z;
                    const uint8_t nonWater = static_cast<uint8_t>(mask & ~kWater);
                    if (nonWater) hits.push_back({wx, y, wz, id, 0, nonWater});
                    if ((mask & kWater) && y >= bounds.lo && y <= bounds.hi)
                        waterSources.emplace(packPos(wx, y, wz), id);
                }
            }
        }
    }
    if (waterSources.empty()) return hits;

    // Classify water sources by connected component size (bounded flood fill). Runs only when
    // the chunk is (re)scanned, never in the render path.
    BlockStateInterface bsi(world);
    static constexpr int kDx[6] = {1, -1, 0, 0, 0, 0};
    static constexpr int kDy[6] = {0, 0, 1, -1, 0, 0};
    static constexpr int kDz[6] = {0, 0, 0, 0, 1, -1};
    std::queue<uint64_t> q;
    std::unordered_set<uint64_t> visited;
    while (!waterSources.empty()) {
        auto seedIt = waterSources.begin();
        const uint64_t seed = seedIt->first;
        const StateId seedId = seedIt->second;
        waterSources.erase(seedIt);
        std::vector<std::pair<uint64_t, StateId>> component;
        component.emplace_back(seed, seedId);
        visited.clear();
        visited.reserve(static_cast<std::size_t>(kWaterCap) * 2);
        while (!q.empty()) q.pop();
        visited.insert(seed);
        q.push(seed);
        int size = 0;
        while (!q.empty() && size < kWaterCap) {
            const uint64_t k = q.front();
            q.pop();
            ++size;
            int x, y, z;
            unpackPos(k, x, y, z);
            if (auto it = waterSources.find(k); it != waterSources.end()) {
                component.emplace_back(k, it->second);
                waterSources.erase(it);
            }
            for (int d = 0; d < 6; ++d) {
                const int nx = x + kDx[d], ny = y + kDy[d], nz = z + kDz[d];
                const uint64_t nk = packPos(nx, ny, nz);
                if (visited.contains(nk)) continue;
                if (!isWaterAt(bsi, nx, ny, nz)) continue;
                visited.insert(nk);
                q.push(nk);
            }
        }
        const auto storedSize = static_cast<uint16_t>(std::min(size, kWaterCap));
        for (const auto& [k, id] : component) {
            int x, y, z;
            unpackPos(k, x, y, z);
            hits.push_back({x, y, z, id, storedSize, kWater});
        }
    }
    return hits;
}

struct XrayStyle {
    const char* contains;
    Rgb color;
};

Rgb xrayColorForName(const std::string& name) {
    static constexpr std::array<XrayStyle, 11> styles{{
        {"diamond", {80, 220, 255}},
        {"emerald", {60, 255, 120}},
        {"ancient_debris", {190, 130, 90}},
        {"netherite", {190, 130, 90}},
        {"gold", {255, 205, 60}},
        {"iron", {235, 195, 165}},
        {"coal", {110, 115, 130}},
        {"lapis", {70, 110, 255}},
        {"redstone", {255, 70, 70}},
        {"copper", {255, 140, 80}},
        {"quartz", {240, 230, 215}},
    }};
    for (const auto& style : styles)
        if (name.find(style.contains) != std::string::npos) return style.color;
    if (name.find("chest") != std::string::npos || name.find("barrel") != std::string::npos ||
        name.find("shulker") != std::string::npos || name.find("hopper") != std::string::npos)
        return {255, 160, 40};
    return {240, 240, 240};
}

void addBox(std::vector<RenderBox>& out, int x, int y, int z, const Rgb& rgb, float alpha, double expand,
            float width) {
    out.push_back({x - expand, y - expand, z - expand, x + 1 + expand, y + 1 + expand, z + 1 + expand,
                   toColor(rgb, alpha), width});
}

}  // namespace

void tickEsp() {
    ++gTick;
    const auto cfg = currentConfig();
    const auto world = platform::WorldTracker::get().snapshot();
    auto boxes = std::make_shared<std::vector<RenderBox>>();
    const bool active = world && (cfg->blockEsp || cfg->xray || cfg->pearlEsp);
    if (!active) {
        std::lock_guard lock(gRenderMutex);
        gRenderBoxes = boxes;
        return;
    }

    const auto player = Bot::get().player().position();

    // Pearl ESP uses the base's per-tick entity cache (no extra game reads).
    if (cfg->pearlEsp) {
        const double limit = static_cast<double>(cfg->pearlMaxDistance);
        for (const auto& e : Bot::get().player().entities()) {
            if (boxes->size() >= kMaxBoxes) break;
            const bool pearl = e.type == "minecraft:ender_pearl" || (e.isItem && e.itemName == "minecraft:ender_pearl");
            if (!pearl) continue;
            const double dx = e.position.x - player.x, dy = e.position.y - player.y, dz = e.position.z - player.z;
            if (dx * dx + dy * dy + dz * dz > limit * limit) continue;
            boxes->push_back({e.position.x - 0.32, e.position.y, e.position.z - 0.32, e.position.x + 0.32,
                              e.position.y + 0.68, e.position.z + 0.32, toColor(cfg->pearlColor, 0.95f), 0.03f});
        }
    }

    if (world && (cfg->blockEsp || cfg->xray)) {
        const std::string key = classificationKey(*cfg);
        if (!gClassInit || key != gClassKeySeen) {
            gClassInit = true;
            gClassKeySeen = key;
            rebuildClassification(*cfg);
            gCache.clear();
        }

        const double maxRange = std::max(cfg->blockEsp ? static_cast<double>(cfg->blockEspMaxDistance) : 0.0,
                                         cfg->xray ? static_cast<double>(cfg->xrayMaxDistance) : 0.0);
        const int radius = static_cast<int>(std::ceil(maxRange / 16.0)) + 1;
        const int pcx = static_cast<int>(std::floor(player.x)) >> 4;
        const int pcz = static_cast<int>(std::floor(player.z)) >> 4;
        const WaterBounds bounds = waterBounds(*cfg, *world);

        for (auto it = gCache.begin(); it != gCache.end();) {
            const int cx = static_cast<int>(it->first >> 32);
            const int cz = static_cast<int>(static_cast<int32_t>(it->first & 0xFFFFFFFF));
            if (it->second.chunk.expired() || std::max(std::abs(cx - pcx), std::abs(cz - pcz)) > radius + 2)
                it = gCache.erase(it);
            else
                ++it;
        }

        struct Candidate {
            int cx, cz;
            double dist2;
        };
        std::vector<Candidate> candidates;
        if (maxRange > 0) {
            for (const auto& [cx, cz] : world->loadedChunks()) {
                if (std::abs(cx - pcx) > radius || std::abs(cz - pcz) > radius) continue;
                const double dx = static_cast<double>((cx << 4) + 8) - player.x;
                const double dz = static_cast<double>((cz << 4) + 8) - player.z;
                candidates.push_back({cx, cz, dx * dx + dz * dz});
            }
            std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return a.dist2 < b.dist2; });
        }

        const auto start = std::chrono::steady_clock::now();
        int scanned = 0;
        for (const auto& cand : candidates) {
            if (scanned >= kMaxChunksPerTick) break;
            auto chunk = world->chunk(cand.cx, cand.cz);
            if (!chunk) continue;
            const int64_t ck = WorldSnapshot::key(cand.cx, cand.cz);
            if (auto it = gCache.find(ck);
                it != gCache.end() && it->second.revision == chunk->revision() && it->second.chunk.lock() == chunk)
                continue;
            if (scanned > 0) {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                if (ms > kScanBudgetMs) break;
            }
            CacheEntry& entry = gCache[ck];
            entry.chunk = chunk;
            entry.revision = chunk->revision();
            entry.hits = scanChunk(world, *chunk, bounds);
            ++scanned;
        }

        // Build this tick's render list from the per-chunk cache, applying current settings.
        /*
         * Seed Mode ON (mining): both Block ESP and Xray render the Xray/ore block list only,
         * within the active module distance(s); the Block ESP categories are hidden.
         * Seed Mode OFF (base hunting, default): original behaviour, Block ESP categories plus Xray.
         * The seed itself is stored/displayed (jettSeed) but Bedrock 26.70 has no verified public
         * ore-generation algorithm, so the mining view still reads the authoritative live chunk
         * snapshot (loaded chunks always contain the real blocks). See STATE.md.
         */
        const auto& registry = BlockRegistry::get();
        const bool seedMode = cfg->seedMode;
        const double espGlobal = cfg->blockEsp ? static_cast<double>(cfg->blockEspMaxDistance) : 0.0;
        const double xrayRange = cfg->xray ? static_cast<double>(cfg->xrayMaxDistance) * cfg->xrayMaxDistance : -1.0;
        double miningRange = 0.0;
        if (seedMode) {
            if (cfg->xray) miningRange = std::max(miningRange, static_cast<double>(cfg->xrayMaxDistance));
            if (cfg->blockEsp) miningRange = std::max(miningRange, static_cast<double>(cfg->blockEspMaxDistance));
        }
        const double miningRange2 = miningRange * miningRange;
        for (const auto& [ck, entry] : gCache) {
            if (boxes->size() >= kMaxBoxes) break;
            (void)ck;
            if (entry.chunk.expired()) continue;
            for (const Hit& h : entry.hits) {
                if (boxes->size() >= kMaxBoxes) break;
                const double dx = h.x + 0.5 - player.x, dy = h.y + 0.5 - player.y, dz = h.z + 0.5 - player.z;
                const double dist2 = dx * dx + dy * dy + dz * dz;
                const double dist = std::sqrt(dist2);
                const float width = static_cast<float>(std::clamp(dist * 0.0022, 0.022, 0.14));
                auto within = [&](int limit) {
                    const double r = std::min(espGlobal, static_cast<double>(limit));
                    return r > 0 && dist2 <= r * r;
                };
                bool drawn = false;
                if (!seedMode) {
                    if (!drawn && (h.mask & kContainers) && cfg->espContainers && within(cfg->espContainersMaxDistance)) {
                        addBox(*boxes, h.x, h.y, h.z, cfg->espContainersColor, 0.9f, 0.002, width);
                        drawn = true;
                    }
                    if (!drawn && (h.mask & kShulkers) && cfg->espShulkers && within(cfg->espShulkersMaxDistance)) {
                        addBox(*boxes, h.x, h.y, h.z, cfg->espShulkersColor, 0.9f, 0.002, width);
                        drawn = true;
                    }
                    if (!drawn && (h.mask & kBudding) && cfg->espBudding && within(cfg->espBuddingMaxDistance)) {
                        addBox(*boxes, h.x, h.y, h.z, cfg->espBuddingColor, 0.9f, 0.002, width);
                        drawn = true;
                    }
                    if (!drawn && (h.mask & kCustom) && cfg->espCustom && within(cfg->espCustomMaxDistance)) {
                        addBox(*boxes, h.x, h.y, h.z, cfg->espCustomColor, 0.9f, 0.002, width);
                        drawn = true;
                    }
                    if ((h.mask & kWater) && cfg->espWater && within(cfg->espWaterMaxDistance)) {
                        bool inRange = true;
                        if (cfg->espWaterUndergroundOnly)
                            inRange = h.y >= bounds.lo && h.y <= bounds.hi;
                        if (inRange && h.waterSize <= cfg->espWaterMaxBody) {
                            addBox(*boxes, h.x, h.y, h.z, cfg->espWaterColor, 0.85f, 0.002, width);
                            drawn = true;
                        }
                    }
                }
                if (!(h.mask & kXray)) continue;
                const bool showOre = seedMode ? (miningRange > 0 && dist2 <= miningRange2)
                                              : (!drawn && xrayRange >= 0 && dist2 <= xrayRange);
                if (showOre) {
                    const Rgb rgb = xrayColorForName(registry.props(h.id).name);
                    addBox(*boxes, h.x, h.y, h.z, rgb, 0.95f, 0.003, width * 1.35f);
                }
            }
        }
    }

    std::lock_guard lock(gRenderMutex);
    gRenderBoxes = std::move(boxes);
}

void renderEsp(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen) {
    if (!renderer || !screen) return;
    std::shared_ptr<const std::vector<RenderBox>> boxes;
    {
        std::lock_guard lock(gRenderMutex);
        boxes = gRenderBoxes;
    }
    if (!boxes || boxes->empty()) return;
    sdk::Tessellator* tess = screen->tessellator();
    sdk::ShaderColor* shader = screen->shaderColor();
    if (!tess || !shader) return;
    sdk::MaterialPtr* overlay = sdk::material("ui_fill_color");  // blended, depth test off
    if (!overlay) return;
    const sdk::Vec3 origin = renderer->origin();

    struct RestoreColor {
        sdk::ShaderColor* target;
        sdk::Color saved;
        ~RestoreColor() { target->set(saved); }
    } restore{shader, shader->color};

    std::map<uint32_t, std::vector<const RenderBox*>> batches;
    for (const RenderBox& box : *boxes) batches[packColorKey(box.color)].push_back(&box);

    auto put = [&](const Vec3d& v, const sdk::Color& c) {
        tess->color(c);
        tess->vertex(static_cast<float>(v.x - origin.x), static_cast<float>(v.y - origin.y),
                     static_cast<float>(v.z - origin.z));
    };
    static constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                          {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& [key, batch] : batches) {
        (void)key;
        const sdk::Color color = batch.front()->color;
        shader->set(color);
        tess->begin(sdk::Primitive::Quad, static_cast<int>(batch.size()) * 12 * 16);
        for (const RenderBox* box : batch) {
            const Vec3d v[8] = {{box->x0, box->y0, box->z0}, {box->x1, box->y0, box->z0}, {box->x1, box->y0, box->z1},
                                {box->x0, box->y0, box->z1}, {box->x0, box->y1, box->z0}, {box->x1, box->y1, box->z0},
                                {box->x1, box->y1, box->z1}, {box->x0, box->y1, box->z1}};
            for (const auto& edge : kEdges) {
                Vec3d d = v[edge[1]] - v[edge[0]];
                const double len = std::sqrt(d.lengthSq());
                if (len < 1e-6) continue;
                d = d * (1.0 / len);
                Vec3d side = std::fabs(d.y) > 0.99 ? Vec3d{1, 0, 0} : Vec3d{-d.z, 0, d.x};
                side = side * (1.0 / std::sqrt(side.lengthSq()));
                const Vec3d up{d.y * side.z - d.z * side.y, d.z * side.x - d.x * side.z, d.x * side.y - d.y * side.x};
                for (const Vec3d& n : {side, up}) {
                    const Vec3d o = n * (static_cast<double>(box->width) * 0.5);
                    const Vec3d q[4] = {v[edge[0]] - o, v[edge[1]] - o, v[edge[1]] + o, v[edge[0]] + o};
                    for (int k = 0; k < 4; ++k) put(q[k], color);
                    for (int k = 3; k >= 0; --k) put(q[k], color);
                }
            }
        }
        sdk::renderMeshImmediately(screen, tess, overlay);
    }
}

}  // namespace jett
