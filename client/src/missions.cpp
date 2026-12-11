#include "thps12/missions.hpp"
#include "skater_catalog.hpp"
#include "thps12/api.h"
#include "thps12/console.hpp"
#include "thps12/markers.hpp"
#include "thps12/skaters.hpp"
#include "thps12/state.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <windows.h>

namespace thps12::missions {
namespace {
using Id = std::int64_t;
constexpr Id school_tables = 30130307;
constexpr Id venice_bum = 30131407;
constexpr auto venice_world = "/Game/Environments/THPS2/Venice/Venice.Venice";
constexpr auto bum_sequencer_path = "/Game/Environments/THPS2/Venice/"
                                    "Venice_Design.Venice_Design.PersistentLevel.BP_IGE_SeqBum";
constexpr auto ige_enable_path = "/Game/Shared/Levels/InGameEvent/"
                                 "BP_InGameEvent_Base.BP_InGameEvent_Base_C.SetInGameEventEnable";
constexpr auto bum_npc_enable_path =
    "/Game/Environments/THPS2/Venice/Blueprints/OllieMagicBum/Components/"
    "BP_NPC_VEN_OllieMagicBum.BP_NPC_VEN_OllieMagicBum_C.BPI_IGE_SetEnable";
constexpr auto despawn_effects_path =
    "/Game/Shared/Utilities/Blueprints/EffectSpawner/"
    "BP_InteractEffectSpawnerUtility_ActorComp.BP_InteractEffectSpawnerUtility_"
    "ActorComp_C.DespawnEffects";
const unreal::Names *names = nullptr;
Address objects = 0, hide_function = 0, collision_function = 0, init_function = 0;
Address visibility_function = 0, get_visibility_function = 0;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
Collect stat_collect = nullptr;
std::map<std::string, Address> stat_audio;
bool active = false;
bool stat_checks = false;
bool symbol_checks = false;
thread_local Id collecting_pickup = 0;

struct CollectingPickup {
  Id previous = collecting_pickup;

  explicit CollectingPickup(Id value) { collecting_pickup = value; }

  ~CollectingPickup() { collecting_pickup = previous; }
};

std::string current_world;
std::uint8_t current_mode = 0;
Address world_address = 0, mode_function = 0, progress_system = 0, empty_tag = 0;
std::int32_t progress_system_index = -1;
Query native_query = nullptr;
InternalComplete restore_complete = nullptr;
SoftCopy copy_soft = nullptr;

struct Progress {
  Id id;
  Address goal, map;
  std::int32_t goal_index, map_index;
};

std::vector<Progress> progress;
GapRecord restore_gap = nullptr;
GapCount native_gap_count = nullptr;
SaveReady native_save_ready = nullptr;
Address gap_system_function = 0, player_controller_function = 0, player_profile_function = 0;
unsigned saved_game_offset = 0;
bool gap_progress_properties_valid = false;

struct GapProgress {
  Id id;
  Address gap;
  std::int32_t index;
};

std::vector<GapProgress> gap_progress;
std::chrono::steady_clock::time_point last_gap_sync{};
thread_local Id completing = 0;
thread_local bool native_forwarded = false;
thread_local bool internal_forwarded = false;
thread_local unsigned preview_depth = 0;
thread_local bool restoring_progress = false;

struct RestoreScope {
  bool previous = restoring_progress;

  RestoreScope() { restoring_progress = true; }

  ~RestoreScope() { restoring_progress = previous; }
};

struct Target {
  Address object;
  std::int32_t index;
  bool hidden, collision;
};

struct ActorArray {
  Address data;
  std::int32_t length, capacity;
};

struct Goal {
  Address object;
  std::int32_t index;
  Id id;
  bool initialized = false, suspended = false;
  std::vector<Target> targets;
};

std::vector<Goal> goals;
Address bum_sequencer = 0, bum_enable = 0, disabled_bum = 0;
Address despawn_effects = 0;
std::int32_t disabled_bum_index = -1;
std::chrono::steady_clock::time_point next_bum_lookup{};

struct GoalRow {
  Address object;
  std::int32_t index;
  Id id;
  bool collapsed = false;
  std::uint8_t previous = 0;
};

std::vector<GoalRow> rows;

struct StatActor {
  Address object;
  std::int32_t index;
  Id id;
  std::string world;
  bool symbol;
};

std::vector<StatActor> stat_actors;
Address pickup_project = 0, pickup_line = 0, pickup_position = 0;
bool pickup_properties_valid = false;
Address pickup_scan_world = 0;
std::string pickup_scan_name;
unsigned pickup_scan_kinds = 0;
std::chrono::steady_clock::time_point pickup_lookup{};

bool gameplay_completed(Id id) {
  return thps12_ap_completed(id) && !thps12_ap_needs_goal_check(id);
}

bool submit_check(Id id) {
  return !restoring_progress && thps12_ap_complete(id);
}

Id stat_location(Address object, bool symbol = false) {
  const auto path = names->path(object);
  for (const auto &point : profile[symbol ? "vv_symbols" : "stat_points"])
    for (const auto &actor : point["actors"])
      if (!_stricmp(actor.asCString(), path.c_str()))
        return point["id"].asInt64();
  return 0;
}

void stat_notice(Id id) {
  static const auto roster = parse_json(skater_catalog_json);
  std::string style;
  for (const auto &skater : roster)
    if (skater["tag"].asString() == thps12_ap_skater()) {
      style = " (" + skater["style"].asString() + ")";
      break;
    }
  for (const auto &point : profile["stat_points"])
    if (point["id"].asInt64() == id) {
      const auto text =
          "Stat pickup: " + point["level"].asString() + " / " + point["name"].asString() + style;
      console::notify(text);
      if (diagnostic)
        diagnostic("native_stat_pickup", text);
      return;
    }
}

void remember_stat(Address object, bool symbol) {
  const auto id = stat_location(object, symbol);
  if (!id || !object)
    return;
  if (std::any_of(stat_actors.begin(), stat_actors.end(),
                  [object](const auto &actor) { return actor.object == object; }))
    return;
  for (const auto &point : profile[symbol ? "vv_symbols" : "stat_points"])
    if (point["id"].asInt64() == id) {
      stat_actors.push_back(
          {object, unreal::object_index(object), id, point["world"].asString(), symbol});
      return;
    }
}

void hide_stat(Address actor) {
  std::uint8_t hidden = 1, collision = 0;
  if (hide_function && collision_function) {
    if (!(unreal::read<std::uint8_t>(actor + 0x58) & 1))
      event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(hide_function), &hidden);
    if (unreal::read<std::uint8_t>(actor + 0x5c) & 4)
      event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(collision_function),
            &collision);
  }
}

