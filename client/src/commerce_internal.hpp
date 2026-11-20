#pragma once
#include "thps12/commerce.hpp"
#include <set>

namespace thps12::commerce::detail {
struct Binding {
  std::int64_t id;
  Address object;
  std::int32_t index;
  int price;
  bool dependency_proof = false;
};

extern const unreal::Names *names;
extern Json::Value catalog;
extern Diagnostic diagnostic;
extern bool session, verified, delivering;
extern Address delivery_reward;
extern std::map<Address, Binding> shops, challenges, cosmetics;
extern std::set<std::int64_t> selected_shop, selected_challenges, withheld, candidates;
extern std::map<std::string, std::int64_t> cash_assets, shop_assets;
extern std::map<std::int64_t, std::set<std::int64_t>> cash_challenges;
extern std::set<std::string> blocked_assets, blocked_names;
extern bool shop_lock_query;

bool valid(const Binding &binding, const char *cls);
std::string folded(std::string value);
bool shop_view(Address context);
void call(Address object, const char *key, void *params);
bool loaded_profile(Address context);
} // namespace thps12::commerce::detail
