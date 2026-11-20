#include "thps12/filler.hpp"
#include "thps12/api.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace thps12::filler {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
SubState sub_state = nullptr;
bool session = false, verified = false;
std::map<std::string, Address> functions;
std::chrono::steady_clock::time_point previous{};

bool lookup() {
  if (verified)
    return true;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous < std::chrono::seconds(2))
    return false;
  previous = now;
  std::vector<std::string> paths;
  for (const auto &path : profile["filler_properties"].getMemberNames())
    paths.push_back(path);
  for (const auto &key : profile["filler_functions"].getMemberNames()) {
    const auto path = profile["filler_functions"][key].asString();
    paths.push_back(path);
    for (const auto &parm : profile["reflected_contracts"][path]["parameters"].getMemberNames())
      paths.push_back(path + "." + parm);
  }
  const auto found = names->find_many(objects, paths);
  const auto at = [&](const std::string &key) {
    const auto it = found.find(key);
    return it == found.end() ? Address(0) : it->second;
  };
  for (const auto &path : paths)
    if (!at(path))
      return false;
  for (const auto &path : profile["filler_properties"].getMemberNames()) {
    const auto property = at(path);
    const auto &expected = profile["filler_properties"][path];
    if (names->object_name(unreal::read<Address>(property + 16)) != expected["class"].asString() ||
        unreal::read<std::uint32_t>(property + 0x44) != expected["offset"].asUInt() ||
        unreal::read<std::uint32_t>(property + 0x34) != expected["size"].asUInt())
      return false;
  }
  for (const auto &key : profile["filler_functions"].getMemberNames()) {
    const auto path = profile["filler_functions"][key].asString();
    const auto fn = at(path);
    const auto &contract = profile["reflected_contracts"][path];
    if (!contract.isObject() ||
        unreal::read<std::uint16_t>(fn + 0x9e) != contract["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(fn + 0xa0) != contract["return_offset"].asUInt())
      return false;
    for (const auto &parm : contract["parameters"].getMemberNames())
      if (unreal::read<std::uint32_t>(at(path + "." + parm) + 0x44) !=
          contract["parameters"][parm].asUInt())
        return false;
    functions[key] = fn;
  }
  verified = true;
  return true;
}

void call(Address object, const char *key, void *parameters) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(functions.at(key)), parameters);
}
} // namespace

void initialize(const unreal::Names *lookup, Address array, const Json::Value &build, Event invoke,
                Diagnostic trace, SubState get_state) {
  names = lookup;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = trace;
  sub_state = get_state;
}

void tick(bool isolated, bool classic, Address world) {
  session = isolated;
  if (!isolated || !thps12_ap_ready() || !names || !lookup() || !classic ||
      !thps12_ap_count(30120061))
    return;

  struct Paused {
    Address context;
    std::uint8_t result;
  } paused{world, 0};

  call(world, "paused", &paused);
  if (paused.result)
    return;

  struct Pawn {
    Address context;
    int index, padding;
    Address result;
  } pawn{world, 0, 0, 0};

  call(world, "pawn", &pawn);
  if (!names->is_a(pawn.result, "Pawn"))
    return;
  Address movement = 0;
  call(pawn.result, "movement", &movement);
  if (!names->is_a(movement, "SkateboardCharacterMovementComponent"))
    return;
  const auto score = unreal::read<Address>(movement + 0xc48);
  if (!names->is_a(score, "Score"))
    return;
  std::uint8_t combo = 0;
  call(score, "combo", &combo);
  int pot = 0;
  call(score, "pot", &pot);
  if (!combo || pot <= 0)
    return;
  const auto room = (std::numeric_limits<int>::max() - pot) / 100;
  if (const int count = thps12_ap_take_score_bonus(std::min(65536, room))) {
    int bonus = count * 100;
    call(score, "award", &bonus);
    if (diagnostic)
      diagnostic("score_bonus_applied", std::to_string(bonus));
  }
}

void restart_timer(void *mode_ptr, void (*original)(void *)) {
  const auto mode = reinterpret_cast<Address>(mode_ptr);
  if (!session || !thps12_ap_ready() || !names || !sub_state || !lookup() ||
      !names->is_a(mode, "AlcatrazSubGameMode")) {
    original(mode_ptr);
    return;
  }
  const auto type = unreal::read<std::uint8_t>(mode + 0x218);
  const auto path = names->path(mode);
  const bool career =
      (type == 2 || type == 3) &&
      std::any_of(profile["parks"].begin(), profile["parks"].end(), [&](const auto &park) {
        return path.rfind(park["world"].asString() + ".PersistentLevel.", 0) == 0;
      });
  const auto seconds = thps12_ap_count(30120062);
  if (!career || seconds <= 0 || seconds > 65536) {
    original(mode_ptr);
    return;
  }
  const auto state = reinterpret_cast<Address>(sub_state(mode_ptr));
  const bool has_state = names->is_a(state, "SubGameStateBase");
  const auto owner = has_state ? state : mode;
  const auto offset = has_state ? 0x218U : 0x230U;
  const auto field = has_state ? L"MatchTimeLimitSeconds" : L"DefaultMatchTimeSeconds";
  const float base = unreal::read<float>(owner + offset);
  if (!std::isfinite(base) || base <= 0 || base > 86400 ||
      !unreal::set_float_property(owner, field, base + seconds, offset)) {
    original(mode_ptr);
    return;
  }

  struct Restore {
    Address owner;
    const wchar_t *field;
    float base;
    unsigned offset;

    ~Restore() { unreal::set_float_property(owner, field, base, offset); }
  } restore{owner, field, base, offset};

  original(mode_ptr);
  if (diagnostic)
    diagnostic("time_bonus_applied", std::to_string(seconds) + " seconds for this run");
}
} // namespace thps12::filler
