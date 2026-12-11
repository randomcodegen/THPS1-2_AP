#include "profile.hpp"
#include "thps12/api.h"
#include "thps12/commerce.hpp"
#include "thps12/console.hpp"
#include "thps12/filler.hpp"
#include "thps12/missions.hpp"
#include "thps12/parks.hpp"
#include "thps12/sessions.hpp"
#include "thps12/skaters.hpp"
#include "thps12/state.hpp"
#include "thps12/stats.hpp"
#include "thps12/tricks.hpp"
#include "thps12/unreal.hpp"
#include <MinHook.h>
#include <atomic>
#include <bcrypt.h>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <shellapi.h>
#include <sstream>
#include <thread>
#include <windows.h>

namespace {
using thps12::Address;
using thps12::sessions::Store;
using Event = void (*)(void *, void *, void *);
using StartTrick = void (*)(void *, std::uint8_t, bool, std::uint8_t, std::uint8_t);
using SavePath = void *(*)(void *, void *, const wchar_t *);
using PostRender = void (*)(void *, void *);
using ConfigArray = int (*)(void *, const wchar_t *, const wchar_t *, void *, const void *);
Event original_event = nullptr, original_script = nullptr, original_complete = nullptr;
Event original_gap_record = nullptr;
Event original_get_custom_skaters = nullptr;
thps12::commerce::Grant original_reward_grant = nullptr;
thps12::commerce::Grant original_variable_reward_grant = nullptr;
thps12::commerce::CanGrant original_reward_can_grant = nullptr;
thps12::commerce::Award original_profile_award = nullptr;
thps12::commerce::Count original_award_count = nullptr;
thps12::commerce::Limit original_reward_limit = nullptr;
thps12::commerce::Limit original_reward_requirements = nullptr;
thps12::commerce::Update original_challenge_update = nullptr;
thps12::commerce::EpicUpdate original_epic_challenge_update = nullptr;
thps12::commerce::Availability original_reward_availability = nullptr;
thps12::commerce::Purchase original_reward_purchase = nullptr;
thps12::skaters::Query original_skater_available = nullptr;
thps12::skaters::Select original_skater_select = nullptr;
thps12::skaters::TagList original_special_tags = nullptr;
thps12::skaters::SetStyle original_custom_skater_style = nullptr;
thps12::skaters::DefaultStat original_default_skater_stat = nullptr;
thps12::missions::InternalComplete original_internal_complete = nullptr;
thps12::missions::StatCounts original_stat_counts = nullptr;
StartTrick original_start = nullptr;
thps12::tricks::Queue original_queue = nullptr;
thps12::tricks::Force original_force = nullptr;
thps12::tricks::Balance original_balance = nullptr;
thps12::tricks::Next original_next = nullptr, original_ollie = nullptr;
thps12::tricks::Rail original_rail = nullptr;
thps12::tricks::Stance original_stance = nullptr;
thps12::tricks::Wallride original_wallride = nullptr;
void (*original_restart_timer)(void *) = nullptr;
thps12::parks::Query original_park_unlocked = nullptr, original_crew_park_unlocked = nullptr;
thps12::parks::Count original_goal_remaining = nullptr, original_medal_remaining = nullptr;
thps12::parks::Dialogs original_unlock_dialogs = nullptr;
thps12::parks::SoftStart original_park_start = nullptr;
using SoftFadeStart = void (*)(void *, void *, const void *, bool);
SoftFadeStart original_park_fade = nullptr;
thps12::parks::NameStart original_name_start = nullptr, original_name_fade = nullptr;
thps12::parks::ParkStart original_cap_start = nullptr, original_cap_fade = nullptr;
SavePath original_save_path = nullptr;
PostRender original_post_render = nullptr;
ConfigArray original_config_array = nullptr;
thps12::missions::Query original_is_complete = nullptr;
thps12::missions::LatestQuery original_latest_complete = nullptr;
Address base = 0;
Address world_slot = 0;
Store store = Store::Steam;
Json::Value profile;
std::unique_ptr<thps12::unreal::Names> names;
std::mutex trace_mutex;
std::deque<Json::Value> traces;
std::uint64_t dropped = 0, written = 0;
std::ofstream log_file;
std::filesystem::path directory;
std::filesystem::path ap_save_directory;
bool isolated_launch = false, storage_configured = false;
std::string launch_suffix;
std::wstring game_command_line;
std::wstring save_argument;
bool (*original_command_line_set)(const wchar_t *) = nullptr;
std::atomic<DWORD> game_thread{0};
std::atomic<bool> started{false};
thread_local bool pumping = false;
std::chrono::steady_clock::time_point last_tick{};

std::string hex(Address value) {
  std::ostringstream stream;
  stream << "0x" << std::hex << value;
  return stream.str();
}

void queue(Json::Value event) {
  event["thread"] = Json::UInt(GetCurrentThreadId());
  event["time_ms"] = Json::UInt64(GetTickCount64());
  std::lock_guard<std::mutex> lock(trace_mutex);
  if (traces.size() < 4096)
    traces.push_back(std::move(event));
  else
    ++dropped;
}

void flush() {
  std::deque<Json::Value> batch;
  {
    std::lock_guard<std::mutex> lock(trace_mutex);
    batch.swap(traces);
    if (dropped) {
      Json::Value event;
      event["event"] = "trace_overflow";
      event["dropped"] = Json::UInt64(dropped);
      batch.push_back(event);
      dropped = 0;
    }
  }
  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";
  for (const auto &event : batch) {
    if (event["event"] == "save_path" && ap_save_directory.empty()) {
      const auto saved =
          std::filesystem::u8path(event["path"].asString()).parent_path().parent_path();
      if (saved.filename().wstring().rfind(L"Saved_Archipelago", 0) == 0)
        ap_save_directory = saved;
    }
    // diagnostic traces stop at 16 MiB.
    // needs a new process for longer captures.
    if (written >= 16 * 1024 * 1024)
      break;
    const auto line = Json::writeString(writer, event);
    log_file << line << '\n';
    written += line.size() + 1;
  }
  log_file.flush();
}

void startup_status(const char *phase, const std::string &message = {}) noexcept {
  try {
    if (directory.empty())
      return;
    Json::Value value;
    value["pid"] = Json::UInt(GetCurrentProcessId());
    value["phase"] = phase;
    value["message"] = message;
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    std::ofstream output(
        directory / ("thps12-ap-startup-" + std::to_string(GetCurrentProcessId()) + ".json"),
        std::ios::binary | std::ios::trunc);
    output << Json::writeString(writer, value);
    output.flush();
  } catch (...) {
  }
}

[[noreturn]] void startup_failure(const std::string &message) {
  startup_status("failed", message);
  MessageBoxW(nullptr, thps12::unreal::wide(message).c_str(), L"THPS1+2 Archipelago",
              MB_OK | MB_ICONERROR);
  ExitProcess(1);
}

Address rva(const char *function) {
  return std::stoull(profile["functions"][function]["rva"].asString(), nullptr, 16);
}

Address game_global(const char *name) {
  return base + std::stoull(profile["globals"][name].asString(), nullptr, 16);
}

void note(const char *event, const std::string &message) {
  Json::Value entry;
  entry["event"] = event;
  entry["message"] = message;
  queue(entry);
}

bool running_under_wine() {
  static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
  return wine;
}

bool launch_restart_helper() {
  wchar_t system_directory[MAX_PATH]{};
  const auto length =
      GetSystemDirectoryW(system_directory, static_cast<UINT>(std::size(system_directory)));
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!length || length >= std::size(system_directory) ||
      !GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
    return false;
  const auto script = directory / L"thps12-ap-launch.ps1";
  if (!std::filesystem::is_regular_file(script))
    return false;
  const auto powershell = std::filesystem::path(system_directory) /
                          L"WindowsPowerShell/v1.0/powershell.exe";
  const auto creation_time = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) |
                             created.dwLowDateTime;
  const auto process_id = std::to_wstring(GetCurrentProcessId());
  const auto created_at = std::to_wstring(creation_time);
  auto command = L"\"" + powershell.wstring() + L"\" -NoProfile -NonInteractive "
                 L"-ExecutionPolicy Bypass -File \"" + script.wstring() + L"\" -RestartProcessId " +
                 process_id + L" -RestartCreated " + created_at;
  // keep the encrypted mapping alive until the detached launcher can take its own handle
  static std::unique_ptr<void, decltype(&CloseHandle)> handoff(nullptr, CloseHandle);
  handoff.reset(thps12::console::share_restart_password(process_id + L"-" + created_at));
  if (handoff)
    command += L" -TransferPassword";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION child{};
  if (!CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, directory.c_str(), &startup, &child)) {
    handoff.reset();
    return false;
  }
  CloseHandle(child.hThread);
  CloseHandle(child.hProcess);
  return true;
}

