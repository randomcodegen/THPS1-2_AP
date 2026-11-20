#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::tricks {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
using Start = void (*)(void *, std::uint8_t, bool, std::uint8_t, std::uint8_t);
using Queue = void (*)(void *, const void *, std::uint8_t, std::uint8_t);
using Force = void (*)(void *, std::uint8_t);
using Balance = void (*)(void *);
using Next = std::uint8_t (*)(void *);
using Rail = void (*)(void *, void *, std::uint32_t, float *, float, bool);
using Stance = void (*)(void *, float);
using Wallride = bool (*)(void *, void *, float);
void initialize(const unreal::Names *, std::uintptr_t objects, std::uintptr_t base,
                const Json::Value &, Event, Diagnostic);
void tick(bool isolated, bool classic, std::uintptr_t world);
bool start(void *, std::uint8_t, bool, std::uint8_t, std::uint8_t, Start);
void queue(void *, const void *, std::uint8_t, std::uint8_t, Queue);
void force(void *, std::uint8_t, Force);
void balance(void *, Balance);
std::uint8_t next(void *, Next);
std::uint8_t ollie(void *, Next);
void rail(void *, void *, std::uint32_t, float *, float, bool, Rail);
void stance(void *, float, Stance);
bool wallride(void *, void *, float, Wallride);
} // namespace thps12::tricks
