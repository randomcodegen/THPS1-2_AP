#include "thps12/stats.hpp"
#include "thps12/api.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>

namespace thps12::stats {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0, global_data = 0;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
std::chrono::steady_clock::time_point previous{};
std::array<Address, 8> functions{};
constexpr const char *paths[] = {"/Script/Engine.GameplayStatics.GetPlayerController",
                                 "/Script/Base.AlcatrazPlayerController.GetCurrentSkaterInfo",
                                 "/Script/Base.SkaterInfo.GetSkaterGameplayTag",
                                 "/Script/Base.GameVariableSystem.GetLocalPlayerGameVariables",
                                 "/Script/Base.GameVariableSystem.SetGameVariableAsInt",
                                 "/Script/Base.GameVariableSystem.GetGameVariableAsInt",
                                 "/Script/Base.SkaterInfo.GetSkaterStatValue",
                                 "/Script/Base.SkaterInfo.GetDefaultSkaterStatValue"};

bool resolve() {
  global_data = names->find(objects, "/Game/Shared/GameVariables.GameVariables");
  if (!global_data)
    return false;
  for (std::size_t i = 0; i < functions.size(); ++i) {
    functions[i] = names->find(objects, paths[i]);
    const auto &contract = profile["reflected_contracts"][paths[i]];
    if (!functions[i] || !contract.isObject() ||
        unreal::read<std::uint16_t>(functions[i] + 0x9e) != contract["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(functions[i] + 0xa0) != contract["return_offset"].asUInt())
      return false;
    for (const auto &parm : contract["parameters"].getMemberNames()) {
      const auto property = names->find(objects, std::string(paths[i]) + "." + parm);
      if (!property ||
          unreal::read<std::uint32_t>(property + 0x44) != contract["parameters"][parm].asUInt())
        return false;
    }
  }
  const auto property =
      names->find(objects, "/Script/Base.GameVariableGlobalData.EarnedStatPointsGameVariableTag");
  return property && unreal::read<std::uint32_t>(property + 0x44) == 0x30 &&
         unreal::read<std::int32_t>(property + 0x34) == 8;
}
} // namespace

void initialize(const unreal::Names *lookup, Address array, const Json::Value &build, Event invoke,
                Diagnostic trace) {
  names = lookup;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = trace;
}

void tick(bool isolated, Address world) {
  if (!isolated || !thps12_ap_ready() || !world)
    return;
  if (!(thps12_ap_pickup_checks() & THPS12_STAT_POINT_CHECKS))
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous < std::chrono::seconds(1))
    return;
  previous = now;
  if (!functions.back() && !resolve()) {
    functions.fill(0);
    return;
  }

  struct Controller {
    Address context;
    int index, padding;
    Address result;
  } controller{world, 0, 0, 0};

  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[0]), &controller);
  const auto player = unreal::read<Address>(controller.result + 0x290);
  if (!controller.result || !player || !names->is_a(player, "LocalPlayer"))
    return;
  Address skater = 0;
  event(reinterpret_cast<void *>(controller.result), reinterpret_cast<void *>(functions[1]),
        &skater);
  if (!skater)
    return;
  std::uint64_t tag = 0;
  event(reinterpret_cast<void *>(skater), reinterpret_cast<void *>(functions[2]), &tag);
  if (!tag)
    return;

  struct Variables {
    Address player, result;
  } variables{player, 0};

  event(reinterpret_cast<void *>(controller.result), reinterpret_cast<void *>(functions[3]),
        &variables);
  if (!variables.result)
    return;
  const auto variable = unreal::read<std::uint64_t>(global_data + 0x30);
  if (!variable)
    return;
  int allocated = 0;
  for (std::uint8_t stat = 0; stat < 10; ++stat) {
    struct Stat {
      std::uint8_t stat, value;
    } current{stat, 0}, initial{stat, 0};

    event(reinterpret_cast<void *>(skater), reinterpret_cast<void *>(functions[6]), &current);
    event(reinterpret_cast<void *>(skater), reinterpret_cast<void *>(functions[7]), &initial);
    if (initial.value < 1 || initial.value > 10 || current.value < initial.value ||
        current.value > 10)
      return;
    allocated += current.value - initial.value;
  }
  // EarnedStatPoints is the remaining balance
  const int count = std::max(0, thps12_ap_count(30120060) - allocated);

  struct Value {
    std::uint64_t variable, skater;
    Address map;
    int result, padding;
  } value{variable, tag, 0, 0, 0};

  event(reinterpret_cast<void *>(variables.result), reinterpret_cast<void *>(functions[5]), &value);
  if (value.result == count)
    return;
  std::array<unsigned char, 32> params{};
  std::memcpy(params.data(), &count, 4);
  std::memcpy(params.data() + 4, &variable, 8);
  std::memcpy(params.data() + 12, &tag, 8);
  event(reinterpret_cast<void *>(variables.result), reinterpret_cast<void *>(functions[4]),
        params.data());
  static int last = -1;
  if (last != count && diagnostic) {
    diagnostic("stat_items_applied", std::to_string(count));
    last = count;
  }
}
} // namespace thps12::stats