Id location(Address goal) {
  const auto path = names->path(goal);
  for (const auto &mission : profile["missions"])
    if (mission["asset"].asString() == path)
      return mission["location"].asInt64();
  return 0;
}

bool system_scope(Address system) {
  const auto tour = unreal::read<std::uint8_t>(system + 0x1e0);
  return active && names->is_a(system, "GoalSystem") && (tour == 1 || tour == 2);
}

bool manager_scope(Address manager) {
  const auto path = names->path(manager);
  const bool park =
      std::any_of(profile["parks"].begin(), profile["parks"].end(), [&](const auto &binding) {
        const auto world = binding["world"].asString();
        return path.rfind(world.substr(0, world.find_last_of('/') + 1), 0) == 0;
      });
  if (!park || path.find(".PersistentLevel.") == std::string::npos ||
      names->object_name(unreal::read<Address>(manager + 0x10)) != "BP_Goal_Level_Manager_C" ||
      unreal::read<std::uint8_t>(manager + 0x428) != 1 ||
      !system_scope(unreal::read<Address>(manager + 0x450)))
    return false;
  return true;
}

Id component_location(Address object) {
  static const std::array<const char *, 6> classes{"BP_Goal_Base_C",          "BPC_Goal_Collect_C",
                                                   "BP_Goal_Collect_SKATE_C", "BP_Goal_Score_C",
                                                   "BP_Goal_Score_Combo_C",   "BP_Goal_Gap_C"};
  const auto cls = names->object_name(unreal::read<Address>(object + 0x10));
  if (std::find(classes.begin(), classes.end(), cls) == classes.end() &&
      !names->is_a(object, "BP_Goal_Base_C"))
    return 0;
  // Manager is not populated yet at GoalInit (or for saved completed goals)
  if (!manager_scope(unreal::read<Address>(object + 0x20)))
    return 0;
  return location(unreal::read<Address>(object + 0xb8));
}

using unreal::valid;

void update_mode() {
  current_mode = 0;
  if (!world_address)
    return;
  if (!mode_function) {
    static std::chrono::steady_clock::time_point previous{};
    const auto now = std::chrono::steady_clock::now();
    if (now - previous < std::chrono::seconds(2))
      return;
    previous = now;
    constexpr auto path = "/Script/Base.AlcatrazGameState.GetSubGameModeType";
    const auto fn = names->find(objects, path);
    const auto property = names->find(objects, "/Script/Engine.World.GameState");
    if (fn && unreal::read<std::uint16_t>(fn + 0x9e) == 1 &&
        !unreal::read<std::uint16_t>(fn + 0xa0) && property &&
        unreal::read<std::uint32_t>(property + 0x44) == 0x130 &&
        unreal::read<std::int32_t>(property + 0x34) == 8)
      mode_function = fn;
  }
  if (!mode_function)
    return;
  const auto state = unreal::read<Address>(world_address + 0x130);
  if (state && names->is_a(state, "AlcatrazGameState"))
    event(reinterpret_cast<void *>(state), reinterpret_cast<void *>(mode_function), &current_mode);
}

void reconcile() {
  if (!thps12_ap_ready() || !native_query || !restore_complete || !copy_soft ||
      !valid(progress_system, progress_system_index) || !system_scope(progress_system))
    return;
  static std::chrono::steady_clock::time_point previous{};
  const auto now = std::chrono::steady_clock::now();
  if (now - previous < std::chrono::seconds(1))
    return;
  previous = now;
  if (progress.empty()) {
    std::vector<std::string> paths;
    for (const auto &binding : profile["missions"])
      paths.push_back(binding["asset"].asString());
    for (const auto &park : profile["parks"])
      paths.push_back(park["asset"].asString());
    const auto bound = names->find_many(objects, paths);
    for (const auto &binding : profile["missions"]) {
      const auto goal = bound.find(binding["asset"].asString());
      if (goal == bound.end())
        continue;
      for (const auto &park : profile["parks"])
        if (binding["level"] == park["key"]) {
          const auto map = bound.find(park["asset"].asString());
          if (map != bound.end())
            progress.push_back({binding["location"].asInt64(), goal->second, map->second,
                                unreal::object_index(goal->second),
                                unreal::object_index(map->second)});
        }
    }
  }
  const auto tag = unreal::read<std::uint8_t>(progress_system + 0x1e0) == 2
                       ? progress_system + 0x130
                       : empty_tag;
  for (const auto &entry : progress) {
    if (!valid(entry.goal, entry.goal_index) || !valid(entry.map, entry.map_index) ||
        !gameplay_completed(entry.id) ||
        native_query(reinterpret_cast<void *>(progress_system),
                     reinterpret_cast<void *>(entry.goal)))
      continue;
    std::array<unsigned char, 40> context{};
    copy_soft(context.data(), reinterpret_cast<void *>(entry.map + 0x30));
    // silent internal restore skips feedback/rewards
    RestoreScope restore;
    restore_complete(reinterpret_cast<void *>(progress_system),
                     reinterpret_cast<void *>(entry.goal), context.data(), 1,
                     reinterpret_cast<void *>(tag));
    diagnostic("native_progress_restored", std::to_string(entry.id));
  }
}