int config_array_hook(void *config, const wchar_t *section, const wchar_t *key, void *output,
                      const void *file) {
  const auto result = original_config_array(config, section, key, output, file);
  if (isolated_launch && section && key &&
      !wcscmp(section, L"/Script/MoviePlayer.MoviePlayerSettings") &&
      !wcscmp(key, L"StartupMovies") &&
      thps12::unreal::remove_activision_movie(
          reinterpret_cast<Address>(output),
          reinterpret_cast<void (*)(void *)>(base + rva("Memory_Free")))) {
    note("startup_movie_skipped", "Removed Activision from native StartupMovies output");
    return thps12::unreal::read<std::int32_t>(reinterpret_cast<Address>(output) + 8);
  }
  return result;
}

std::int64_t location(Address goal) {
  const auto path = names->path(goal);
  for (const auto &mission : profile["missions"])
    if (mission["asset"].asString() == path)
      return mission["location"].asInt64();
  return 0;
}

void observe(const char *kind, Address object, Address function, Address frame_or_params) noexcept {
  if (game_thread.load() != GetCurrentThreadId())
    return;
  try {
    const auto name = names->object_name(function);
    if (name.find("Goal") == std::string::npos && name != "OnComboSuccessful" &&
        name != "DoUpdateOwningGoal")
      return;
    Json::Value entry;
    entry["event"] = kind;
    entry["function"] = names->path(function);
    entry["object"] = names->path(object);
    entry["parameters"] = hex(frame_or_params);
    const auto goal = thps12::unreal::read<Address>(object + 0xb8);
    const auto id = location(goal);
    if (id) {
      entry["location"] = Json::Int64(id);
      entry["goal"] = names->path(goal);
    }
    queue(entry);
  } catch (...) {
  }
}

void tick() noexcept {
  if (pumping)
    return;
  const auto thread = GetCurrentThreadId();
  DWORD expected = 0;
  game_thread.compare_exchange_strong(expected, thread);
  if (game_thread.load() != thread)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_tick < std::chrono::milliseconds(10))
    return;
  last_tick = now;
  pumping = true;
  try {
    static bool announced = false;
    if (!announced) {
      note("game_thread", "Viewport PostRender observed. Diagnostic mode is active");
      announced = true;
    }
    if (!storage_configured && !ap_save_directory.empty()) {
      const auto storage_path = (ap_save_directory / "Archipelago").u8string();
      storage_configured =
          thps12_ap_storage(reinterpret_cast<const char *>(storage_path.c_str())) != 0;
      if (storage_configured) {
        thps12::console::configure(ap_save_directory / "Archipelago" / "console.ini");
        note("journal_ready", "Durable pending-check journal opened in "
                              "isolated AP save directory");
      }
    }
    thps12_ap_tick();
    const bool session_current = isolated_launch && storage_configured && thps12::sessions::tick();
    static std::string session_notice;
    if (isolated_launch && session_notice != thps12::sessions::notice()) {
      session_notice = thps12::sessions::notice();
      if (!session_notice.empty()) {
        thps12::console::notify(session_notice);
        note("session_restart_required", session_notice);
      }
    }
    const auto world = thps12::unreal::read<Address>(world_slot);
    thps12::skaters::tick(isolated_launch && storage_configured, world, session_current);
    const auto world_path = names->path(world);
    thps12::parks::tick(isolated_launch && storage_configured, world_path,
                        thps12::skaters::matches());
    thps12::stats::tick(session_current, world);
    thps12::missions::tick(isolated_launch && storage_configured, world_path, world);
    thps12::tricks::tick(isolated_launch && storage_configured, thps12::missions::classic_active(),
                         world);
    thps12::filler::tick(session_current, thps12::missions::classic_active(), world);
    thps12::commerce::tick(isolated_launch && storage_configured, world,
                           session_current && thps12::skaters::custom_ready());
    thps12::console::tick(world, world_path, thps12::missions::classic_active());
    static bool restart_attempted = false;
    if (!restart_attempted && !session_notice.empty() && thps12::console::startup_held()) {
      restart_attempted = true;
      if (store == Store::Epic || running_under_wine()) {
        note("session_restart_manual", session_notice);
      } else {
        const bool helper_started = launch_restart_helper();
        note(helper_started ? "session_restart_started" : "session_restart_failed", session_notice);
      }
    }
    static auto last_heartbeat = now - std::chrono::seconds(5);
    if (now - last_heartbeat >= std::chrono::seconds(5)) {
      Json::Value entry;
      entry["event"] = "heartbeat";
      entry["world"] = world_path;
      queue(entry);
      last_heartbeat = now;
    }
    flush();
  } catch (const std::exception &error) {
    static std::string previous;
    if (previous != error.what()) {
      previous = error.what();
      note("tick_error", previous);
      flush();
    }
  } catch (...) {
    OutputDebugStringA("THPS12 AP diagnostic tick failed\n");
  }
  pumping = false;
}

