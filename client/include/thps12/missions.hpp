#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::missions {
using Event = void (*)(void *, void *, void *);
using Query = bool (*)(void *, void *);
using LatestQuery = bool (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
using Collect = void (*)(void *, void *);
using InternalComplete = void (*)(void *, void *, void *, std::uint8_t, const void *);
using StatCounts = void (*)(void *, void *, int *, int *);
using SoftCopy = void *(*)(void *, const void *);
using GapRecord = void (*)(void *, void *, void *);
using GapCount = int (*)(void *, void *);
using SaveReady = bool (*)(void *);
void initialize(const unreal::Names *names, std::uintptr_t objects, const Json::Value &profile,
                Event event, Diagnostic diagnostic, Collect stat_collect = nullptr);
// Called on the game thread
void tick(bool isolated, const std::string &world, std::uintptr_t world_object = 0);
void draw_pickups(std::uintptr_t canvas, bool stats, bool symbols);
void remember_system(void *system);
void configure_progress(Query, InternalComplete, SoftCopy, std::uintptr_t empty_tag);
void configure_gap_progress(GapRecord, GapCount, SaveReady);
bool classic_active();
bool restoring();
void dispatch(void *object, void *function, void *parameters, void *result, bool script,
              Event original);
void complete(void *system, void *goal, void *context, Event original);
void complete_internal(void *system, void *goal, void *context, std::uint8_t silent,
                       const void *tag, InternalComplete original, void (*release)(void *));
void stat_counts(void *map, void *skater, int *earned, int *total, StatCounts original);
void gap_recorded(void *system, void *gap, void *player_state);
bool completed(void *system, void *goal, Query original);
bool latest_completed(void *system, void *goal, void *context, LatestQuery original);
} // namespace thps12::missions