void reconcile_gaps() {
  if (!active || !thps12_ap_ready() || !world_address || restoring_progress ||
      (!classic_active() && current_world != "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd") ||
      !restore_gap || !native_gap_count || !native_save_ready || !gap_system_function ||
      !player_controller_function || !player_profile_function || !gap_progress_properties_valid)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_gap_sync < std::chrono::seconds(1))
    return;
  last_gap_sync = now;

  struct System {
    Address context, result;
  } system{world_address, 0};

  struct Controller {
    Address context;
    int player, padding;
    Address result;
  } controller{world_address, 0, 0, 0};

  event(reinterpret_cast<void *>(world_address), reinterpret_cast<void *>(gap_system_function),
        &system);
  event(reinterpret_cast<void *>(world_address),
        reinterpret_cast<void *>(player_controller_function), &controller);
  if (!unreal::live(system.result) ||
      !names->is_a(system.result, "GapSystem") ||
      !unreal::live(controller.result) ||
      !names->is_a(controller.result, "AlcatrazPlayerController"))
    return;
  const auto player = unreal::read<Address>(controller.result + 0x290);
  const auto player_state = unreal::read<Address>(controller.result + 0x220);
  if (!unreal::live(player) ||
      !names->is_a(player, "AlcatrazLocalPlayer") ||
      unreal::read<Address>(system.result + 0x20) != player ||
      !unreal::live(player_state) ||
      !names->is_a(player_state, "AlcatrazPlayerState") ||
      names->path(player_state).rfind(current_world + ".PersistentLevel.", 0) != 0)
    return;
  if (!skaters::matches_native_tag(unreal::read<std::uint64_t>(player_state + 0x3b8)))
    return;
  System player_profile{world_address, 0};
  event(reinterpret_cast<void *>(world_address), reinterpret_cast<void *>(player_profile_function),
        &player_profile);
  if (!unreal::live(player_profile.result) ||
      !names->is_a(player_profile.result, "AlcatrazPlayerProfile") ||
      unreal::read<Address>(player_profile.result + 0x20) != player ||
      !native_save_ready(reinterpret_cast<void *>(player_profile.result)))
    return;
  const auto saved_game = unreal::read<Address>(player_profile.result + saved_game_offset);
  if (!unreal::live(saved_game) ||
      !names->is_a(saved_game, "AlcatrazSaveGame"))
    return;
  const auto saved_skaters = unreal::read<std::int32_t>(saved_game + 0x208);
  const auto loaded_skaters = unreal::read<std::int32_t>(system.result + 0x40);
  // RecordGap can run before its save interface imports the career's skater map
  if (saved_skaters < 0 || saved_skaters > 4096 || loaded_skaters < 0 || loaded_skaters > 4096 ||
      (saved_skaters && !loaded_skaters))
    return;
  if (std::any_of(gap_progress.begin(), gap_progress.end(),
                  [](const auto &gap) { return !valid(gap.gap, gap.index); }))
    gap_progress.clear();
  if (gap_progress.empty()) {
    std::vector<std::string> paths;
    for (const auto &gap : profile["gaps"])
      paths.push_back(gap["asset"].asString());
    const auto resolved = names->find_many(objects, paths);
    for (const auto &gap : profile["gaps"]) {
      const auto found = resolved.find(gap["asset"].asString());
      if (found != resolved.end() &&
          unreal::live(found->second) &&
          names->is_a(found->second, "GapData") &&
          !unreal::read<std::uint8_t>(found->second + 0x4c))
        gap_progress.push_back({gap["location"].asInt64(), found->second,
                                unreal::object_index(found->second)});
    }
  }
  for (const auto &gap : gap_progress) {
    if (!thps12_ap_completed(gap.id) || native_gap_count(reinterpret_cast<void *>(system.result),
                                                         reinterpret_cast<void *>(gap.gap)) != 0)
      continue;
    // Native recording updates must not overwrite ap checks
    RestoreScope restore;
    restore_gap(reinterpret_cast<void *>(system.result), reinterpret_cast<void *>(gap.gap),
                reinterpret_cast<void *>(player_state));
    diagnostic(native_gap_count(reinterpret_cast<void *>(system.result),
                                reinterpret_cast<void *>(gap.gap)) > 0
                   ? "native_gap_restored"
                   : "native_gap_restore_deferred",
               std::to_string(gap.id));
  }
}

Goal &remember(Address object, Id id) {
  auto found = std::find_if(goals.begin(), goals.end(),
                            [object](const auto &goal) { return goal.object == object; });
  const auto index = unreal::object_index(object);
  if (found != goals.end()) {
    if (found->index != index || found->id != id)
      *found = {object, index, id, false, false, {}};
    return *found;
  }
  goals.push_back({object, index, id, false, false, {}});
  return goals.back();
}

std::vector<Address> actor_array(Address address) {
  const auto array = unreal::read<ActorArray>(address);
  if (array.length <= 0 || array.length > array.capacity || array.capacity > 256)
    return {};
  std::vector<Address> entries(static_cast<std::size_t>(array.length));
  if (!unreal::copy(array.data, entries.data(), entries.size() * sizeof(Address)))
    return {};
  return entries;
}

void hide_goal_actor(Goal &goal, Address actor, const std::string &level) {
  const auto index = unreal::object_index(actor);
  if (!valid(actor, index) || names->path(actor).rfind(level, 0) != 0 ||
      names->is_a(actor, "BP_Gap_Base_C"))
    return;
  if (std::any_of(goal.targets.begin(), goal.targets.end(), [actor, index](const auto &target) {
        return target.object == actor && target.index == index;
      }))
    return;
  goal.targets.push_back({actor, index, (unreal::read<std::uint8_t>(actor + 0x58) & 1) != 0,
                          (unreal::read<std::uint8_t>(actor + 0x5c) & 4) != 0});
  std::uint8_t collision = 0, hidden = 1;
  event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(collision_function), &collision);
  event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(hide_function), &hidden);
}

void suspend(Goal &goal) {
  if (goal.suspended || !hide_function || !collision_function)
    return;
  if (goal.id == school_tables || goal.id == venice_bum) {
    goal.suspended = true;
    return;
  }
  if (names->is_a(goal.object, "BPC_Goal_Collect_C") ||
      names->is_a(goal.object, "BP_Goal_Collect_SKATE_C")) {
    const auto actors = actor_array(goal.object + (goal.initialized ? 0x178 : 0x168));
    if (actors.empty())
      return;
    const auto manager_path = names->path(unreal::read<Address>(goal.object + 0x20));
    const auto marker = manager_path.find(".PersistentLevel.");
    if (marker == std::string::npos)
      return;
    const auto level = manager_path.substr(0, marker + 17);
    for (auto actor : actors)
      hide_goal_actor(goal, actor, level);
  }
  goal.suspended = true;
}

void resume(Goal &goal) {
  for (const auto &target : goal.targets)
    if (valid(target.object, target.index)) {
      std::uint8_t hidden = target.hidden, collision = target.collision;
      event(reinterpret_cast<void *>(target.object), reinterpret_cast<void *>(hide_function),
            &hidden);
      event(reinterpret_cast<void *>(target.object), reinterpret_cast<void *>(collision_function),
            &collision);
    }
  goal.targets.clear();
  goal.suspended = false;
}

bool contract(Address function, const std::string &path) {
  const auto &expected = profile["reflected_contracts"][path];
  return !expected.isNull() &&
         unreal::read<std::uint16_t>(function + 0x9e) == expected["parms_size"].asUInt() &&
         unreal::read<std::uint16_t>(function + 0xa0) == expected["return_offset"].asUInt() &&
         (!expected.isMember("script_size") ||
          unreal::read<std::uint32_t>(function + 0x60) == expected["script_size"].asUInt());
}

void despawn_bum_sleep_effect(Address npc) {
  const auto spawner = unreal::object_property(npc, L"Sleeping_Effect");
  if (!names->is_a(spawner, "BP_InteractEffectSpawnerUtility_ActorComp_C"))
    return;
  if (!despawn_effects) {
    const auto function = names->find(objects, despawn_effects_path);
    if (!function || !contract(function, despawn_effects_path))
      return;
    despawn_effects = function;
  }
  alignas(Address) std::array<std::uint8_t, 16> params{
      1}; // soft kill all effects
  event(reinterpret_cast<void *>(spawner), reinterpret_cast<void *>(despawn_effects),
        params.data());
}

