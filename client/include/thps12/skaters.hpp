#pragma once
#include "unreal.hpp"
#include <json/json.h>

namespace thps12::skaters {
using Event = void (*)(void *, void *, void *);
using Query = bool (*)(void *, void *);
using Select = void (*)(void *, int, const std::uint64_t *);
using SetStyle = void (*)(void *, void *, std::uint8_t);
using Diagnostic = void (*)(const char *, const std::string &);
using SaveReady = bool (*)(void *);
using ApplyPiece = void *(*)(std::uintptr_t, void *, std::uintptr_t, std::uintptr_t);
void initialize(const unreal::Names *, std::uintptr_t objects, const Json::Value &, Event,
                Diagnostic, SaveReady, ApplyPiece, void (*free_memory)(void *));
void tick(bool isolated, std::uintptr_t world, bool session_current = false);
void guard_starter_preview(bool isolated, std::uintptr_t world, std::uintptr_t controller = 0);
bool matches();
bool custom_ready();
bool matches_native_tag(std::uint64_t);
using DefaultStat = std::uint8_t (*)(void *, std::uint8_t);
std::uint8_t default_stat(void *, std::uint8_t, DefaultStat);
bool available(void *, void *, Query);
using TagList = void *(*)(void *, void *);
void *special_tags(void *, void *, TagList);
void select(void *, int, const std::uint64_t *, Select);
void set_style(void *, void *, std::uint8_t, SetStyle);
void filter_custom_slots(std::uintptr_t frame, void *result);
} // namespace thps12::skaters
