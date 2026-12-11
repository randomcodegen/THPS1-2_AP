#include "commerce_internal.hpp"
#include "thps12/api.h"
#include "thps12/missions.hpp"
#include <algorithm>

namespace thps12::commerce {
bool detail::shop_lock_query = false;

using namespace detail;

namespace {
bool purchasing = false;
bool commerce_query = false;
Address query_reward = 0, suppressed_reward = 0;
const std::set<std::int64_t> *cash_scope = nullptr;

bool blocked(Address reward) {
  return session && names && blocked_names.count(folded(names->object_name(reward))) != 0 &&
         blocked_assets.count(folded(names->path(reward))) != 0;
}

const Binding *shop(Address reward) {
  const auto it = shops.find(reward);
  if (it != shops.end() && valid(it->second, "RewardData"))
    return selected_shop.count(it->second.id) ? &it->second : nullptr;
  if (selected_shop.empty() || unreal::read<int>(reward + 0x124) <= 0)
    return nullptr;
  const auto asset = shop_assets.find(folded(names->path(reward)));
  if (asset == shop_assets.end() || !selected_shop.count(asset->second) ||
      !names->is_a(reward, "RewardData"))
    return nullptr;
  const auto id = asset->second;
  const auto &rows = catalog["shop"];
  const auto row = std::find_if(rows.begin(), rows.end(),
                                [id](const auto &entry) { return entry["id"].asInt64() == id; });
  if (row == rows.end())
    return nullptr;
  // the shop can load a reward asset after the world scan
  return &shops
              .insert_or_assign(reward, Binding{id, reward, unreal::object_index(reward),
                                                (*row)["price"].asInt()})
              .first->second;
}

bool outside_seed_purchase(Address reward, Address context) {
  return !selected_shop.empty() && unreal::read<int>(reward + 0x124) > 0 &&
         (commerce_query || shop_view(context));
}

struct ZeroPrice {
  Address object = 0;
  int price = 0;

  bool apply(Address reward, int expected) {
    if (unreal::read<int>(reward + 0x124) != expected || !unreal::set_reward_price(reward, 0))
      return false;
    object = reward;
    price = expected;
    return true;
  }