void update_magic_bum() {
  if (current_world != venice_world || !classic_active())
    return;
  if (!bum_sequencer || !bum_enable) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_bum_lookup)
      return;
    next_bum_lookup = now + std::chrono::seconds(1);
    const auto found = names->find_many(objects, {bum_sequencer_path, ige_enable_path});
    const auto sequencer = found.find(bum_sequencer_path), function = found.find(ige_enable_path);
    if (sequencer == found.end() || function == found.end() ||
        !contract(function->second, ige_enable_path))
      return;
    bum_sequencer = sequencer->second;
    bum_enable = function->second;
  }
  const auto actor = unreal::object_property(bum_sequencer, L"CurrIGENet");
  if (!names->is_a(actor, "BP_VEN_OllieMagicBum_IGE_C"))
    return;
  const auto index = unreal::object_index(actor);
  const bool disabled = actor == disabled_bum && index == disabled_bum_index;
  const bool should_disable = !thps12_ap_available(venice_bum) || gameplay_completed(venice_bum);
  if (should_disable == disabled)
    return;
  // call vanilla disable func for vb bum
  std::uint8_t enable = !should_disable;
  event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(bum_enable), &enable);
  disabled_bum = should_disable ? actor : 0;
  disabled_bum_index = should_disable ? index : -1;
}

void stat_sound(Address actor) {
  const std::string function = "/Script/AkAudio.AkComponent.PostAkEvent";
  const std::string component_property =
      "/Game/Shared/Collectibles/"
      "BP_Collectible_StatPoint.BP_Collectible_StatPoint_C.SFXComponent";
  const std::string cue = "/Game/Audio/Events/UI/"
                          "UI_InGame_Stat_Point_Collect_Play.UI_InGame_Stat_Point_Collect_Play";
  const auto &expected = profile["reflected_contracts"][function];
  if (expected.isNull())
    return;
  if (stat_audio.empty() ||
      std::any_of(stat_audio.begin(), stat_audio.end(), [](const auto &entry) {
        return !unreal::live(entry.second) ||
               names->path(entry.second) != entry.first;
      })) {
    std::vector<std::string> paths{function, component_property, cue};
    for (const auto &name : expected["parameters"].getMemberNames())
      paths.push_back(function + "." + name);
    stat_audio = names->find_many(objects, paths);
    if (stat_audio.size() != paths.size()) {
      stat_audio.clear();
      return;
    }
  }
  const auto fn = stat_audio[function], property = stat_audio[component_property],
             sound = stat_audio[cue];
  if (!contract(fn, function) || !names->is_a(fn, "Function") ||
      !names->is_a(sound, "AkAudioEvent") ||
      names->object_name(unreal::read<Address>(property + 16)) != "ObjectProperty" ||
      unreal::read<std::uint32_t>(property + 0x44) != 0x280 ||
      unreal::read<std::int32_t>(property + 0x34) != 8)
    return;
  for (const auto &name : expected["parameters"].getMemberNames())
    if (unreal::read<std::uint32_t>(stat_audio[function + "." + name] + 0x44) !=
        expected["parameters"][name].asUInt())
      return;
  const auto component = unreal::read<Address>(actor + 0x280);
  if (!unreal::live(component) ||
      !names->is_a(component, "AkComponent") || unreal::read<Address>(component + 0x20) != actor)
    return;
  std::array<unsigned char, 68> parameters{};
  std::memcpy(parameters.data(), &sound, sizeof sound);
  event(reinterpret_cast<void *>(component), reinterpret_cast<void *>(fn), parameters.data());
  if (diagnostic)
    diagnostic("stat_pickup_sound", names->path(actor) + " | playing_id: " +
                                        std::to_string(unreal::read<std::int32_t>(
                                            reinterpret_cast<Address>(parameters.data()) + 64)));
}

bool ui_scope() {
  if (current_world == "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd")
    return true;
  return std::any_of(goals.begin(), goals.end(), [](const auto &goal) {
    return valid(goal.object, goal.index) && component_location(goal.object) != 0;
  });
}

void filter_row(GoalRow &row) {
  if (!visibility_function || !get_visibility_function || !valid(row.object, row.index) ||
      !ui_scope())
    return;
  std::uint8_t visibility = 255;
  event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(get_visibility_function),
        &visibility);
  if (visibility > 4)
    return;
  const bool unlocked = thps12_ap_has_location(row.id) && thps12_ap_available(row.id);
  if (!unlocked) {
    if (!row.collapsed && diagnostic)
      diagnostic("mission_row_hidden", std::to_string(row.id));
    if (!row.collapsed || visibility != 1)
      row.previous = visibility;
    row.collapsed = true;
    if (visibility != 1) {
      std::uint8_t collapsed = 1;
      event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(visibility_function),
            &collapsed);
    }
  } else if (row.collapsed) {
    if (visibility == 1)
      event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(visibility_function),
            &row.previous);
    row.collapsed = false;
    if (diagnostic)
      diagnostic("mission_row_restored", std::to_string(row.id));
  }
}

void remember_row(Address object) {
  const auto id = location(unreal::read<Address>(object + 0x2e8));
  if (names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return;
  const auto index = unreal::object_index(object);
  auto found = std::find_if(rows.begin(), rows.end(),
                            [object](const auto &row) { return row.object == object; });
  if (found != rows.end() && found->index == index && found->id != id && found->collapsed) {
    std::uint8_t visibility = 255;
    event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(get_visibility_function),
          &visibility);
    if (visibility == 1)
      event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(visibility_function),
            &found->previous);
  }
  if (!id) {
    if (found != rows.end())
      rows.erase(found);
    return;
  }
  if (found == rows.end()) {
    if (rows.size() >= 256)
      return;
    rows.push_back({object, index, id});
    found = rows.end() - 1;
  } else if (found->index != index || found->id != id)
    *found = {object, index, id};
  filter_row(*found);
}

struct Completion {
  Id previous = completing;
  bool forwarded = native_forwarded;
  bool internal = internal_forwarded;

  explicit Completion(Id id) {
    completing = id;
    native_forwarded = internal_forwarded = false;
  }

  ~Completion() {
    completing = previous;
    native_forwarded = forwarded;
    internal_forwarded = internal;
  }
};

