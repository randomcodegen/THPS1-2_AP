#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::options {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &profile, Event,
                Diagnostic);
void observe(std::uintptr_t object, std::uintptr_t function);
bool block_list(std::uintptr_t object, std::uintptr_t function);
void tick();
} // namespace thps12::options
