#pragma once
#include "unreal.hpp"
#include <filesystem>
#include <json/json.h>
#include <string_view>

namespace thps12::console {
using Event = void (*)(void *, void *, void *);
using Diagnostic = void (*)(const char *, const std::string &);
void save_connection(const std::filesystem::path &file);
void initialize(const unreal::Names *names, std::uintptr_t objects, const Json::Value &profile,
                Event event, Diagnostic diagnostic);
void observe(std::uintptr_t object, std::uintptr_t function);
bool block_options(std::uintptr_t object, std::uintptr_t function);
bool block_tour_event(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                      bool script);
bool marker_enabled(bool symbol);
void set_marker_enabled(bool symbol, bool enabled);
bool block_welcome(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                   bool script);
bool startup_held();
void skip_boot_setup(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                     bool script);
bool configure(const std::filesystem::path &file, std::wstring_view restart_token = {});
void *share_restart_password(std::wstring_view token);
void open_connection_prompt();
void notify(const std::string &text);
void tick(std::uintptr_t world_object, const std::string &world, bool classic);
std::wstring challenge_header_count();
bool draw(std::uintptr_t canvas);
bool install_gamepad_hook();
} // namespace thps12::console