void event_hook(void *object, void *function, void *params) {
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::commerce::override_cash_refresh(reinterpret_cast<Address>(object),
                                              reinterpret_cast<Address>(function)))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_tour_event(reinterpret_cast<Address>(object),
                                        reinterpret_cast<Address>(function),
                                        reinterpret_cast<Address>(params), false))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_options(reinterpret_cast<Address>(object),
                                     reinterpret_cast<Address>(function)))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_welcome(reinterpret_cast<Address>(object),
                                     reinterpret_cast<Address>(function),
                                     reinterpret_cast<Address>(params), false))
    return;
  if (isolated_launch && game_thread.load() == GetCurrentThreadId() &&
      thps12_ap_starter_piece("Head") &&
      names->object_name(reinterpret_cast<Address>(function)) == "CloseBootFlow")
    thps12::skaters::guard_starter_preview(true, thps12::unreal::read<Address>(world_slot),
                                           reinterpret_cast<Address>(object));
  observe("process_event", reinterpret_cast<Address>(object), reinterpret_cast<Address>(function),
          reinterpret_cast<Address>(params));
  if (game_thread.load() == GetCurrentThreadId())
    thps12::console::skip_boot_setup(reinterpret_cast<Address>(object),
                                     reinterpret_cast<Address>(function),
                                     reinterpret_cast<Address>(params), false);
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::dispatch(object, function, params, nullptr, false, original_event);
  else
    original_event(object, function, params);
  if (game_thread.load() == GetCurrentThreadId())
    thps12::console::observe(reinterpret_cast<Address>(object),
                             reinterpret_cast<Address>(function));
  if (game_thread.load() == GetCurrentThreadId())
    thps12::commerce::observe(reinterpret_cast<Address>(object),
                              reinterpret_cast<Address>(function));
}

bool reward_availability_hook(void *context, void *rewards, std::uint8_t *status) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::availability(context, rewards, status,
                                              original_reward_availability)
             : original_reward_availability(context, rewards, status);
}

bool reward_purchase_hook(void *context, void *rewards) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::purchase(context, rewards, original_reward_purchase)
             : original_reward_purchase(context, rewards);
}

void reward_grant_hook(void *reward, void *context, std::uint8_t *result) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::commerce::grant(reward, context, result, original_reward_grant);
  else
    original_reward_grant(reward, context, result);
}

void variable_reward_grant_hook(void *reward, void *context, std::uint8_t *result) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::commerce::grant_variable(reward, context, result, original_variable_reward_grant);
  else
    original_variable_reward_grant(reward, context, result);
}

bool reward_can_grant_hook(void *reward, void *context, std::uint8_t *result) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::can_grant(reward, context, result, original_reward_can_grant)
             : original_reward_can_grant(reward, context, result);
}

bool reward_limit_hook(void *reward, void *context) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::at_limit(reward, context, original_reward_limit)
             : original_reward_limit(reward, context);
}

bool reward_requirements_hook(void *reward, void *context) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::has_open_requirements(reward, context,
                                                       original_reward_requirements)
             : original_reward_requirements(reward, context);
}

int profile_award_hook(void *owner, void *reward) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::award(owner, reward, original_profile_award)
             : original_profile_award(owner, reward);
}

int award_count_hook(void *owner, void *reward) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::count(owner, reward, original_award_count)
             : original_award_count(owner, reward);
}

bool challenge_update_hook(void *system, void *challenge, void *context) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::update(system, challenge, context, original_challenge_update)
             : original_challenge_update(system, challenge, context);
}

bool epic_challenge_update_hook(void *system, void *challenge, void *context, void *extra) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::commerce::update_epic(system, challenge, context, extra,
                                             original_epic_challenge_update)
             : original_epic_challenge_update(system, challenge, context, extra);
}

void restart_timer_hook(void *mode) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::filler::restart_timer(mode, original_restart_timer);
  else
    original_restart_timer(mode);
}

void post_render_hook(void *viewport, void *canvas) {
  if (isolated_launch && game_thread.load() == GetCurrentThreadId())
    thps12::skaters::guard_starter_preview(true, thps12::unreal::read<Address>(world_slot));
  original_post_render(viewport, canvas);
  tick();
  if (game_thread.load() == GetCurrentThreadId()) {
    try {
      static bool announced = false;
      if (thps12::console::draw(reinterpret_cast<Address>(canvas)) && !announced) {
        note("console_draw", "Viewport Canvas console renderer active: " +
                                 names->path(reinterpret_cast<Address>(canvas)));
        announced = true;
      }
    } catch (...) {
      OutputDebugStringA("THPS12 AP console drawing failed\n");
    }
  }
}

bool skater_available_hook(void *info, void *context) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::skaters::available(info, context, original_skater_available)
             : original_skater_available(info, context);
}

void *special_tags_hook(void *system, void *out) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::skaters::special_tags(system, out, original_special_tags)
             : original_special_tags(system, out);
}

void skater_select_hook(void *system, int player, const std::uint64_t *tag) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::skaters::select(system, player, tag, original_skater_select);
  else
    original_skater_select(system, player, tag);
}

void custom_skater_style_hook(void *info, void *context, std::uint8_t style) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::skaters::set_style(info, context, style, original_custom_skater_style);
  else
    original_custom_skater_style(info, context, style);
}

std::uint8_t default_skater_stat_hook(void *info, std::uint8_t stat) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::skaters::default_stat(info, stat, original_default_skater_stat)
             : original_default_skater_stat(info, stat);
}

void get_custom_skaters_hook(void *system, void *frame, void *result) {
  original_get_custom_skaters(system, frame, result);
  if (isolated_launch && storage_configured && game_thread.load() == GetCurrentThreadId())
    thps12::skaters::filter_custom_slots(reinterpret_cast<Address>(frame), result);
}

void script_hook(void *object, void *frame, void *result) {
  const auto function = thps12::unreal::read<Address>(reinterpret_cast<Address>(frame) + 0x10);
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::commerce::override_cash_refresh(reinterpret_cast<Address>(object), function))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_tour_event(reinterpret_cast<Address>(object), function,
                                        reinterpret_cast<Address>(frame), true))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_options(reinterpret_cast<Address>(object), function))
    return;
  if (game_thread.load() == GetCurrentThreadId() &&
      thps12::console::block_welcome(reinterpret_cast<Address>(object), function,
                                     reinterpret_cast<Address>(frame), true))
    return;
  observe("local_script", reinterpret_cast<Address>(object), function,
          reinterpret_cast<Address>(frame));
  if (game_thread.load() == GetCurrentThreadId())
    thps12::console::skip_boot_setup(reinterpret_cast<Address>(object), function,
                                     reinterpret_cast<Address>(frame), true);
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::dispatch(object, reinterpret_cast<void *>(function), frame, result, true,
                               original_script);
  else
    original_script(object, frame, result);
  if (game_thread.load() == GetCurrentThreadId())
    thps12::console::observe(reinterpret_cast<Address>(object), function);
  if (game_thread.load() == GetCurrentThreadId())
    thps12::commerce::observe(reinterpret_cast<Address>(object), function);
}

