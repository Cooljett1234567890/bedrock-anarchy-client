#pragma once
// Registration API for the Jett add-on modules (Block ESP, Xray, pearl ESP, click GUI).
// Upstream only calls these functions from the minimum registration points.
#include <cstdint>
#include <memory>
#include <string>

#include "modules/jett/Config.h"

namespace sdk {
class LevelRenderer;
class ScreenContext;
}  // namespace sdk

namespace jett {

// Game thread (Bot::start / Bot::stop).
void init();
void shutdown();

// Game thread, from the game hooks: every frame / every client tick / inside the level render hook.
void onFrame();
void onTick();
void render(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen);

// Config state shared between the game thread (owner of baritone::Settings) and the GUI thread.
std::shared_ptr<const Config> currentConfig();
void pushConfig(Config cfg);
uint64_t configVersion();

// Auto Mine / module status shown in the GUI.
std::string statusText();
void setStatus(std::string text);

// Key polling suppression while the GUI captures a new keybind.
void suppressKeys(uint32_t milliseconds);

// Human-readable name of a virtual-key code.
std::string keyName(int vk);

// Click GUI (runs on its own Win32 window/message thread inside the DLL).
namespace gui {
void start();
void stop();
void setOpen(bool open);
bool isOpen();
void notifyKeyCaptured();
}  // namespace gui

// ESP scanner/renderer (Esp.cpp).
void tickEsp();
void renderEsp(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen);

}  // namespace jett
