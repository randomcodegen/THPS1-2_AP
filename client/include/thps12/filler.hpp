#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::filler {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
using SubState = void *(*)(void *);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &, Event,
                Diagnostic, SubState);
void tick(bool isolated, bool classic, std::uintptr_t world);
void restart_timer(void *mode, void (*original)(void *));
} // namespace thps12::filler