void resolve_targets() {
  for (auto entry :
       {std::pair<const char *, Address *>{"/Script/Base.GapSystem.GetGapSystem",
                                           &gap_system_function},
        {"/Script/Engine.GameplayStatics.GetPlayerController", &player_controller_function},
        {"/Script/Base.AlcatrazPlayerProfile.GetPlayerProfile", &player_profile_function}}) {
    const auto fn = names->find(objects, entry.first);
    bool matched = fn && contract(fn, entry.first);
    for (const auto &name :
         profile["reflected_contracts"][entry.first]["parameters"].getMemberNames()) {
      const auto field = names->find(objects, std::string(entry.first) + "." + name);
      matched &=
          field && unreal::read<std::uint32_t>(field + 0x44) ==
                       profile["reflected_contracts"][entry.first]["parameters"][name].asUInt();
    }
    if (matched)
      *entry.second = fn;
  }
  constexpr auto saved_game_path = "/Script/Base.AlcatrazPlayerProfile.SavedGame";
  saved_game_offset = profile["career_properties"][saved_game_path]["offset"].asUInt();
  gap_progress_properties_valid = saved_game_offset != 0;
  for (auto entry :
       {std::pair<const char *, unsigned>{"/Script/Engine.Controller.PlayerState", 0x220},
        {"/Script/Engine.PlayerController.Player", 0x290},
        {saved_game_path, saved_game_offset}}) {
    const auto field = names->find(objects, entry.first);
    gap_progress_properties_valid &= field &&
                                     unreal::read<std::uint32_t>(field + 0x44) == entry.second &&
                                     unreal::read<std::int32_t>(field + 0x34) == 8;
  }
  const auto gap_save = names->find(objects, "/Script/Base.AlcatrazSaveGame.GapSaveData");
  gap_progress_properties_valid &= gap_save &&
                                   unreal::read<std::uint32_t>(gap_save + 0x44) == 0x200 &&
                                   unreal::read<std::int32_t>(gap_save + 0x34) == 80;
  const auto skater_info =
      names->find(objects, "/Script/Base.AlcatrazPlayerState.ReplicatedSkaterInfo");
  const auto skater_tag = names->find(objects, "/Script/Base.ReplicatedSkaterInfo.SkaterTag");
  gap_progress_properties_valid &= skater_info &&
                                   unreal::read<std::uint32_t>(skater_info + 0x44) == 0x3b8 &&
                                   unreal::read<std::int32_t>(skater_info + 0x34) == 104 &&
                                   skater_tag && !unreal::read<std::uint32_t>(skater_tag + 0x44) &&
                                   unreal::read<std::int32_t>(skater_tag + 0x34) == 8;
  for (auto entry : {std::pair<const char *, Address *>{"/Script/Engine.Actor.SetActorHiddenInGame",
                                                        &hide_function},
                     {"/Script/Engine.Actor.SetActorEnableCollision", &collision_function}}) {
    const auto function = names->find(objects, entry.first);
    if (function && contract(function, entry.first))
      *entry.second = function;
  }
  const auto property =
      names->find(objects, "/Game/UI/Widgets/Widget_MapGoal.Widget_MapGoal_C.Map Goal Data");
  if (property && unreal::read<std::uint32_t>(property + 0x44) == 0x2e8 &&
      unreal::read<std::int32_t>(property + 0x34) == 8) {
    for (auto entry : {std::pair<const char *, Address *>{"/Script/UMG.Widget.SetVisibility",
                                                          &visibility_function},
                       {"/Script/UMG.Widget.GetVisibility", &get_visibility_function}}) {
      const auto function = names->find(objects, entry.first);
      if (function && contract(function, entry.first))
        *entry.second = function;
    }
  }
}
} // namespace

bool restoring() {
  return restoring_progress;
}

void initialize(const unreal::Names *lookup, Address object_array, const Json::Value &build,
                Event invoke, Diagnostic trace, Collect collect) {
  names = lookup;
  objects = object_array;
  profile = build;
  event = invoke;
  diagnostic = trace;
  stat_collect = collect;
  stat_audio.clear();
  resolve_targets();
}

void tick(bool isolated, const std::string &world, Address world_object) {
  world_address = world_object;
  if (isolated && thps12_ap_ready()) {
    const auto checks = thps12_ap_pickup_checks();
    stat_checks = (checks & THPS12_STAT_POINT_CHECKS) != 0;
    symbol_checks = (checks & THPS12_VV_SYMBOL_CHECKS) != 0;
  }
  if (isolated && thps12_ap_ready() &&
      (!hide_function || !collision_function || !visibility_function || !get_visibility_function)) {
    static std::chrono::steady_clock::time_point previous{};
    const auto now = std::chrono::steady_clock::now();
    if (now - previous >= std::chrono::seconds(2)) {
      previous = now;
      resolve_targets();
    }
  }
  if (!active && isolated && thps12_ap_ready() &&
      world == "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd" && hide_function &&
      collision_function) {
    active = true;
    diagnostic("mission_gates_active", "AP career mission guards enabled");
  }
  if (world != current_world) {
    const auto root = world.substr(0, world.find_last_of('/') + 1);
    goals.erase(std::remove_if(
                    goals.begin(), goals.end(),
                    [&](const auto &goal) { return names->path(goal.object).rfind(root, 0) != 0; }),
                goals.end());
    current_world = world;
    gap_progress.clear();
    bum_sequencer = disabled_bum = 0;
    disabled_bum_index = -1;
    next_bum_lookup = {};
  }
  if (!active)
    return;
  update_mode();
  reconcile();
  reconcile_gaps();
  stat_actors.erase(
      std::remove_if(stat_actors.begin(), stat_actors.end(),
                     [](const auto &actor) { return !valid(actor.object, actor.index); }),
      stat_actors.end());
  const bool classic = classic_active();
  for (const auto &actor : stat_actors)
    if ((actor.symbol ? symbol_checks : stat_checks) && actor.world == current_world && classic &&
        thps12_ap_ready() && (gameplay_completed(actor.id) || !thps12_ap_has_location(actor.id)))
      hide_stat(actor.object);
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [](const auto &row) { return !valid(row.object, row.index); }),
             rows.end());
  for (auto &row : rows)
    filter_row(row);
  goals.erase(std::remove_if(goals.begin(), goals.end(),
                             [](const auto &goal) { return !valid(goal.object, goal.index); }),
              goals.end());
  // snapshot the list because native GoalInit may recursively dispatch and remember another component
  std::vector<Address> pending;
  for (auto &goal : goals) {
    if (!valid(goal.object, goal.index) || component_location(goal.object) != goal.id)
      continue;
    const bool available = thps12_ap_available(goal.id) && !gameplay_completed(goal.id);
    if (!available)
      suspend(goal);
    else {
      if (goal.suspended || !goal.targets.empty())
        resume(goal);
      if (!goal.initialized)
        pending.push_back(goal.object);
    }
  }
  for (auto object : pending)
    if (init_function) {
      event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(init_function), nullptr);
      const auto found = std::find_if(goals.begin(), goals.end(),
                                      [object](const auto &goal) { return goal.object == object; });
      if (found != goals.end())
        found->initialized = true;
      diagnostic("mission_initialized", std::to_string(component_location(object)));
    }
  update_magic_bum();
}