void complete_hook(void *system, void *goal, void *context) {
  try {
    Json::Value event;
    event["event"] = "complete_goal";
    event["goal"] = names->path(reinterpret_cast<Address>(goal));
    event["location"] = Json::Int64(location(reinterpret_cast<Address>(goal)));
    event["context"] = names->path(reinterpret_cast<Address>(context));
    queue(event);
  } catch (...) {
  }
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::complete(system, goal, context, original_complete);
  else
    original_complete(system, goal, context);
}

void internal_complete_hook(void *system, void *goal, void *context, std::uint8_t silent,
                            const void *tag) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::complete_internal(
        system, goal, context, silent, tag, original_internal_complete,
        reinterpret_cast<void (*)(void *)>(base + rva("Memory_Free")));
  else
    original_internal_complete(system, goal, context, silent, tag);
}

void stat_counts_hook(void *map, void *skater, int *earned, int *total) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::stat_counts(map, skater, earned, total, original_stat_counts);
  else
    original_stat_counts(map, skater, earned, total);
}

bool is_complete_hook(void *system, void *goal) {
  if (game_thread.load() == GetCurrentThreadId())
    return thps12::missions::completed(system, goal, original_is_complete);
  return original_is_complete(system, goal);
}

bool latest_complete_hook(void *system, void *goal, void *context) {
  if (game_thread.load() == GetCurrentThreadId())
    return thps12::missions::latest_completed(system, goal, context, original_latest_complete);
  return original_latest_complete(system, goal, context);
}

bool park_unlocked_hook(void *system, void *map) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::remember_system(system);
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::parks::unlocked(system, map, original_park_unlocked)
             : original_park_unlocked(system, map);
}

bool crew_park_unlocked_hook(void *system, void *map) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::missions::remember_system(system);
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::parks::unlocked(system, map, original_crew_park_unlocked)
             : original_crew_park_unlocked(system, map);
}

int goal_remaining_hook(void *system, void *map) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::parks::remaining(system, map, original_goal_remaining)
             : original_goal_remaining(system, map);
}

int medal_remaining_hook(void *system, void *map) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::parks::remaining(system, map, original_medal_remaining)
             : original_medal_remaining(system, map);
}

void *unlock_dialogs_hook(void *maps, void *result, void *context) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::parks::unlock_dialogs(maps, result, context, original_unlock_dialogs)
             : original_unlock_dialogs(maps, result, context);
}

void park_start_hook(void *controller, void *options, const void *map, bool listen, bool reload) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_soft(controller, options, map, listen, reload, original_park_start);
  else
    original_park_start(controller, options, map, listen, reload);
}

void park_fade_hook(void *controller, void *options, const void *map, bool listen) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_soft(
        controller, options, map, listen, false,
        [](void *c, void *o, const void *m, bool l, bool) { original_park_fade(c, o, m, l); });
  else
    original_park_fade(controller, options, map, listen);
}

void name_start_hook(void *controller, void *options, std::uint64_t map, bool listen) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_name(controller, options, map, listen, original_name_start);
  else
    original_name_start(controller, options, map, listen);
}

void name_fade_hook(void *controller, void *options, std::uint64_t map, bool listen) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_name(controller, options, map, listen, original_name_fade);
  else
    original_name_fade(controller, options, map, listen);
}

void cap_start_hook(void *controller, void *options, void *map, bool listen) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_park(controller, options, map, listen, original_cap_start);
  else
    original_cap_start(controller, options, map, listen);
}

void cap_fade_hook(void *controller, void *options, void *map, bool listen) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::parks::start_park(controller, options, map, listen, original_cap_fade);
  else
    original_cap_fade(controller, options, map, listen);
}

void start_hook(void *component, std::uint8_t trick, bool upgrade, std::uint8_t extra,
                std::uint8_t slot) {
  if (game_thread.load() == GetCurrentThreadId()) {
    if (!thps12::tricks::start(component, trick, upgrade, extra, slot, original_start))
      return;
  } else
    original_start(component, trick, upgrade, extra, slot);
  try {
    Json::Value event;
    event["event"] = "start_trick";
    event["component"] = names->path(reinterpret_cast<Address>(component));
    event["requested_trick"] = trick;
    event["upgrade"] = upgrade;
    event["extra"] = extra;
    event["slot"] = slot;
    event["current_trick"] =
        thps12::unreal::read<std::uint8_t>(reinterpret_cast<Address>(component) + 0x1b8);
    event["category"] =
        thps12::unreal::read<std::uint8_t>(reinterpret_cast<Address>(component) + 0x1b9);
    queue(event);
  } catch (...) {
  }
}

void queue_trick_hook(void *component, const void *definition, std::uint8_t mode,
                      std::uint8_t upgrade) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::tricks::queue(component, definition, mode, upgrade, original_queue);
  else
    original_queue(component, definition, mode, upgrade);
}

void force_trick_hook(void *component, std::uint8_t trick) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::tricks::force(component, trick, original_force);
  else
    original_force(component, trick);
}

void balance_trick_hook(void *component) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::tricks::balance(component, original_balance);
  else
    original_balance(component);
}

std::uint8_t next_trick_hook(void *component) {
  return game_thread.load() == GetCurrentThreadId() ? thps12::tricks::next(component, original_next)
                                                    : original_next(component);
}

std::uint8_t ollie_trick_hook(void *component) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::tricks::ollie(component, original_ollie)
             : original_ollie(component);
}

void rail_hook(void *movement, void *rail, std::uint32_t node, float *point, float fraction,
               bool can_lip) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::tricks::rail(movement, rail, node, point, fraction, can_lip, original_rail);
  else
    original_rail(movement, rail, node, point, fraction, can_lip);
}

void stance_hook(void *movement, float duration) {
  if (game_thread.load() == GetCurrentThreadId())
    thps12::tricks::stance(movement, duration, original_stance);
  else
    original_stance(movement, duration);
}

bool wallride_hook(void *movement, void *hit, float delta) {
  return game_thread.load() == GetCurrentThreadId()
             ? thps12::tricks::wallride(movement, hit, delta, original_wallride)
             : original_wallride(movement, hit, delta);
}

