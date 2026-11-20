#pragma once
#include "unreal.hpp"
#include <json/json.h>
#include <windows.h>

namespace thps12::gaps {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &, Event,
                Diagnostic);
void observe(std::uintptr_t object, std::uintptr_t function);
void update_progress(const Json::Value &snapshot);
void tick(bool isolated, const std::string &world, std::uintptr_t world_object);
void draw(std::uintptr_t canvas);
bool captures_key(WPARAM key);
void key(WPARAM key);
void shortcut(bool down, std::uint64_t now_ms);
void cancel_shortcut();
bool captures_mouse(int x, int y);
bool hover(int x, int y);
void mouse(int x, int y);
WORD mask_pad(WORD buttons);
void pad(WORD pressed);
std::string caption();
} // namespace thps12::gaps
