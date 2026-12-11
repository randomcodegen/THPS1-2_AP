#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::commerce {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
using Grant = void (*)(void *, void *, std::uint8_t *);
using CanGrant = bool (*)(void *, void *, std::uint8_t *);
using Award = int (*)(void *, void *);
using Count = int (*)(void *, void *);
using Limit = bool (*)(void *, void *);
using Update = bool (*)(void *, void *, void *);
using EpicUpdate = bool (*)(void *, void *, void *, void *);
using Availability = bool (*)(void *, void *, std::uint8_t *);
using Purchase = bool (*)(void *, void *);
using SaveReady = bool (*)(void *);
void initialize(const unreal::Names *, std::uintptr_t, const Json::Value &, Event, Diagnostic,
                SaveReady, void (*release)(void *));
void tick(bool isolated, std::uintptr_t world, bool custom_ready = false);
bool starter_rewards_ready(std::uintptr_t world);
void observe(std::uintptr_t object, std::uintptr_t function = 0);
void update_challenge_markers(const Json::Value &snapshot);
bool override_cash_refresh(std::uintptr_t object, std::uintptr_t function);
void grant(void *, void *, std::uint8_t *, Grant);
void grant_variable(void *, void *, std::uint8_t *, Grant);
bool can_grant(void *, void *, std::uint8_t *, CanGrant);
int award(void *, void *, Award);
int count(void *, void *, Count);
bool at_limit(void *, void *, Limit);
bool has_open_requirements(void *, void *, Limit);
bool update(void *, void *, void *, Update);
bool update_epic(void *, void *, void *, void *, EpicUpdate);
bool availability(void *, void *, std::uint8_t *, Availability);
bool purchase(void *, void *, Purchase);
} // namespace thps12::commerce
