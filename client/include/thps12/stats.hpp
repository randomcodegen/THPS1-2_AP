#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::stats {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &, Event,
                Diagnostic);
void tick(bool isolated, std::uintptr_t world);
} // namespace thps12::stats