void gap_record_hook(void *system, void *gap, void *player_state) {
  original_gap_record(system, gap, player_state);
  if (game_thread.load() != GetCurrentThreadId())
    return;
  try {
    Json::Value event;
    event["event"] = "gap_recorded";
    event["system"] = names->path(reinterpret_cast<Address>(system));
    event["gap"] = names->path(reinterpret_cast<Address>(gap));
    event["player_state"] = names->path(reinterpret_cast<Address>(player_state));
    event["silent"] =
        thps12::unreal::read<std::uint8_t>(reinterpret_cast<Address>(gap) + 0x4c) != 0;
    event["world"] = names->path(thps12::unreal::read<Address>(world_slot));
    queue(event);
    thps12::missions::gap_recorded(system, gap, player_state);
  } catch (...) {
  }
}

void *save_path_hook(void *system, void *output, const wchar_t *slot) {
  const auto result = original_save_path(system, output, slot);
  try {
    struct String {
      Address data;
      std::int32_t length, capacity;
    };

    const auto text = thps12::unreal::read<String>(reinterpret_cast<Address>(result));
    if (text.length > 1 && text.length <= text.capacity && text.capacity <= 4096) {
      std::wstring wide(static_cast<std::size_t>(text.length), L'\0');
      if (thps12::unreal::copy(text.data, wide.data(), wide.size() * sizeof(wchar_t)) &&
          wide.back() == L'\0') {
        wide.pop_back();
        Json::Value event;
        event["event"] = "save_path";
        const std::filesystem::path save_path(wide);
        if (!save_argument.empty() &&
            _wcsicmp(save_path.parent_path().parent_path().lexically_normal().make_preferred().c_str(),
                     ap_save_directory.lexically_normal().make_preferred().c_str()))
          startup_failure("THPS1+2 chose a different save folder. The AP game could not start.");
        const auto utf8_path = save_path.generic_u8string();
        event["path"] = std::string(utf8_path.begin(), utf8_path.end());
        queue(event);
      }
    }
  } catch (...) {
  }
  return result;
}

template <std::size_t N> std::string hex_digest(const unsigned char (&digest)[N]) {
  std::ostringstream output;
  for (auto byte : digest)
    output << std::hex << std::setfill('0') << std::setw(2) << static_cast<unsigned>(byte);
  return output.str();
}

std::string hash_file(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("Cannot read game executable");
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  auto status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
  if (status < 0)
    throw std::runtime_error("Cannot open SHA256 provider");
  status = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
  if (status < 0) {
    BCryptCloseAlgorithmProvider(algorithm, 0);
    throw std::runtime_error("Cannot create SHA256 hash");
  }
  char buffer[65536];
  while (input && status >= 0) {
    input.read(buffer, sizeof buffer);
    const auto count = input.gcount();
    if (count)
      status = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer), static_cast<ULONG>(count), 0);
  }
  unsigned char digest[32]{};
  if (status >= 0 && !input.bad())
    status = BCryptFinishHash(hash, digest, sizeof digest, 0);
  else
    status = -1;
  BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(algorithm, 0);
  if (status < 0)
    throw std::runtime_error("Cannot hash game executable");
  return hex_digest(digest);
}

void load_profile(const std::filesystem::path &exe) {
  if (_wcsicmp(exe.filename().c_str(), L"THPS12.exe"))
    throw std::runtime_error("Unsupported host. Expected THPS12.exe");
  const auto digest = hash_file(exe);
  profile = thps12::parse_json(steam_profile_json);
  if (digest == profile["exe_sha256"].asString())
    return;
  const auto epic = thps12::parse_json(epic_profile_json);
  if (digest != epic["exe_sha256"].asString())
    throw std::runtime_error("This Archipelago client requires a supported Steam or Epic THPS1+2 build.");
  store = Store::Epic;
  for (const char *key : {"platform", "build_id", "exe_sha256", "image_size", "startup", "globals",
                          "functions"})
    profile[key] = epic[key];
  profile["career_properties"]["/Script/Base.AlcatrazPlayerProfile.SavedGame"]["offset"] =
      epic["saved_game_offset"];
  profile["boot_setup_property"]["offset"] = epic["boot_widget_offset"];
  auto &boot = profile["boot_setup_functions"]
                      ["/Game/UI/Bootflow/MenuStack_BootFlow.MenuStack_BootFlow_C.ExecuteUbergraph_MenuStack_BootFlow"];
  boot["script_size"] = epic["boot_script_size"];
  boot["entry"] = epic["boot_display_entry"];
}

bool matching_function(const std::string &name) {
  const auto &function = profile["functions"][name];
  unsigned char actual[64];
  unsigned char digest[32];
  const auto size = function["prefix_size"].asUInt();
  return size && size <= sizeof actual &&
         thps12::unreal::copy(base + rva(name.c_str()), actual, size) &&
         BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, actual, size, digest, sizeof digest) >= 0 &&
         hex_digest(digest) == function["prefix_sha256"].asString();
}

bool matching_code() {
  for (const auto &name : profile["functions"].getMemberNames()) {
    if ((name == "Config_GetArray" && original_config_array) ||
        (name == "CommandLine_Set" && original_command_line_set))
      continue;
    if (!matching_function(name))
      return false;
  }
  return true;
}

bool prepared = false, preparation_failed = false;
void initialize() noexcept;

std::filesystem::path save_parent() {
  wchar_t appdata[32768]{};
  const auto size =
      GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, static_cast<DWORD>(std::size(appdata)));
  if (!size || size >= std::size(appdata) || !std::filesystem::path(appdata).is_absolute())
    throw std::runtime_error("Cannot locate the THPS1+2 save folder");
  return std::filesystem::path(appdata) / L"VicariousVisions" / L"THPS";
}

void select_profile(const std::filesystem::path &parent, const std::string &suffix) {
  thps12::sessions::initialize(parent, suffix, store);
  isolated_launch = true;
  launch_suffix = suffix;
  ap_save_directory = parent / ("Saved_" + suffix);
}

LPWSTR WINAPI boot_command_line() { return game_command_line.data(); }

bool epic_command_line_set(const wchar_t *command) {
  const std::wstring_view input(command ? command : L"");
  if (input.find(save_argument) != input.npos)
    return original_command_line_set(command);
  const auto isolated = std::wstring(input) + save_argument;
  return original_command_line_set(isolated.c_str());
}

