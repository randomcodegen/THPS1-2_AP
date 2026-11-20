#include "thps12/tricks.hpp"
#include "thps12/api.h"
#include <array>
#include <chrono>
#include <cmath>
#include <windows.h>

namespace thps12::tricks {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0, pawn = 0, pawn_fn = 0;
std::int32_t pawn_index = -1;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
bool armed = false, active = false;
using Properties = Address (*)(void *, std::uint8_t);
using Special = bool (*)(void *, std::uint8_t);
using Slot = std::uint8_t (*)(void *, std::uint8_t);
using Variant = bool (*)(void *);
using Acknowledge = void (*)(void *, std::uint8_t, std::uint8_t);
using Clear = void (*)(void *);

struct Vector {
  float x, y, z;
};

using Direction = Vector *(*)(void *, Vector *, float);
using Axis = Vector *(*)(void *, Vector *, int);
Properties properties = nullptr;
Special special = nullptr;
Slot slot_trick = nullptr;
Variant revert_variant = nullptr;
Acknowledge acknowledge = nullptr;
Clear clear_queue = nullptr;
Direction direction = nullptr;
Axis axis = nullptr;

using unreal::valid;

bool scope(void *component) {
  const auto object = reinterpret_cast<Address>(component);
  return active && valid(pawn, pawn_index) &&
         unreal::live(object) &&
         unreal::read<Address>(object + 0x20) == pawn &&
         names->object_name(unreal::read<Address>(object + 0x10)) == "TrickComponent";
}

std::uint8_t resolved(void *component, std::uint8_t trick) {
  if (trick == 0xd3 && revert_variant(reinterpret_cast<void *>(
                           unreal::read<Address>(reinterpret_cast<Address>(component) + 0x1a0))))
    return 0xd4;
  return trick;
}

bool permits(void *component, std::uint8_t trick) {
  if (!trick)
    return true;
  trick = resolved(component, trick);
  if ((trick == 0xf7 || trick == 0xf8) && !thps12_ap_allows_wallride())
    return false;
  const auto data = properties(component, trick);
  std::uint8_t category = 12;
  if (!data || !unreal::copy(data + 1, &category, 1))
    return false;
  return thps12_ap_allows_trick(category, special(component, trick)) != 0;
}

void denied(const char *stage, std::uint8_t trick) {
  static const char *previous_stage = nullptr;
  static std::uint8_t previous_trick = 0;
  static std::chrono::steady_clock::time_point previous{};
  const auto now = std::chrono::steady_clock::now();
  if (previous_stage == stage && previous_trick == trick &&
      now - previous < std::chrono::milliseconds(500))
    return;
  previous = now;
  previous_stage = stage;
  previous_trick = trick;
  if (diagnostic)
    diagnostic("trick_denied", std::string(stage) + " | trick: " + std::to_string(trick));
}

void cancel_pending(Address component, std::size_t offset) {
  // verified pending/quick-turn flags: discard denied input
  __try {
    *reinterpret_cast<std::uint8_t *>(component + offset) = 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

bool finite(const Vector &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

void initialize(const unreal::Names *lookup, Address array, Address base, const Json::Value &build,
                Event invoke, Diagnostic report) {
  names = lookup;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = report;
  const auto address = [&](const char *name) {
    return base + std::stoull(profile["functions"][name]["rva"].asString(), nullptr, 16);
  };
  properties = reinterpret_cast<Properties>(address("TrickComponent_GetTrickProperties"));
  special = reinterpret_cast<Special>(address("TrickComponent_IsTrickSpecial"));
  slot_trick = reinterpret_cast<Slot>(address("TrickComponent_ResolveSlot"));
  revert_variant = reinterpret_cast<Variant>(address("Movement_RevertVariant"));
  acknowledge = reinterpret_cast<Acknowledge>(address("Input_AcknowledgeTrick"));
  clear_queue = reinterpret_cast<Clear>(address("TrickQueue_Clear"));
  direction = reinterpret_cast<Direction>(address("Rail_GetDirection"));
  axis = reinterpret_cast<Axis>(address("Matrix_GetAxis"));
}

void tick(bool isolated, bool classic, Address world) {
  if (isolated && thps12_ap_ready() &&
      names->path(world) == "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd")
    armed = true;
  active = isolated && armed && classic;
  if (!active) {
    pawn = 0;
    pawn_index = -1;
    return;
  }
  if (!pawn_fn) {
    constexpr auto path = "/Script/Engine.GameplayStatics.GetPlayerPawn";
    const auto fn = names->find(objects, path);
    const auto &contract = profile["reflected_contracts"][path];
    bool matched = fn && contract.isObject() &&
                   unreal::read<std::uint16_t>(fn + 0x9e) == contract["parms_size"].asUInt() &&
                   unreal::read<std::uint16_t>(fn + 0xa0) == contract["return_offset"].asUInt();
    for (const auto &name : contract["parameters"].getMemberNames()) {
      const auto property = names->find(objects, std::string(path) + "." + name);
      matched &= property && unreal::read<std::uint32_t>(property + 0x44) ==
                                 contract["parameters"][name].asUInt();
    }
    if (matched)
      pawn_fn = fn;
  }
  pawn = 0;
  pawn_index = -1;
  if (!pawn_fn)
    return;

  struct Parameters {
    Address context;
    int player, padding;
    Address result;
  } parameters{world, 0, 0, 0};

  static_assert(sizeof(Parameters) == 24);
  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(pawn_fn), &parameters);
  const auto index = unreal::object_index(parameters.result);
  if (valid(parameters.result, index)) {
    pawn = parameters.result;
    pawn_index = index;
    static bool announced = false;
    if (!announced && diagnostic) {
      diagnostic("trick_gates_active", "Local career skater trick guards armed");
      announced = true;
    }
  }
}

bool start(void *component, std::uint8_t trick, bool upgrade, std::uint8_t extra, std::uint8_t slot,
           Start original) {
  if (scope(component) && !permits(component, trick)) {
    denied("start", trick);
    return false;
  }
  original(component, trick, upgrade, extra, slot);
  return true;
}

void queue(void *component, const void *definition, std::uint8_t mode, std::uint8_t upgrade,
           Queue original) {
  if (scope(component)) {
    std::array<std::uint8_t, 16> input{};
    if (!unreal::copy(reinterpret_cast<Address>(definition), input.data(), input.size())) {
      denied("invalid input", 0);
      return;
    }
    auto trick = input[0];
    if (input[12] < 0x68) {
      const auto mapped = slot_trick(component, input[12]);
      if (mapped)
        trick = mapped;
    }
    if (!permits(component, trick)) {
      acknowledge(reinterpret_cast<void *>(
                      unreal::read<Address>(reinterpret_cast<Address>(component) + 0x198)),
                  input[0], mode);
      denied("admission", trick);
      return;
    }
  }
  original(component, definition, mode, upgrade);
}

void force(void *component, std::uint8_t trick, Force original) {
  if (scope(component) && !permits(component, trick)) {
    denied("force", trick);
    return;
  }
  original(component, trick);
}

void balance(void *component, Balance original) {
  const auto object = reinterpret_cast<Address>(component);
  const auto trick = unreal::read<std::uint8_t>(object + 0x20c);
  if (scope(component) && unreal::read<std::uint8_t>(object + 0x208) &&
      !permits(component, trick)) {
    cancel_pending(object, 0x208);
    denied("balance", trick);
    return;
  }
  original(component);
}

std::uint8_t next(void *component, Next original) {
  const auto object = reinterpret_cast<Address>(component);
  const auto head = unreal::read<Address>(object + 0x180);
  const auto trick = unreal::read<std::uint8_t>(head);
  if (scope(component) && head && !permits(component, trick)) {
    clear_queue(reinterpret_cast<void *>(object + 0x178));
    denied("queued input", trick);
    return 0;
  }
  return original(component);
}

std::uint8_t ollie(void *component, Next original) {
  const auto object = reinterpret_cast<Address>(component);
  const auto trick = unreal::read<std::uint8_t>(object + 0x220);
  if (scope(component) && unreal::read<std::uint8_t>(object + 0x21c) &&
      !permits(component, trick)) {
    cancel_pending(object, 0x21c);
    denied("ollie input", trick);
    return 0xbf;
  }
  return original(component);
}

void rail(void *movement, void *rail_object, std::uint32_t node, float *point, float fraction,
          bool can_lip, Rail original) {
  const auto object = reinterpret_cast<Address>(movement);
  const auto component = reinterpret_cast<void *>(unreal::read<Address>(object + 0xc30));
  if (scope(component) &&
      unreal::read<Address>(reinterpret_cast<Address>(component) + 0x1a0) == object) {
    const bool grind = thps12_ap_allows_trick(3, 0) != 0, lip = thps12_ap_allows_trick(5, 0) != 0;
    if (!grind && !lip) {
      denied("rail/lip entry", 0);
      return;
    }
    if (!grind || !lip) {
      Vector rail_direction{}, skater_axis{};
      direction(rail_object, &rail_direction, fraction);
      axis(reinterpret_cast<void *>(object + 0x1550), &skater_axis, 2);
      const auto dot = rail_direction.x * skater_axis.x + rail_direction.y * skater_axis.y +
                       rail_direction.z * skater_axis.z;
      const bool wants_lip = can_lip && std::abs(dot) > 0.8660254f;
      if (!finite(rail_direction) || !finite(skater_axis) || (wants_lip ? !lip : !grind)) {
        denied(wants_lip ? "lip entry" : "grind entry", 0);
        return;
      }
    }
  }
  original(movement, rail_object, node, point, fraction, can_lip);
}

void stance(void *movement, float duration, Stance original) {
  const auto object = reinterpret_cast<Address>(movement);
  const auto component = reinterpret_cast<void *>(unreal::read<Address>(object + 0xc30));
  if (scope(component) &&
      unreal::read<Address>(reinterpret_cast<Address>(component) + 0x1a0) == object &&
      unreal::read<std::uint8_t>(object + 0xe6e) == 0 && !thps12_ap_allows_trick(10, 0)) {
    // the quick-turn branch sets this flag before the shared switch start
    cancel_pending(object, 0xe60);
    denied("ground stance switch", 0xd3);
    return;
  }
  original(movement, duration);
}

bool wallride(void *movement, void *hit, float delta, Wallride original) {
  const auto object = reinterpret_cast<Address>(movement);
  const auto component = reinterpret_cast<void *>(unreal::read<Address>(object + 0xc30));
  if (scope(component) &&
      unreal::read<Address>(reinterpret_cast<Address>(component) + 0x1a0) == object &&
      !thps12_ap_allows_wallride()) {
    denied("wallride entry", 0xf7);
    return false;
  }
  return original(movement, hit, delta);
}
} // namespace thps12::tricks