void draw_pickups(Address canvas, bool stats, bool symbols) {
  if ((!stats && !symbols) || !active || !thps12_ap_ready() || !classic_active() || !names ||
      !event)
    return;
  if (!pickup_properties_valid || !pickup_project || !pickup_line || !pickup_position) {
    const auto now = std::chrono::steady_clock::now();
    if (now - pickup_lookup < std::chrono::seconds(2))
      return;
    pickup_lookup = now;
    pickup_properties_valid = !profile["pickup_marker_properties"].empty();
    for (const auto &path : profile["pickup_marker_properties"].getMemberNames()) {
      const auto property = names->find(objects, path);
      const auto &expected = profile["pickup_marker_properties"][path];
      pickup_properties_valid &=
          property &&
          names->object_name(unreal::read<Address>(property + 16)) ==
              expected["class"].asString() &&
          unreal::read<std::uint32_t>(property + 0x44) == expected["offset"].asUInt() &&
          unreal::read<std::int32_t>(property + 0x34) == expected["size"].asInt();
      if (expected.isMember("bool_layout"))
        for (unsigned i = 0; i < 4; ++i)
          pickup_properties_valid &= unreal::read<std::uint8_t>(property + 0x70 + i) ==
                                     expected["bool_layout"][i].asUInt();
    }
    for (const auto entry :
         {std::pair<const char *, Address *>{"/Script/Engine.Canvas.K2_Project", &pickup_project},
          {"/Script/Engine.Canvas.K2_DrawLine", &pickup_line},
          {"/Script/Engine.SceneComponent.K2_GetComponentLocation", &pickup_position}}) {
      const auto function = names->find(objects, entry.first);
      bool supported = function && contract(function, entry.first);
      for (const auto &parameter :
           profile["reflected_contracts"][entry.first]["parameters"].getMemberNames()) {
        const auto property = names->find(objects, std::string(entry.first) + "." + parameter);
        supported &=
            property &&
            unreal::read<std::uint32_t>(property + 0x44) ==
                profile["reflected_contracts"][entry.first]["parameters"][parameter].asUInt();
      }
      *entry.second = supported ? function : 0;
    }
    if (!pickup_properties_valid || !pickup_project || !pickup_line || !pickup_position)
      return;
  }
  const unsigned kinds = (stats ? 1U : 0U) | (symbols ? 2U : 0U);
  if (pickup_scan_world != world_address || pickup_scan_name != current_world) {
    pickup_scan_world = world_address;
    pickup_scan_name = current_world;
    pickup_scan_kinds = 0;
  }
  if ((pickup_scan_kinds & kinds) != kinds) {
    // one fallback scan per loaded world/type. later streamed actors arrive through dispatch.
    for (const bool symbol : {false, true})
      if ((kinds & (symbol ? 2U : 1U)) && !(pickup_scan_kinds & (symbol ? 2U : 1U))) {
        std::vector<std::string> paths;
        for (const auto &point : profile[symbol ? "vv_symbols" : "stat_points"])
          if (point["world"].asString() == current_world)
            for (const auto &path : point["actors"])
              paths.push_back(path.asString());
        for (const auto &found : names->find_many(objects, paths))
          remember_stat(found.second, symbol);
      }
    pickup_scan_kinds |= kinds;
  }
  static const auto roster = parse_json(skater_catalog_json);
  unsigned style_mask = 0;
  for (const auto &skater : roster)
    if (skater["tag"].asString() == thps12_ap_skater())
      style_mask = 1U << skater["native_style"].asUInt();
  for (const auto &actor : stat_actors) {
    if (!(actor.symbol ? symbols : stats) || actor.world != current_world ||
        !valid(actor.object, actor.index) || !names->is_a(actor.object, "Collectible") ||
        (unreal::read<std::uint8_t>(actor.object + 0x58) & 1) ||
        !(unreal::read<std::uint8_t>(actor.object + 0x5c) & 4) ||
        (thps12_ap_has_location(actor.id) && gameplay_completed(actor.id)))
      continue;
    const auto required_style = unreal::read<std::uint32_t>(actor.object + 0x21c);
    if (required_style && !(required_style & style_mask))
      continue;
    const auto component = unreal::read<Address>(actor.object + 0x258);
    const auto visibility = unreal::read<std::uint8_t>(component + 0x14c);
    if (!names->is_a(component, "SceneComponent") || !(visibility & 32) || (visibility & 64))
      continue;
    markers::Position position{};
    event(reinterpret_cast<void *>(component), reinterpret_cast<void *>(pickup_position),
          &position);
    markers::cross(canvas, position,
                   actor.symbol ? markers::Color{0.2f, 1, 0.25f, 1} : markers::Color{1, 0.5f, 0, 1},
                   event, pickup_project, pickup_line);
  }
}

bool classic_active() {
  if (active && world_address)
    return (current_mode == 2 || current_mode == 3) &&
           std::any_of(profile["parks"].begin(), profile["parks"].end(),
                       [](const auto &park) { return park["world"].asString() == current_world; });
  return active && std::any_of(goals.begin(), goals.end(), [](const auto &goal) {
           return valid(goal.object, goal.index) &&
                  manager_scope(unreal::read<Address>(goal.object + 0x20));
         });
}

void remember_system(void *system) {
  const auto object = reinterpret_cast<Address>(system);
  if (system_scope(object) && unreal::live(object)) {
    progress_system = object;
    progress_system_index = unreal::object_index(object);
  }
}

void configure_progress(Query query, InternalComplete complete, SoftCopy copy, Address tag) {
  native_query = query;
  restore_complete = complete;
  copy_soft = copy;
  empty_tag = tag;
}

void configure_gap_progress(GapRecord record, GapCount count, SaveReady ready) {
  restore_gap = record;
  native_gap_count = count;
  native_save_ready = ready;
  gap_progress.clear();
  last_gap_sync = {};
}