void bootstrap() {
  const auto *command = GetCommandLineW();
  int count = 0;
  std::unique_ptr<LPWSTR, decltype(&LocalFree)> arguments(CommandLineToArgvW(command, &count),
                                                         &LocalFree);
  if (!arguments)
    throw std::runtime_error("Cannot read the THPS1+2 launch arguments");
  std::wstring_view restart_token;
  bool explicit_suffix = false;
  constexpr std::wstring_view restart_prefix = L"-ap-restart=";
  for (int index = 1; index < count; ++index) {
    const std::wstring_view argument(arguments.get()[index]);
    if (argument.starts_with(L"-saveddirsuffix="))
      explicit_suffix = true;
    if (argument.starts_with(restart_prefix))
      restart_token = argument.substr(restart_prefix.size());
  }

  wchar_t path[32768]{};
  const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (!length || length == std::size(path))
    throw std::runtime_error("Cannot locate THPS12.exe");
  const std::filesystem::path exe(path);
  directory = exe.parent_path();
  startup_status("initializing", "Waiting for an Archipelago connection");
  load_profile(exe);
  if (explicit_suffix)
    return;

  base = reinterpret_cast<Address>(GetModuleHandleW(nullptr));
  const auto &startup = profile["startup"];
  const auto initialized = base + std::stoull(startup["command_line_initialized"].asString(), nullptr, 16);
  const auto import = store == Store::Steam
                          ? base + std::stoull(startup["get_command_line_w_iat"].asString(), nullptr, 16)
                          : 0;
  const auto early = [&] {
    BYTE command_line_initialized = 0;
    return thps12::unreal::copy(initialized, &command_line_initialized, 1) && !command_line_initialized &&
           (store == Store::Epic
                ? matching_function("CommandLine_Set")
                : thps12::unreal::read<Address>(import) == reinterpret_cast<Address>(&GetCommandLineW));
  };
  if (!early())
    throw std::runtime_error("Archipelago could not select a save folder before game initialization.");

  const auto parent = save_parent();
  auto suffix = thps12::sessions::preferred_suffix(parent, store);
  const auto settings = parent / ("Saved_" + suffix) / "Archipelago" / "console.ini";
  const auto deadline = GetTickCount64() + 6000;
  if (thps12::console::configure(settings, restart_token)) {
    while (thps12_ap_tick() && !thps12_ap_ready() && thps12_ap_connecting() &&
           GetTickCount64() < deadline)
      Sleep(50);
  }
  if (!early())
    throw std::runtime_error("THPS1+2 initialized before Archipelago could select the save folder.");

  const bool connected = thps12_ap_ready() != 0;
  if (connected)
    suffix = thps12::sessions::suffix_for(thps12_ap_identity(), store);
  else
    thps12_ap_stop();
  select_profile(parent, suffix);
  const auto journal = (ap_save_directory / "Archipelago").u8string();
  storage_configured = thps12_ap_storage(reinterpret_cast<const char *>(journal.c_str())) != 0;
  if (!storage_configured)
    throw std::runtime_error("Cannot open the isolated Archipelago save profile.");
  if (connected) {
    if (!thps12_ap_tick() || !thps12::sessions::tick())
      throw std::runtime_error("Cannot open the synchronized Archipelago save profile.");
    thps12::console::save_connection(ap_save_directory / "Archipelago" / "console.ini");
  } else {
    thps12::console::open_connection_prompt();
  }

  save_argument = L" -saveddirsuffix=" + thps12::unreal::wide(suffix);
  if (store == Store::Epic) {
    auto *target = reinterpret_cast<void *>(base + rva("CommandLine_Set"));
    if (MH_Initialize() != MH_OK ||
        MH_CreateHook(target, reinterpret_cast<void *>(&epic_command_line_set),
                      reinterpret_cast<void **>(&original_command_line_set)) != MH_OK ||
        MH_EnableHook(target) != MH_OK)
      throw std::runtime_error("Cannot set the isolated Epic save folder.");
    return;
  }
  // WinMain reads this import before Unreal caches its save root
  game_command_line = std::wstring(command) + save_argument;
  void *slot = reinterpret_cast<void *>(import);
  DWORD protection = 0;
  if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &protection))
    throw std::runtime_error("Cannot select the native Archipelago save folder.");
  InterlockedExchangePointer(reinterpret_cast<PVOID volatile *>(slot),
                             reinterpret_cast<PVOID>(&boot_command_line));
  if (!VirtualProtect(slot, sizeof(void *), protection, &protection))
    throw std::runtime_error("Cannot restore Steam launch data protection.");
}

void prepare() {
  if (prepared)
    return;
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCWSTR>(&initialize), &module))
    throw std::runtime_error("Cannot pin adapter module");
  wchar_t path[32768]{};
  auto count = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (!count || count == std::size(path))
    throw std::runtime_error("Cannot locate adapter");
  directory = std::filesystem::path(path).parent_path();
  startup_status("initializing");
  log_file.open(directory / ("thps12-ap-trace-" + std::to_string(GetCurrentProcessId()) + ".jsonl"),
                std::ios::app);
  if (!log_file)
    throw std::runtime_error("Cannot open diagnostic log");
  int argument_count = 0;
  auto arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
  if (!arguments)
    throw std::runtime_error("Cannot validate isolated-save launch arguments");
  for (int index = 1; index < argument_count; ++index) {
    const std::wstring argument = arguments[index], prefix = L"-saveddirsuffix=";
    if (argument.rfind(prefix, 0) != 0)
      continue;
    const auto suffix = argument.substr(prefix.size());
    if (std::any_of(suffix.begin(), suffix.end(), [](wchar_t value) { return value > 127; }))
      continue;
    std::string value;
    for (auto character : suffix)
      value.push_back(static_cast<char>(character));
    if (thps12::sessions::valid_suffix(value, store)) {
      select_profile(save_parent(), value);
    }
  }
  LocalFree(arguments);
  count = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (!count || count == std::size(path) ||
      _wcsicmp(std::filesystem::path(path).filename().c_str(), L"THPS12.exe"))
    throw std::runtime_error("Unsupported host. Expected THPS12.exe");
  base = reinterpret_cast<Address>(GetModuleHandleW(nullptr));
  const auto offset = thps12::unreal::read<std::uint32_t>(base + 0x3c);
  if (thps12::unreal::read<std::uint16_t>(base) != IMAGE_DOS_SIGNATURE || offset > 4096 ||
      thps12::unreal::read<std::uint32_t>(base + offset) != IMAGE_NT_SIGNATURE ||
      thps12::unreal::read<std::uint16_t>(base + offset + 24) != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
      thps12::unreal::read<std::uint32_t>(base + offset + 24 + 56) !=
          profile["image_size"].asUInt())
    throw std::runtime_error("Unsupported loaded image");
  if (!save_argument.empty())
    note(thps12_ap_ready() ? "bootstrap_connected" : "bootstrap_console",
         "Selected isolated profile " + launch_suffix);
  world_slot = game_global("GWorld");
  // the loader can potentially enter before the protection stub has unpacked the game
  unsigned attempt = 0;
  while (!matching_code() && attempt++ < 240)
    Sleep(250);
  if (!matching_code())
    throw std::runtime_error("Loaded code/name pool did not match within 60 seconds");
  if (!original_command_line_set && MH_Initialize() != MH_OK)
    throw std::runtime_error("Cannot initialize MinHook");
  const auto movie_target = reinterpret_cast<void *>(base + rva("Config_GetArray"));
  const auto movie_create =
      MH_CreateHook(movie_target, reinterpret_cast<void *>(&config_array_hook),
                    reinterpret_cast<void **>(&original_config_array));
  const auto movie_enable =
      movie_create == MH_OK ? MH_EnableHook(movie_target) : MH_ERROR_NOT_CREATED;
  if (movie_create != MH_OK || movie_enable != MH_OK) {
    if (movie_create == MH_OK)
      MH_RemoveHook(movie_target);
    original_config_array = nullptr;
    note("startup_warning", std::string("Startup-movie skip unavailable. AP guards continue: ") +
                                MH_StatusToString(movie_create) + " / " +
                                MH_StatusToString(movie_enable));
    flush();
  }
  prepared = true;
}

