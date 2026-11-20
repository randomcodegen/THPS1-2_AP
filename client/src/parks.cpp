#include "thps12/parks.hpp"
#include "thps12/api.h"
#include <chrono>
#include <cstring>

namespace thps12::parks {
namespace {
const unreal::Names *names = nullptr;
Json::Value profile;
void (*free_string)(void *) = nullptr;
Diagnostic diagnostic = nullptr;
bool active = false, verified = false;
bool skater_ready = true;
Address object_array = 0;
std::chrono::steady_clock::time_point contract_checked_at{};
std::string current_world;

void verify_contract() {
  contract_checked_at = std::chrono::steady_clock::now();
  verified = free_string != nullptr && profile["park_properties"].size() == 3;
  for (const auto &path : profile["park_properties"].getMemberNames()) {
    const auto property = names->find(object_array, path);
    const auto &expected = profile["park_properties"][path];
    verified &= property &&
                unreal::read<std::uint32_t>(property + 0x44) == expected["offset"].asUInt() &&
                unreal::read<std::int32_t>(property + 0x34) == expected["size"].asInt();
  }
}

using unreal::live;

std::int64_t access(void *system, void *map) {
  const auto object = reinterpret_cast<Address>(system);
  const auto tour = unreal::read<std::uint8_t>(object + 0x1e0);
  if (!active || !live(object) || !names->is_a(object, "GoalSystem") || (tour != 1 && tour != 2))
    return -1;
  const auto path = names->path(reinterpret_cast<Address>(map));
  for (const auto &park : profile["parks"])
    if (path == park["asset"].asString())
      return park["access"].asInt64();
  return 0;
}

bool owns(const std::string &map) {
  for (const auto &park : profile["parks"])
    if (map == park["world"].asString() || map == park["package"].asString() ||
        map == park["lookup"].asString() ||
        map == park["world"].asString().substr(park["world"].asString().find_last_of('.') + 1))
      return thps12_ap_owns(park["access"].asInt64()) != 0;
  return false;
}

std::string soft_name(Address map) {
  // FSoftObjectPtr's asset path FName follows its weak pointer and tag at +16
  if (unreal::read<std::uint32_t>(map + 20))
    return {};
  return names->name(unreal::read<std::uint32_t>(map + 16));
}

bool career(void *controller, void *options) {
  const auto object = reinterpret_cast<Address>(controller);
  const auto player = unreal::read<Address>(object + 0x290);
  const auto mode = unreal::read<std::uint8_t>(reinterpret_cast<Address>(options));
  return active && (mode == 2 || mode == 3) && live(object) && live(player) &&
         names->is_a(player, "LocalPlayer") &&
         names->path(object).rfind(current_world + ".PersistentLevel.", 0) == 0;
}

void deny(void *options, const std::string &map) {
  // all six native starts own the by-value options FString even when they cannot launch
  if (const auto text = unreal::read<Address>(reinterpret_cast<Address>(options) + 0x18))
    free_string(reinterpret_cast<void *>(text));
  if (diagnostic)
    diagnostic("park_entry_denied", map.empty() ? "Unknown career park" : map);
}
} // namespace

void initialize(const unreal::Names *lookup, Address objects, const Json::Value &build,
                void (*release)(void *), Diagnostic report) {
  names = lookup;
  object_array = objects;
  profile = build;
  free_string = release;
  diagnostic = report;
  verify_contract();
  if (!verified && diagnostic)
    diagnostic("park_contract_pending", "Waiting for verified park field layouts");
}

void tick(bool isolated, const std::string &world, bool selected_ready) {
  skater_ready = selected_ready;
  current_world = world;
  if (isolated && !verified &&
      std::chrono::steady_clock::now() - contract_checked_at >= std::chrono::seconds(2))
    verify_contract();
  if (isolated && verified && thps12_ap_ready() &&
      world == "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd")
    active = true;
  if (!isolated)
    active = false;
}

bool unlocked(void *system, void *map, Query original) {
  const auto item = access(system, map);
  return item < 0 ? original(system, map) : thps12_ap_owns(item) != 0;
}

int remaining(void *system, void *map, Count original) {
  const auto item = access(system, map);
  // vanilla career rows get their lock from these counts instead of IsLevelUnlocked
  return item < 0 ? original(system, map) : thps12_ap_owns(item) ? 0 : 1;
}

void *unlock_dialogs(void *maps, void *result, void *context, Dialogs original) {
  if (!active || !result || !live(reinterpret_cast<Address>(maps)) ||
      !names->is_a(reinterpret_cast<Address>(maps), "AlcatrazMaps"))
    return original(maps, result, context);
  // this native query constructs a fresh TArray<FName> return value
  std::memset(result, 0, 16);
  if (diagnostic)
    diagnostic("park_unlock_popup_suppressed", "Native park-unlock dialog candidates hidden");
  return result;
}

void start_soft(void *controller, void *options, const void *map, bool listen, bool reload,
                SoftStart original) {
  const auto path = soft_name(reinterpret_cast<Address>(map));
  if (career(controller, options) && (!skater_ready || !owns(path))) {
    deny(options, path);
    return;
  }
  original(controller, options, map, listen, reload);
}

void start_name(void *controller, void *options, std::uint64_t map, bool listen,
                NameStart original) {
  const auto path = map >> 32 ? std::string{} : names->name(static_cast<std::uint32_t>(map));
  if (career(controller, options) && (!skater_ready || !owns(path))) {
    deny(options, path);
    return;
  }
  original(controller, options, map, listen);
}

void start_park(void *controller, void *options, void *map, bool listen, ParkStart original) {
  if (career(controller, options)) {
    deny(options, "Create-a-Park is outside the AP career");
    return;
  }
  original(controller, options, map, listen);
}
} // namespace thps12::parks
