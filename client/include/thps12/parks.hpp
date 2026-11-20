#pragma once
#include "thps12/unreal.hpp"
#include <json/json.h>

namespace thps12::parks {
using Diagnostic = void (*)(const char *, const std::string &);
using Query = bool (*)(void *, void *);
using Count = int (*)(void *, void *);
using Dialogs = void *(*)(void *, void *, void *);
using SoftStart = void (*)(void *, void *, const void *, bool, bool);
using NameStart = void (*)(void *, void *, std::uint64_t, bool);
using ParkStart = void (*)(void *, void *, void *, bool);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &,
                void (*)(void *), Diagnostic);
void tick(bool isolated, const std::string &world, bool skater_ready = true);
bool unlocked(void *system, void *map, Query original);
int remaining(void *system, void *map, Count original);
void *unlock_dialogs(void *maps, void *result, void *context, Dialogs original);
void start_soft(void *controller, void *options, const void *map, bool listen, bool reload,
                SoftStart original);
void start_name(void *controller, void *options, std::uint64_t map, bool listen,
                NameStart original);
void start_park(void *controller, void *options, void *map, bool listen, ParkStart original);
} // namespace thps12::parks