void initialize() noexcept {
  try {
    if (preparation_failed)
      return;
    prepare();
    const auto objects = game_global("GObjects");
    names = std::make_unique<thps12::unreal::Names>(game_global("GNames"));
    if (!matching_code() || names->name(0) != "None")
      throw std::runtime_error("Loaded code/name pool changed before hook installation");
    const auto root_component = names->find(objects, "/Script/Engine.Actor.RootComponent");
    if (!root_component || thps12::unreal::read<std::uint32_t>(root_component + 0x44) != 0x130)
      throw std::runtime_error("Unreal reflection failed the Actor.RootComponent startup contract");
    std::array<std::uintptr_t, 8> non_object{};
    if (!thps12::unreal::copy(root_component, non_object.data(), sizeof non_object) ||
        !names->path(reinterpret_cast<Address>(non_object.data())).empty())
      throw std::runtime_error("Unreal reflection accepted an object header "
                               "outside the object registry");

    struct Hook {
      const char *name;
      void *detour;
      void **original;
    };

    Hook hooks[] = {
        {"Reward_CheckAvailability", reinterpret_cast<void *>(&reward_availability_hook),
         reinterpret_cast<void **>(&original_reward_availability)},
        {"Reward_TryPurchase", reinterpret_cast<void *>(&reward_purchase_hook),
         reinterpret_cast<void **>(&original_reward_purchase)},
        {"Reward_Grant", reinterpret_cast<void *>(&reward_grant_hook),
         reinterpret_cast<void **>(&original_reward_grant)},
        {"VariableReward_Grant", reinterpret_cast<void *>(&variable_reward_grant_hook),
         reinterpret_cast<void **>(&original_variable_reward_grant)},
        {"Reward_CanGrant", reinterpret_cast<void *>(&reward_can_grant_hook),
         reinterpret_cast<void **>(&original_reward_can_grant)},
        {"Reward_IsAtLimit", reinterpret_cast<void *>(&reward_limit_hook),
         reinterpret_cast<void **>(&original_reward_limit)},
        {"Reward_HasOpenRequirements", reinterpret_cast<void *>(&reward_requirements_hook),
         reinterpret_cast<void **>(&original_reward_requirements)},
        {"Profile_Award", reinterpret_cast<void *>(&profile_award_hook),
         reinterpret_cast<void **>(&original_profile_award)},
        {"Profile_GetAwardCount", reinterpret_cast<void *>(&award_count_hook),
         reinterpret_cast<void **>(&original_award_count)},
        {"Challenge_Update",
         store == Store::Epic ? reinterpret_cast<void *>(&epic_challenge_update_hook)
                              : reinterpret_cast<void *>(&challenge_update_hook),
         store == Store::Epic ? reinterpret_cast<void **>(&original_epic_challenge_update)
                              : reinterpret_cast<void **>(&original_challenge_update)},
        {"ProSkaterInfo_IsAvailable", reinterpret_cast<void *>(&skater_available_hook),
         reinterpret_cast<void **>(&original_skater_available)},
        {"SkaterSystem_SetSelectedSkater", reinterpret_cast<void *>(&skater_select_hook),
         reinterpret_cast<void **>(&original_skater_select)},
        {"SkaterSystem_GetAvailableSkaterTags", reinterpret_cast<void *>(&special_tags_hook),
         reinterpret_cast<void **>(&original_special_tags)},
        {"CustomSkaterInfo_SetStyle", reinterpret_cast<void *>(&custom_skater_style_hook),
         reinterpret_cast<void **>(&original_custom_skater_style)},
        {"SkaterInfo_GetDefaultStatValue", reinterpret_cast<void *>(&default_skater_stat_hook),
         reinterpret_cast<void **>(&original_default_skater_stat)},
        {"SkaterSystem_execGetCustomSkaters", reinterpret_cast<void *>(&get_custom_skaters_hook),
         reinterpret_cast<void **>(&original_get_custom_skaters)},
        {"ProcessEvent", reinterpret_cast<void *>(&event_hook),
         reinterpret_cast<void **>(&original_event)},
        {"ProcessLocalScript", reinterpret_cast<void *>(&script_hook),
         reinterpret_cast<void **>(&original_script)},
        {"GoalSystem_CompleteGoal", reinterpret_cast<void *>(&complete_hook),
         reinterpret_cast<void **>(&original_complete)},
        {"GoalSystem_CompleteGoalInternal", reinterpret_cast<void *>(&internal_complete_hook),
         reinterpret_cast<void **>(&original_internal_complete)},
        {"Map_GetStatPointCounts", reinterpret_cast<void *>(&stat_counts_hook),
         reinterpret_cast<void **>(&original_stat_counts)},
        {"GoalSystem_IsGoalComplete", reinterpret_cast<void *>(&is_complete_hook),
         reinterpret_cast<void **>(&original_is_complete)},
        {"GoalSystem_IsLevelUnlocked", reinterpret_cast<void *>(&park_unlocked_hook),
         reinterpret_cast<void **>(&original_park_unlocked)},
        {"GoalSystem_GetRemainingGoalCountToUnlockLevel",
         reinterpret_cast<void *>(&goal_remaining_hook),
         reinterpret_cast<void **>(&original_goal_remaining)},
        {"GoalSystem_GetRemainingMedalCountToUnlockLevel",
         reinterpret_cast<void *>(&medal_remaining_hook),
         reinterpret_cast<void **>(&original_medal_remaining)},
        {"GoalSystem_IsLevelUnlockedForCrewTour",
         reinterpret_cast<void *>(&crew_park_unlocked_hook),
         reinterpret_cast<void **>(&original_crew_park_unlocked)},
        {"AlcatrazMaps_GetMapListForUnlockDialog", reinterpret_cast<void *>(&unlock_dialogs_hook),
         reinterpret_cast<void **>(&original_unlock_dialogs)},
        {"Controller_StartLevel", reinterpret_cast<void *>(&park_start_hook),
         reinterpret_cast<void **>(&original_park_start)},
        {"Controller_StartLevelWithFade", reinterpret_cast<void *>(&park_fade_hook),
         reinterpret_cast<void **>(&original_park_fade)},
        {"Controller_StartLevelByName", reinterpret_cast<void *>(&name_start_hook),
         reinterpret_cast<void **>(&original_name_start)},
        {"Controller_StartLevelByNameWithFade", reinterpret_cast<void *>(&name_fade_hook),
         reinterpret_cast<void **>(&original_name_fade)},
        {"Controller_StartLevelByParkInfo", reinterpret_cast<void *>(&cap_start_hook),
         reinterpret_cast<void **>(&original_cap_start)},
        {"Controller_StartLevelByParkInfoWithFade", reinterpret_cast<void *>(&cap_fade_hook),
         reinterpret_cast<void **>(&original_cap_fade)},
        {"GoalSystem_WasGoalCompletedLatestRun", reinterpret_cast<void *>(&latest_complete_hook),
         reinterpret_cast<void **>(&original_latest_complete)},
        {"TrickComponent_StartTrick", reinterpret_cast<void *>(&start_hook),
         reinterpret_cast<void **>(&original_start)},
        {"TrickComponent_QueueTrick", reinterpret_cast<void *>(&queue_trick_hook),
         reinterpret_cast<void **>(&original_queue)},
        {"TrickComponent_ForceTrick", reinterpret_cast<void *>(&force_trick_hook),
         reinterpret_cast<void **>(&original_force)},
        {"TrickComponent_StartBalanceTrick", reinterpret_cast<void *>(&balance_trick_hook),
         reinterpret_cast<void **>(&original_balance)},
        {"TrickComponent_DoNextTrick", reinterpret_cast<void *>(&next_trick_hook),
         reinterpret_cast<void **>(&original_next)},
        {"TrickComponent_StartOllie", reinterpret_cast<void *>(&ollie_trick_hook),
         reinterpret_cast<void **>(&original_ollie)},
        {"Movement_GotRail", reinterpret_cast<void *>(&rail_hook),
         reinterpret_cast<void **>(&original_rail)},
        {"Movement_StartSwitchStance", reinterpret_cast<void *>(&stance_hook),
         reinterpret_cast<void **>(&original_stance)},
        {"Movement_CheckForWallRide", reinterpret_cast<void *>(&wallride_hook),
         reinterpret_cast<void **>(&original_wallride)},
        {"SubGameMode_RestartTimer", reinterpret_cast<void *>(&restart_timer_hook),
         reinterpret_cast<void **>(&original_restart_timer)},
        {"GapSystem_RecordGap", reinterpret_cast<void *>(&gap_record_hook),
         reinterpret_cast<void **>(&original_gap_record)},
        {"GenericSaveGame_GetSavePath", reinterpret_cast<void *>(&save_path_hook),
         reinterpret_cast<void **>(&original_save_path)},
        {"Viewport_PostRender", reinterpret_cast<void *>(&post_render_hook),
         reinterpret_cast<void **>(&original_post_render)}};
    for (const auto &hook : hooks) {
      const auto status = MH_CreateHook(reinterpret_cast<void *>(base + rva(hook.name)),
                                        hook.detour, hook.original);
      if (status != MH_OK) {
        MH_Uninitialize();
        throw std::runtime_error(std::string(hook.name) + ": " + MH_StatusToString(status));
      }
    }
    thps12::console::initialize(names.get(), objects, profile, original_event, note);
    thps12::missions::initialize(names.get(), objects, profile, original_event, note,
                                 reinterpret_cast<thps12::missions::Collect>(
                                     base + rva("Collectible_OnCollectImplementation")));
    thps12::missions::configure_progress(
        original_is_complete, original_internal_complete,
        reinterpret_cast<thps12::missions::SoftCopy>(base + rva("SoftObjectPtr_Copy")),
        game_global("EmptyGameplayTag"));
    thps12::missions::configure_gap_progress(
        original_gap_record,
        reinterpret_cast<thps12::missions::GapCount>(base + rva("GapSystem_GetGapCompletionCount")),
        reinterpret_cast<thps12::missions::SaveReady>(base + rva("PlayerProfile_CanSave")));
    thps12::tricks::initialize(names.get(), objects, base, profile, original_event, note);
    thps12::parks::initialize(names.get(), objects, profile,
                              reinterpret_cast<void (*)(void *)>(base + rva("Memory_Free")), note);
    thps12::stats::initialize(names.get(), objects, profile, original_event, note);
    thps12::filler::initialize(
        names.get(), objects, profile, original_event, note,
        reinterpret_cast<thps12::filler::SubState>(base + rva("SubGameMode_GetTimerState")));
    thps12::skaters::initialize(
        names.get(), objects, profile, original_event, note,
        reinterpret_cast<thps12::skaters::SaveReady>(base + rva("PlayerProfile_CanSave")),
        reinterpret_cast<thps12::skaters::ApplyPiece>(base + rva("SkaterSystem_MakeAppliedPiece")),
        reinterpret_cast<void (*)(void *)>(base + rva("Memory_Free")));
    thps12::commerce::initialize(
        names.get(), objects, profile, original_event, note,
        reinterpret_cast<thps12::commerce::SaveReady>(base + rva("PlayerProfile_CanSave")),
        reinterpret_cast<void (*)(void *)>(base + rva("Memory_Free")));
    if (!thps12::console::install_gamepad_hook())
      note("input_warning", "Could not capture XInput. The keyboard console remains available");
    note("installed", std::to_string(std::size(hooks) + (original_config_array ? 1 : 0)) +
                          " hooks installed. AP career park, mission, stat and trick guards "
                          "available");
    note("unreal_backend", "UE4SS 83330635 C++ reflection. THPS12AP owns the "
                           "native dispatch hooks");
    // finish worker logging before callbacks become active.
    // afterwards only game thread flushes.
    flush();
    const auto status = MH_EnableHook(MH_ALL_HOOKS);
    if (status != MH_OK) {
      MH_Uninitialize();
      throw std::runtime_error(std::string("Cannot enable hooks: ") + MH_StatusToString(status));
    }
    startup_status("ready");
  } catch (const std::exception &error) {
    startup_status("failed", error.what());
    try {
      note("initialize_error", error.what());
      flush();
    } catch (...) {
    }
    OutputDebugStringA(error.what());
  } catch (...) {
    startup_status("failed", "Unknown AP initialization failure");
    OutputDebugStringA("THPS12 AP adapter initialization failed\n");
  }
}
} // namespace

void bootstrap_adapter() noexcept {
  try {
    bootstrap();
  } catch (const std::exception &error) {
    startup_failure(error.what());
  }
}

void prepare_adapter() noexcept {
  try {
    prepare();
  } catch (const std::exception &error) {
    preparation_failed = true;
    startup_status("failed", error.what());
    try {
      note("initialize_error", error.what());
      flush();
    } catch (...) {
    }
    OutputDebugStringA(error.what());
  }
}

void start_adapter() {
  if (started.exchange(true))
    return;
  initialize();
}