void dispatch(void *object_ptr, void *function_ptr, void *parameters, void *result, bool script,
              Event original) {
  const auto object = reinterpret_cast<Address>(object_ptr),
             function = reinterpret_cast<Address>(function_ptr);
  const auto label = names->object_name(function);
  const auto invoke = [&] {
    original(object_ptr, script ? parameters : function_ptr, script ? result : parameters);
  };
  const auto pickup_class = names->object_name(unreal::read<Address>(object + 16));
  // keep table model active (school I) but gate its one-shot event before it uses the trigger
  if (active && label == "IGEStartSuccessEvent" && pickup_class == "BP_SCL_Table_IGE_A_C" &&
      current_world == "/Game/Environments/THPS1/School/School.School" && classic_active() &&
      !gameplay_completed(school_tables) && !thps12_ap_available(school_tables) &&
      contract(function, names->path(function)))
    return;
  if (active && label == "IGEStartSuccessEvent" && pickup_class == "BP_VEN_OllieMagicBum_IGE_C" &&
      current_world == venice_world && classic_active() && !thps12_ap_available(venice_bum) &&
      contract(function, names->path(function)))
    return;
  if (active && label == "BPI_IGE_SetEnable" && pickup_class == "BP_NPC_VEN_OllieMagicBum_C" &&
      current_world == venice_world && classic_active() &&
      names->path(function) == bum_npc_enable_path && contract(function, bum_npc_enable_path)) {
    const auto locals = script ? unreal::read<Address>(reinterpret_cast<Address>(parameters) + 0x28)
                               : reinterpret_cast<Address>(parameters);
    std::uint8_t enable = 1;
    const bool disabling = unreal::copy(locals, &enable, sizeof enable) && !enable;
    invoke();
    if (disabling)
      despawn_bum_sleep_effect(object);
    return;
  }
  if (active && (pickup_class == "BP_Collectible_StatPoint_C" ||
                 pickup_class == "BP_Collectible_StatPoint_THPS2_C" ||
                 pickup_class == "BP_Collectible_thps_C")) {
    const bool symbol = pickup_class == "BP_Collectible_thps_C";
    remember_stat(object, symbol);
    bool collect = label == "OnCollect";
    const auto locals = script ? unreal::read<Address>(reinterpret_cast<Address>(parameters) + 0x28)
                               : reinterpret_cast<Address>(parameters);
    if (label == "ExecuteUbergraph_BP_Collectible_StatPoint")
      collect = locals && unreal::read<std::int32_t>(locals) == 1741;
    if (symbol && label == "ExecuteUbergraph_BP_Collectible_Unique_Base")
      collect = locals && unreal::read<std::int32_t>(locals) == 133;
    if (collect && (!symbol || symbol_checks) && stat_collect && classic_active() &&
        contract(function, names->path(function))) {
      const auto id = stat_location(object, symbol);
      if (collecting_pickup == id && id) {
        invoke();
        return;
      }
      const auto character = unreal::read<Address>(locals + (label == "OnCollect" ? 0
                                                             : symbol             ? 0x48
                                                                                  : 0x110));
      const auto controller = unreal::read<Address>(character + 0x250);
      const auto player = unreal::read<Address>(controller + 0x290);
      if (id && unreal::live(character) &&
          names->path(character).rfind(current_world + ".PersistentLevel.", 0) == 0 && player &&
          names->is_a(player, "LocalPlayer")) {
        if (!symbol && !stat_checks) {
          if (thps12_ap_tracks_progress(id) && thps12_ap_needs_goal_check(id) && !submit_check(id))
            return;
          CollectingPickup scope(id);
          invoke();
          stat_notice(id);
          return;
        }
        if (thps12_ap_available(id) && !gameplay_completed(id) && submit_check(id)) {
          if (symbol) {
            CollectingPickup scope(id);
            invoke();
          } else {
            stat_sound(object);
            if (!unreal::read<std::int32_t>(object + 0x250))
              stat_collect(object_ptr, reinterpret_cast<void *>(character));
          }
          if (unreal::live(object))
            hide_stat(object);
          diagnostic(symbol ? "vv_symbol_check" : "stat_point_check", std::to_string(id));
        } else if (gameplay_completed(id))
          hide_stat(object);
        return;
      }
    }
  }
  if (manager_scope(object) && contract(function, names->path(function))) {
    bool intro = label == "PlayLevelIntro" || label == "ShowGoalSequences" ||
                 label == "NextGoalSequence" || label == "GoalSequenceContinue";
    if (label == "ExecuteUbergraph_BP_Goal_Level_Manager") {
      const auto locals = script
                              ? unreal::read<Address>(reinterpret_cast<Address>(parameters) + 0x28)
                              : reinterpret_cast<Address>(parameters);
      const auto entry = unreal::read<std::int32_t>(locals);
      // blueprint entry points for NextGoalSequence, its continuation and ShowGoalSequences
      intro = locals && (entry == 4516 || entry == 5392 || entry == 5955);
    }
    if (intro) {
      struct Preview {
        Preview() { ++preview_depth; }

        ~Preview() { --preview_depth; }
      } scope;

      invoke();
      return;
    }
  }
  if (active && visibility_function && get_visibility_function &&
      names->object_name(unreal::read<Address>(object + 0x10)) == "Widget_MapGoal_C" &&
      names->path(function).rfind("/Game/UI/Widgets/Widget_MapGoal.Widget_MapGoal_C.", 0) == 0) {
    invoke();
    remember_row(object);
    return;
  }
  const bool relevant = label == "GoalInit" || label == "GoalInitChildren" ||
                        label == "GoalUpdatedBase" || label == "GoalCompletedBase" ||
                        label == "IsGoalScoreComplete" || label == "InitActiveGoals";
  if (!active || !relevant) {
    invoke();
    return;
  }
  const auto path = names->path(function);
  if (!contract(function, path)) {
    invoke();
    return;
  }
  const auto id = component_location(object);
  if (!id) {
    invoke();
    if (label == "InitActiveGoals" &&
        names->object_name(unreal::read<Address>(object + 0x10)) == "BP_Goal_Level_Manager_C") {
      for (auto child : names->children(objects, object))
        if (const auto child_id = component_location(child))
          remember(child, child_id);
    }
    return;
  }
  auto &goal = remember(object, id);
  if (label == "GoalInit")
    init_function = function;
  const bool available = thps12_ap_available(id) && !gameplay_completed(id);
  if (label == "GoalCompletedBase") {
    if (completing == id) {
      invoke();
      return;
    }
    if (available && !thps12_ap_has_location(id)) {
      if (!thps12_ap_tracks_progress(id) || !thps12_ap_needs_goal_check(id) || submit_check(id))
        invoke();
      return;
    }
    if (!available || !submit_check(id)) {
      diagnostic("mission_completion_denied", std::to_string(id));
      return;
    }
    Completion scope(id);
    invoke();
    return;
  }
  if (!available) {
    if (label == "IsGoalScoreComplete") {
      if (script) {
        if (!unreal::clear_bool_output(reinterpret_cast<Address>(parameters), function, 4))
          diagnostic("mission_output_error", "Could not validate score query's Success output");
      } else {
        // reflected buffers have the verified one-byte native bool at offset 4
        struct Frame {
          std::array<std::uint8_t, 128> bytes{};
        } frame;

        const auto set = [&](std::size_t offset, Address value) {
          std::memcpy(frame.bytes.data() + offset, &value, sizeof value);
        };
        set(0x10, function);
        set(0x28, reinterpret_cast<Address>(parameters));
        if (!unreal::clear_bool_output(reinterpret_cast<Address>(frame.bytes.data()), function, 4))
          diagnostic("mission_output_error", "Could not validate reflected score output");
      }
    }
    suspend(goal);
    return;
  }
  if (label == "GoalInit")
    goal.initialized = true;
  invoke();
}