  ~ZeroPrice() {
    if (object)
      unreal::set_reward_price(object, price);
  }
};

} // namespace

bool can_grant(void *object, void *context, std::uint8_t *result, CanGrant original) {
  if (!session || !names || !result)
    return original(object, context, result);
  const auto address = reinterpret_cast<Address>(object);
  if (blocked(address)) {
    *result = 2;
    return false;
  }
  if (delivering && delivery_reward == address && cosmetics.count(address)) {
    *result = 0;
    return true;
  }
  const auto binding = shop(address);
  if (!binding && outside_seed_purchase(address, reinterpret_cast<Address>(context))) {
    *result = 2;
    return false;
  }
  if (binding && (!thps12_ap_ready() || (!purchasing && thps12_ap_completed(binding->id)))) {
    *result = 1;
    return false;
  }
  if (binding && thps12_ap_shop_stage_locked(binding->id)) {
    *result = 2;
    return false;
  }
  ZeroPrice price;
  if (shop_lock_query) {
    // spotlight items dont check for player cash
    const auto cost = binding ? binding->price : unreal::read<int>(address + 0x124);
    if (cost > 0 && !price.apply(address, cost)) {
      *result = 2;
      return false;
    }
  } else if (binding && !purchasing) {
    if (!thps12_ap_available(binding->id)) {
      *result = 3;
      return false;
    }
    if (!price.apply(address, binding->price)) {
      *result = 2;
      return false;
    }
  }
  if (!binding)
    return original(object, context, result);
  const auto previous_query = query_reward;
  query_reward = address;
  const auto allowed = original(object, context, result);
  query_reward = previous_query;
  return allowed;
}

int count(void *owner, void *object, Count original) {
  const auto address = reinterpret_cast<Address>(object);
  if (blocked(address))
    return 0;
  if (session && !delivering && query_reward == address && shop(address))
    return 0;
  if (session && !delivering && commerce_query)
    if (const auto binding = shop(address))
      return thps12_ap_completed(binding->id) ? 1 : 0;
  return original(owner, object);
}

bool at_limit(void *object, void *context, Limit original) {
  if (blocked(reinterpret_cast<Address>(object)))
    return false;
  if (session && !delivering && commerce_query)
    if (const auto binding = shop(reinterpret_cast<Address>(object)))
      return thps12_ap_ready() && thps12_ap_completed(binding->id);
  return original(object, context);
}

bool has_open_requirements(void *object, void *context, Limit original) {
  if (session && names && thps12_ap_ready() && shop(reinterpret_cast<Address>(object)))
    return false;
  return original(object, context);
}

int award(void *owner, void *object, Award original) {
  if (session && !delivering && suppressed_reward == reinterpret_cast<Address>(object))
    return 1;
  return original(owner, object);
}

void grant(void *object, void *context, std::uint8_t *result, Grant original) {
  const auto address = reinterpret_cast<Address>(object);
  if (result && blocked(address)) {
    *result = 2;
    return;
  }
  if (!session || (delivering && delivery_reward == address) || !names || !result) {
    original(object, context, result);
    return;
  }
  if (const auto binding = shop(address)) {
    if (delivering) {
      *result = 2;
      return;
    }
    // lock in the check before cash changes to avoid losing cash to desync
    if (!thps12_ap_ready() || thps12_ap_completed(binding->id)) {
      *result = 1;
      return;
    }
    if (!loaded_profile(reinterpret_cast<Address>(context)) ||
        unreal::read<int>(address + 0x124) != binding->price) {
      *result = 2;
      return;
    }

    struct Check {
      Address context;
      std::uint8_t result, allowed;
    } check{reinterpret_cast<Address>(context), 2, 0};

    call(address, "can_grant", &check);
    if (!check.allowed) {
      *result = check.result;
      return;
    }
    ZeroPrice price;
    if (!price.apply(address, binding->price) || !thps12_ap_complete(binding->id)) {
      *result = 2;
      return;
    }

    struct Purchase {
      Address previous;

      ~Purchase() {
        suppressed_reward = previous;
        purchasing = false;
      }
    } purchase{suppressed_reward};

    purchasing = true;
    suppressed_reward = address;
    original(object, context, result);
    if (diagnostic)
      diagnostic("shop_checked", std::to_string(binding->id));
    return;
  }
  if (outside_seed_purchase(address, reinterpret_cast<Address>(context))) {
    *result = 2;
    return;
  }
  const auto cosmetic = cosmetics.find(address);
  if (cosmetic != cosmetics.end() && withheld.count(cosmetic->second.id) &&
      valid(cosmetic->second, "RewardData")) {
    *result = 0;
    return;
  }
  original(object, context, result);
}

void grant_variable(void *object, void *context, std::uint8_t *result, Grant original) {
  const auto address = reinterpret_cast<Address>(object);
  if (cash_scope && result && names->is_a(address, "GameVariableIntRewardData")) {
    const auto reward = cash_assets.find(folded(names->path(address)));
    if (reward != cash_assets.end() && cash_scope->count(reward->second)) {
      *result = 0;
      return;
    }
  }
  original(object, context, result);
}

template <typename Invoke>
static bool observe_challenge_update(void *system, void *object, Invoke invoke) {
  const auto address = reinterpret_cast<Address>(object);
  const auto result = [&] {
    struct CashScope {
      const std::set<std::int64_t> *previous = cash_scope;
      ~CashScope() { cash_scope = previous; }
    } scope;
    cash_scope = nullptr;
    if (session && !delivering && verified && !missions::restoring()) {
      const auto binding = challenges.find(address);
      if (binding != challenges.end() && valid(binding->second, "ChallengeData")) {
        const auto cash = cash_challenges.find(binding->second.id);
        if (cash != cash_challenges.end())
          cash_scope = &cash->second;
      }
    }
    return invoke();
  }();
  if (!session || delivering || !verified || missions::restoring())
    return result;
  const auto it = challenges.find(address);
  if (it == challenges.end() || !selected_challenges.count(it->second.id) ||
      !valid(it->second, "ChallengeData"))
    return result;
  // update returns true only on a new completion
  if (!result && !it->second.dependency_proof)
    return result;
  if (!thps12_ap_ready()) {
    if (result)
      candidates.insert(it->second.id);
    return result;
  }
  if ((thps12_ap_completed(it->second.id) || !thps12_ap_has_location(it->second.id)) &&
      !thps12_ap_needs_goal_check(it->second.id))
    return result;

  struct Complete {
    Address challenge;
    std::uint8_t result;
  } complete{reinterpret_cast<Address>(object), 0};

  call(reinterpret_cast<Address>(system), "complete", &complete);
  if (complete.result)
    candidates.insert(it->second.id);
  return result;
}

bool update(void *system, void *object, void *context, Update original) {
  return observe_challenge_update(system, object, [&] { return original(system, object, context); });
}

bool update_epic(void *system, void *object, void *context, void *extra, EpicUpdate original) {
  return observe_challenge_update(system, object,
                                  [&] { return original(system, object, context, extra); });
}

bool availability(void *context, void *rewards, std::uint8_t *status, Availability original) {
  const auto previous_query = commerce_query;
  // profile badges and equipment share this query
  // shop counters also query from the front-end header
  commerce_query =
      session && !delivering && (shop_lock_query || shop_view(reinterpret_cast<Address>(context)));
  const auto result = original(context, rewards, status);
  commerce_query = previous_query;
  return result;
}

bool purchase(void *context, void *rewards, Purchase original) {
  const auto previous_query = commerce_query;
  commerce_query = session && !delivering;
  const auto result = original(context, rewards);
  commerce_query = previous_query;
  return result;
}
} // namespace thps12::commerce