void complete(void *system, void *goal, void *context, Event original) {
  const auto id = location(reinterpret_cast<Address>(goal));
  if (!id || !system_scope(reinterpret_cast<Address>(system))) {
    original(system, goal, context);
    return;
  }
  if (thps12_ap_available(id) && !thps12_ap_has_location(id)) {
    if (!thps12_ap_tracks_progress(id) || !thps12_ap_needs_goal_check(id) || submit_check(id))
      original(system, goal, context);
    return;
  }
  if (completing == id) {
    if (!native_forwarded) {
      native_forwarded = true;
      original(system, goal, context);
    }
    return;
  }
  if (thps12_ap_available(id) && !gameplay_completed(id) && submit_check(id)) {
    Completion scope(id);
    native_forwarded = true;
    original(system, goal, context);
  } else
    diagnostic("mission_completion_denied", std::to_string(id));
}

void complete_internal(void *system, void *goal, void *context, std::uint8_t silent,
                       const void *tag, InternalComplete original, void (*release)(void *)) {
  const auto id = location(reinterpret_cast<Address>(goal));
  if (!id || !system_scope(reinterpret_cast<Address>(system))) {
    original(system, goal, context, silent, tag);
    return;
  }
  const auto discard = [&] {
    if (const auto string = unreal::read<Address>(reinterpret_cast<Address>(context) + 0x18))
      release(reinterpret_cast<void *>(string));
  };
  if (silent) {
    RestoreScope restore;
    if (gameplay_completed(id) || (thps12_ap_available(id) && !thps12_ap_has_location(id)))
      original(system, goal, context, silent, tag);
    else
      discard();
    return;
  }
  for (const auto &binding : profile["missions"])
    if (binding["location"].asInt64() == id &&
        (binding["mission"] == "bronze_medal" || binding["mission"] == "silver_medal" ||
         binding["mission"] == "gold_medal")) {
      for (const auto &park : profile["parks"])
        if (park["key"] == binding["level"] && park["world"].asString() == current_world &&
            classic_active()) {
          remember_system(system);
          if (restoring_progress || !thps12_ap_record_medal(id)) {
            discard();
            diagnostic("medal_record_deferred", std::to_string(id));
            return;
          }
          diagnostic("medal_earned", std::to_string(id));
        }
      break;
    }
  if (completing == id) {
    if (!internal_forwarded) {
      internal_forwarded = true;
      original(system, goal, context, silent, tag);
    } else
      discard();
    return;
  }
  if (thps12_ap_available(id) && !thps12_ap_has_location(id)) {
    if (!thps12_ap_tracks_progress(id) || !thps12_ap_needs_goal_check(id) || submit_check(id))
      original(system, goal, context, silent, tag);
    else
      discard();
    return;
  }
  if (thps12_ap_available(id) && !gameplay_completed(id) && submit_check(id)) {
    Completion scope(id);
    internal_forwarded = true;
    original(system, goal, context, silent, tag);
  } else {
    discard();
    diagnostic("mission_internal_denied", std::to_string(id));
  }
}

bool write_counts(int *earned, int *total, int checked, int count) noexcept {
  if (!earned || !total)
    return false;
  __try {
    *earned = checked;
    *total = count;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void stat_counts(void *map, void *skater, int *earned, int *total, StatCounts original) {
  if (!active || !stat_checks || !thps12_ap_ready()) {
    original(map, skater, earned, total);
    return;
  }
  const auto asset = names->path(reinterpret_cast<Address>(map));
  for (const auto &park : profile["parks"])
    if (park["asset"].asString() == asset) {
      int checked = 0, count = 0;
      for (const auto &point : profile["stat_points"])
        if (point["level"] == park["key"] && thps12_ap_has_location(point["id"].asInt64())) {
          ++count;
          if (gameplay_completed(point["id"].asInt64()))
            ++checked;
        }
      if (!write_counts(earned, total, checked, count))
        original(map, skater, earned, total);
      return;
    }
  original(map, skater, earned, total);
}

void gap_recorded(void *system_ptr, void *gap_ptr, void *player_state_ptr) {
  const auto system = reinterpret_cast<Address>(system_ptr),
             gap = reinterpret_cast<Address>(gap_ptr);
  const auto player_state = reinterpret_cast<Address>(player_state_ptr);
  if (restoring_progress || !active || !thps12_ap_ready() ||
      !unreal::live(system) ||
      !unreal::live(gap) ||
      !unreal::live(player_state) ||
      names->object_name(unreal::read<Address>(system + 0x10)) != "GapSystem" ||
      names->object_name(unreal::read<Address>(gap + 0x10)) != "GapData" ||
      unreal::read<std::uint8_t>(gap + 0x4c) ||
      names->path(player_state).rfind(current_world + ".PersistentLevel.", 0) != 0)
    return;
  // a running classic-tour manager scopes gaps as well as missions
  // Free skate and other modes pass through.
  if (!classic_active())
    return;
  const auto asset_path = names->path(gap);
  for (const auto &binding : profile["gaps"]) {
    if (binding["world"].asString() != current_world || binding["asset"].asString() != asset_path)
      continue;
    const auto id = binding["location"].asInt64();
    if (thps12_ap_available(id) && !gameplay_completed(id) &&
        (thps12_ap_has_location(id) || thps12_ap_needs_goal_check(id)))
      diagnostic(submit_check(id) ? "gap_check" : "gap_check_deferred", std::to_string(id));
    return;
  }
}

bool completed(void *system, void *goal, Query original) {
  remember_system(system);
  const auto id = location(reinterpret_cast<Address>(goal));
  if (!id || !system_scope(reinterpret_cast<Address>(system)))
    return original(system, goal);
  // the level intro loop skips completed goals
  // inside that loop skip ap-locked goals too
  if (preview_depth && (!thps12_ap_has_location(id) || !thps12_ap_available(id)))
    return true;
  if (thps12_ap_available(id) && !thps12_ap_has_location(id))
    return original(system, goal);
  return completing != id && gameplay_completed(id);
}

bool latest_completed(void *system, void *goal, void *context, LatestQuery original) {
  const auto id = location(reinterpret_cast<Address>(goal));
  if (preview_depth && id && system_scope(reinterpret_cast<Address>(system)) &&
      (!thps12_ap_has_location(id) || !thps12_ap_available(id)))
    return false;
  return original(system, goal, context);
}
} // namespace thps12::missions
