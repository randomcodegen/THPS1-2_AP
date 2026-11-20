#include "thps12/state.hpp"
#include "thps12/api.h"
#include "commerce_catalog.hpp"
#include "logic_catalog.hpp"
#include "skater_catalog.hpp"
#include <algorithm>
#include <functional>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace thps12 {
namespace {
constexpr Id progressive_shop_access = 30120063;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

Id id(const Json::Value &value) {
  require(value.isInt64() && value.asInt64() > 0, "Invalid AP ID");
  return value.asInt64();
}

std::string name(const Json::Value &value) {
  require(value.isString() && !value.asString().empty() && value.asString().size() <= 256,
          "Invalid name");
  return value.asString();
}

std::string connection_refusal(const Json::Value &errors) {
  std::string message = "AP server refused the connection";
  const char *separator = ": ";
  if (errors.isArray()) {
    for (const auto &error : errors) {
      if (!error.isString())
        continue;
      auto reason = error.asString();
      if (reason.empty() || reason.size() > 128 ||
          std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        continue;
      if (reason == "InvalidSlot")
        reason = "Wrong slot name (InvalidSlot)";
      else if (reason == "InvalidPassword")
        reason = "Incorrect room password (InvalidPassword)";
      if (message.size() + reason.size() + 2 > 512)
        break;
      message += separator;
      message += reason;
      separator = ", ";
    }
  }
  return message;
}

std::vector<std::vector<Requirement>> requirements(const Json::Value &groups,
                                                   const std::set<Id> &items, unsigned limit) {
  require(groups.isArray() && groups.size() > 0 && groups.size() <= 64,
          "Invalid requirement alternatives");
  std::vector<std::vector<Requirement>> result;
  for (const auto &group : groups) {
    require(group.isArray() && group.size() <= limit, "Invalid requirement group");
    std::vector<Requirement> parsed;
    for (const auto &value : group) {
      int minimum = 1;
      if (value.isObject()) {
        require(value.size() == 2 && value["count"].isInt() && value["count"].asInt() >= 1 &&
                    value["count"].asInt() <= 50,
                "Invalid counted item requirement");
        minimum = value["count"].asInt();
      }
      const auto key = id(value.isObject() ? value["item"] : value);
      require(items.count(key) != 0, "Unknown requirement item");
      parsed.push_back({key, minimum});
    }
    result.push_back(std::move(parsed));
  }
  return result;
}
} // namespace

Json::Value parse_json(const std::string &text) {
  require(text.size() <= 4 * 1024 * 1024, "Packet exceeds 4 MiB");
  Json::CharReaderBuilder builder;
  builder["rejectDupKeys"] = true;
  builder["failIfExtra"] = true;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  Json::Value value;
  std::string errors;
  require(reader->parse(text.data(), text.data() + text.size(), &value, &errors), "Invalid JSON");
  return value;
}

void State::configure(const Json::Value &packet) {
  configured_ = synced_ = online_ = false;
  const auto &data = packet["slot_data"]["thps12"];
  require(data.isObject() && data["protocol"].isInt() && data["protocol"].asInt() == 17,
          "Unsupported THPS1+2 slot data. Generate a new seed with the current "
          "APWorld.");
  require(data["logic_revision"] == logic_revision,
          "THPS1+2 logic differs from the seed. Use the matching client build.");
  require(data["shop_stages"].isUInt() && data["shop_stages"].asUInt() >= 1 &&
              data["shop_stages"].asUInt() <= 20,
          "Invalid shop stage count");
  const auto shop_stages = data["shop_stages"].asUInt();
  static const auto commerce_catalog = parse_json(commerce_catalog_json);
  std::map<Id, const Json::Value *> models, source_models, shop_models;
  for (const auto &model : commerce_catalog["challenges"])
    models.emplace(model["id"].asInt64(), &model);
  for (const auto &model : commerce_catalog["source_locations"])
    source_models.emplace(model["id"].asInt64(), &model);
  for (const auto &model : commerce_catalog["shop"])
    shop_models.emplace(model["id"].asInt64(), &model);
  auto skater = data["selected_skater"];
  require(skater.isObject() &&
              skater.size() == 4U + skater.isMember("starting_stats") +
                                   skater.isMember("starter_pieces") +
                                   skater.isMember("starter_rewards") &&
              skater.isMember("starter_pieces") == skater.isMember("starter_rewards"),
          "Missing selected skater");
  static const auto roster = parse_json(skater_catalog_json);
  require(std::any_of(roster.begin(), roster.end(),
                      [&](const auto &entry) {
                        return skater["key"] == entry["key"] && skater["name"] == entry["name"] &&
                               skater["tag"] == entry["tag"] && skater["style"] == entry["style"];
                      }),
          "Unknown skater or mismatched stat layout");
  static const auto catalog = parse_json(logic_catalog_json);
  const auto &logic = catalog["skaters"][skater["key"].asString()];
  const auto rule_for = [&logic](const char *section, Id key,
                                 const Json::Value &row) -> const Json::Value & {
    if (row.isObject() && row.isMember("requires"))
      return row["requires"];
    return logic[section][std::to_string(key)];
  };
  if (skater.isMember("starting_stats")) {
    const auto &values = skater["starting_stats"];
    const auto &key = skater["key"];
    require((key == "createaskater" || key == "secretskater1" || key == "secretskater2") &&
                values.isArray() && values.size() == skater_stat_names.size(),
            "Invalid skater starting stats");
    static const auto starting = parse_json(skater_stats_json)["createaskater"];
    std::array<unsigned, 11> balance{};
    for (const auto *stat : skater_stat_names)
      ++balance[starting[stat].asUInt()];
    for (const auto &value : values) {
      require(value.isUInt() && value.asUInt() <= 10 && balance[value.asUInt()] > 0,
              "Invalid skater stat spread");
      --balance[value.asUInt()];
    }
  }
  if (skater.isMember("starter_pieces")) {
    const auto &outfit = skater["starter_pieces"];
    const auto &rewards = skater["starter_rewards"];
    require(skater["key"] == "createaskater" && outfit.isObject() && outfit.size() >= 6 &&
                outfit.size() <= 32 && outfit.isMember("Head") && outfit.isMember("SkinColor") &&
                outfit.isMember("BoardMaterial") && rewards.isArray() && rewards.size() <= 64,
            "Invalid custom skater outfit");
    for (const auto &slot : outfit.getMemberNames()) {
      const auto &piece = outfit[slot];
      require(!slot.empty() && slot.size() <= 32 && slot != "Makeup" && piece.isUInt() &&
                  piece.asUInt() > 0 && piece.asUInt() <= 65535,
              "Invalid custom skater piece");
    }
    std::set<Id> seen;
    for (const auto &reward : rewards) {
      const auto key = id(reward);
      require(seen.insert(key).second &&
                  std::any_of(commerce_catalog["cosmetics"].begin(),
                              commerce_catalog["cosmetics"].end(),
                              [key](const auto &row) { return row["id"].asInt64() == key; }),
              "Invalid starter cosmetic reward");
    }
  }
  require(data["item_ids"].isArray() && data["item_ids"].size() > 0 &&
              data["item_ids"].size() <= 4096,
          "Invalid item catalogue");
  std::set<Id> items;
  for (const auto &item : data["item_ids"])
    require(items.insert(id(item)).second, "Duplicate item");
  if (shop_stages > 1)
    require(items.count(progressive_shop_access), "Missing Progressive Shop Access item");
  std::map<Id, int> cash_values;
  std::set<Id> cash_ids;
  for (const auto &reward : commerce_catalog["cash_rewards"]) {
    const auto key = id(reward["id"]);
    cash_ids.insert(key);
    if (items.count(key))
      cash_values.emplace(key, reward["amount"].asInt());
  }
  require(data["locations"].isArray() && data["locations"].size() > 0 &&
              data["locations"].size() <= 4096,
          "Invalid location catalogue");
  std::map<Id, Location> locations;
  std::map<Id, int> shop_costs;
  std::set<std::string> shop_categories;
  std::vector<int> shop_budgets(shop_stages);
  std::set<std::tuple<std::string, std::string, std::string>> native_keys;
  for (const auto &entry : data["locations"]) {
    const auto key = id(entry.isObject() ? entry["id"] : entry);
    const auto shop = shop_models.find(key);
    const auto challenge = models.find(key);
    const auto career = source_models.find(key);
    require(shop != shop_models.end() || challenge != models.end() || career != source_models.end(),
            "Unknown location ID");
    const auto native_key = std::to_string(key);
    Location location{key, 0, 0, "menu", native_key, {{}}};
    if (shop != shop_models.end()) {
      location.kind = "shop";
      const auto &model = *shop->second;
      location.purchase_category = model["purchase_category"].asString();
      const auto price = model["price"].asInt();
      if (entry.isObject()) {
        require(entry.size() == 2 && entry["shop_stage"].isUInt() &&
                    entry["shop_stage"].asUInt() >= 1 &&
                    entry["shop_stage"].asUInt() <= shop_stages,
                "Invalid shop location stage");
        location.shop_stage = entry["shop_stage"].asUInt();
      }
      shop_costs.emplace(key, price);
      shop_categories.insert(location.purchase_category);
      shop_budgets[location.shop_stage - 1] += price;
    } else if (challenge != models.end()) {
      location.kind = "challenge";
      const auto &model = *challenge->second;
      location.purchase_category = model["purchase_category"].asString();
      require(!entry.isObject() && model["visible"].asBool() &&
                  model["unsupported"].asString().empty() &&
                  (model["skater"].asString().empty() || model["skater"] == skater["key"]),
              "Incompatible challenge");
      for (const auto &source : model["proof_sources"])
        location.sources.push_back(id(source));
    } else {
      require(!entry.isObject() || (entry.size() == 2 && entry.isMember("requires")),
              "Invalid career location override");
      const auto &model = *career->second;
      location.level = name(model["level"]);
      location.kind = name(model["kind"]);
      location.mission = name(catalog["career_keys"][native_key]);
      location.access = id(model["access"]);
      location.unlock = id(model["unlock"]);
      require(items.count(location.access) && items.count(location.unlock), "Unknown unlock item");
      location.requirements = requirements(rule_for("locations", key, entry), items, 64);
    }
    require(native_keys.emplace(location.level, location.kind, location.mission).second &&
                locations.emplace(location.id, location).second,
            "Duplicate location");
  }
  if (skater.isMember("starter_pieces") ||
      std::any_of(locations.begin(), locations.end(), [](const auto &entry) {
        return entry.second.kind == "shop" || entry.second.kind == "challenge";
      }))
    for (const auto &cosmetic : commerce_catalog["cosmetics"])
      items.insert(id(cosmetic["id"]));
  if (shop_costs.empty()) {
    require(shop_stages == 1 && cash_values.empty(), "Shop data requires AP shop locations");
  } else {
    require(cash_values.size() == cash_ids.size(), "Missing AP cash item");
    require(std::all_of(shop_budgets.begin(), shop_budgets.end(),
                        [](int budget) { return budget > 0; }),
            "Empty shop stage");
  }
  std::map<Id, Location> missions;
  std::vector<VictoryGroup> groups;
  std::set<std::string> levels;
  require(data["active_levels"].isArray() && data["active_levels"].size() > 0 &&
              data["active_levels"].size() <= 19,
          "Invalid active levels");
  for (const auto &level : data["active_levels"])
    require(levels.insert(name(level)).second, "Duplicate active level");
  for (const auto &entry : locations)
    require(levels.count(entry.second.level) || entry.second.kind == "shop" ||
                entry.second.kind == "challenge",
            "Location outside active levels");
  for (const auto &[key, model] : source_models) {
    if ((*model)["kind"] != "mission" || !levels.count((*model)["level"].asString()))
      continue;
    const auto access = id((*model)["access"]);
    require(items.count(access) && items.count(key), "Missing mission unlock item");
    missions.emplace(
        key, Location{key, access, key, name((*model)["level"]), name((*model)["mission"]), {}});
  }
  const auto &victory = data["victory"];
  auto mode = name(victory["mode"]);
  require(mode == "objectives" || mode == "levels" || mode == "gold_medals" ||
              mode == "goal_type" || mode == "gap_hunt" || mode == "collectibles" ||
              mode == "total_checks" || mode == "level_tour",
          "Unknown victory mode");
  require(victory["groups"].isArray() && victory["groups"].size() > 0 &&
              victory["groups"].size() <= 19 && victory["required_groups"].isUInt() &&
              victory["required_groups"].asUInt() > 0 &&
              victory["required_groups"].asUInt() <= victory["groups"].size(),
          "Invalid victory groups");
  const auto required_groups = victory["required_groups"].asUInt();
  std::set<Id> targets;
  for (const auto &entry : victory["groups"]) {
    require(entry["locations"].isArray() && entry["locations"].size() > 0 &&
                entry["locations"].size() <= 4096 && entry["required"].isUInt() &&
                entry["required"].asUInt() > 0 &&
                entry["required"].asUInt() <= entry["locations"].size(),
            "Invalid victory target");
    VictoryGroup group{{}, entry["required"].asUInt()};
    for (const auto &value : entry["locations"]) {
      const auto target = id(value);
      require(locations.count(target) && targets.insert(target).second,
              "Unknown/duplicate victory location");
      const auto &location = locations.at(target);
      require(mode == "total_checks" ||
                  ((mode == "gap_hunt") ? location.kind == "gap"
                   : (mode == "collectibles")
                       ? (location.kind == "stat_point" || location.kind == "vv_symbol")
                       : (location.kind == "mission" &&
                          (mode != "gold_medals" || location.mission == "gold_medal"))),
              "Wrong victory location type");
      group.locations.push_back(target);
    }
    groups.push_back(std::move(group));
  }
  std::map<Id, ChallengeRule> challenge_rules;
  std::map<Id, Location> progress_sources;
  const auto &source_overrides = data["challenge_source_overrides"];
  const auto &node_overrides = data["challenge_rule_overrides"];
  require(source_overrides.isObject() && source_overrides.size() <= 733 &&
              node_overrides.isObject() && node_overrides.size() <= 2089,
          "Invalid challenge overrides");
  unsigned used_source_overrides = 0, used_node_overrides = 0;
  const auto load_source = [&](Id key) {
    if (progress_sources.count(key))
      return;
    require(source_models.count(key) != 0, "Unknown challenge source");
    const auto &model = *source_models.at(key);
    require(levels.count(model["level"].asString()) != 0 && items.count(id(model["access"])) &&
                items.count(id(model["unlock"])),
            "Challenge source outside active parks");
    const auto key_text = std::to_string(key);
    const auto has_override = source_overrides.isMember(key_text);
    used_source_overrides += has_override;
    const auto &rule =
        has_override ? source_overrides[key_text] : logic["challenge_sources"][key_text];
    Location parsed{
        key, model["access"].asInt64(),    model["unlock"].asInt64(), model["level"].asString(),
        "",  requirements(rule, items, 64)};
    parsed.kind = model["kind"].asString();
    progress_sources.emplace(key, std::move(parsed));
  };
  std::map<Id, int> colors;
  std::function<void(Id, unsigned)> visit = [&](Id key, unsigned depth) {
    require(depth <= 32 && models.count(key) && colors[key] != 1,
            "Cyclic or invalid challenge dependency");
    if (colors[key] == 2)
      return;
    colors[key] = 1;
    const auto text = std::to_string(key);
    const auto &node = node_overrides[text];
    if (node_overrides.isMember(text)) {
      ++used_node_overrides;
      require(node.isObject() && !node.empty() &&
                  node.size() == unsigned(node.isMember("requires")) + node.isMember("sources") +
                                     node.isMember("children"),
              "Invalid challenge rule override");
    }
    const auto &model = *models.at(key);
    require(model["skater"].asString().empty() || model["skater"] == skater["key"],
            "Wrong-skater challenge dependency");
    for (const auto &level : model["map_levels"])
      require(levels.count(level.asString()) != 0, "Challenge dependency outside active parks");
    ChallengeRule rule;
    rule.requirements = requirements(rule_for("challenge_rules", key, node), items, 64);
    rule.purchase_category = model["purchase_category"].asString();
    require(rule.purchase_category.empty() || shop_categories.count(rule.purchase_category),
            "Purchase challenge has no matching AP shop check");
    rule.shop_spend = model.get("shop_spend", 0).asUInt();
    rule.medal_milestone = model.get("medal_milestone", false).asBool();
    require(rule.shop_spend <=
                static_cast<unsigned>(std::accumulate(shop_budgets.begin(), shop_budgets.end(), 0)),
            "Spending challenge exceeds the shop stock value");
    const auto parse_refs = [&](const char *field, const char *native, const char *count,
                                std::vector<Id> &target) {
      const auto &references =
          node.isObject() && node.isMember(field) ? node[field] : model[native];
      require(references.isArray() && references.size() <= model[native].size() &&
                  model[count].isUInt() && model[count].asUInt() <= references.size(),
              "Invalid native challenge cardinality");
      std::set<Id> unique;
      for (const auto &ref : references) {
        const auto dependency = id(ref);
        require(std::any_of(
                    model[native].begin(), model[native].end(),
                    [dependency](const auto &value) { return value.asInt64() == dependency; }) &&
                    unique.insert(dependency).second,
                "Invalid native challenge reference");
        target.push_back(dependency);
      }
    };
    parse_refs("sources", "native_sources", "source_count", rule.sources);
    parse_refs("children", "native_children", "child_count", rule.children);
    rule.source_count = model["source_count"].asUInt();
    rule.child_count = model["child_count"].asUInt();
    for (auto source : rule.sources)
      load_source(source);
    for (auto child : rule.children)
      visit(child, depth + 1);
    challenge_rules.emplace(key, std::move(rule));
    colors[key] = 2;
  };
  for (const auto &entry : locations)
    if (entry.second.kind == "challenge")
      visit(entry.first, 0);
  require(used_node_overrides == node_overrides.size() &&
              used_source_overrides == source_overrides.size(),
          "Unreferenced challenge override");
  require(!seed_.empty() && packet["team"].isUInt() && packet["slot"].isUInt() &&
              packet["slot"].asUInt() > 0,
          "Missing seed/team/slot identity");
  const auto identity = seed_ + "/" + std::to_string(packet["team"].asUInt()) + "/" +
                        std::to_string(packet["slot"].asUInt());
  unsigned pickup_checks = 0;
  std::map<Id, std::vector<Id>> source_dependents;
  for (const auto &[key, location] : locations) {
    if (location.kind == "stat_point")
      pickup_checks |= THPS12_STAT_POINT_CHECKS;
    else if (location.kind == "vv_symbol")
      pickup_checks |= THPS12_VV_SYMBOL_CHECKS;
    else if (location.kind == "challenge")
      for (auto source : location.sources)
        source_dependents[source].push_back(key);
  }
  std::vector<Id> milestones;
  for (const auto &[key, rule] : challenge_rules) {
    if (rule.shop_spend || rule.medal_milestone)
      milestones.push_back(key);
    for (auto source : rule.sources)
      source_dependents[source].push_back(key);
  }
  std::set<Id> victory_sources;
  for (const auto &group : groups)
    victory_sources.insert(group.locations.begin(), group.locations.end());

  if (identity != identity_) {
    ++progress_revision_;
    received_.clear();
    owned_.clear();
    checked_.clear();
    pending_.clear();
    earned_.clear();
  }
  identity_ = identity;
  items_ = std::move(items);
  locations_ = std::move(locations);
  skater_ = std::move(skater);
  active_levels_ = std::move(levels);
  missions_ = std::move(missions);
  shop_costs_ = std::move(shop_costs);
  cash_values_ = std::move(cash_values);
  shop_stages_ = shop_stages;
  shop_budget_ = std::accumulate(shop_budgets.begin(), shop_budgets.end(), 0);
  cash_spent_ = 0;
  for (auto key : earned_)
    if (const auto shop = shop_costs_.find(key); shop != shop_costs_.end())
      cash_spent_ += shop->second;
  challenge_rules_ = std::move(challenge_rules);
  progress_sources_ = std::move(progress_sources);
  victory_groups_ = std::move(groups);
  victory_sources_ = std::move(victory_sources);
  milestones_ = std::move(milestones);
  source_dependents_ = std::move(source_dependents);
  pickup_checks_ = pickup_checks;
  required_groups_ = required_groups;
  victory_mode_ = std::move(mode);
  error_.clear();
  needs_sync_ = false;
  configured_ = true;
  acknowledge(packet["checked_locations"]);
  online_ = true;
}

bool State::receive(const Json::Value &packet) {
  require(configured_, "Received items before valid slot data");
  require(packet["index"].isUInt() && packet["items"].isArray() && packet["items"].size() <= 65536,
          "Invalid item history");
  const auto index = packet["index"].asUInt();
  std::vector<Id> batch;
  for (const auto &item : packet["items"])
    batch.push_back(id(item["item"]));
  const bool was_synced = synced_;
  if (index > received_.size() || (index != 0 && !synced_)) {
    synced_ = false;
    needs_sync_ = true;
    return was_synced;
  }
  auto history = index == 0 ? std::vector<Id>{} : received_;
  for (std::size_t i = 0; i < batch.size(); ++i) {
    const auto position = index + i;
    if (position < history.size()) {
      if (history[position] != batch[i]) {
        synced_ = false;
        needs_sync_ = true;
        return was_synced;
      }
    } else
      history.push_back(batch[i]);
  }
  if (was_synced && history == received_)
    return false;
  received_ = std::move(history);
  shop_access_ = static_cast<unsigned>(
      std::count(received_.begin(), received_.end(), progressive_shop_access));
  cash_received_ = 0;
  for (auto key : received_)
    if (const auto cash = cash_values_.find(key); cash != cash_values_.end())
      cash_received_ += cash->second;
  owned_ = std::set<Id>(received_.begin(), received_.end());
  synced_ = true;
  needs_sync_ = false;
  return true;
}

bool State::acknowledge(const Json::Value &checks) {
  require(checks.isArray() && checks.size() <= 65536, "Invalid checked locations");
  std::vector<Id> validated;
  for (const auto &value : checks)
    validated.push_back(id(value));
  bool changed = false;
  for (auto key : validated)
    if (locations_.count(key)) {
      changed |= checked_.insert(key).second;
      if (pending_.erase(key)) {
        ++progress_revision_;
        changed = true;
      }
    }
  return changed;
}

bool State::handle(const Json::Value &packet) {
  try {
    require(packet.isObject() && packet["cmd"].isString(), "Invalid AP packet");
    const auto cmd = packet["cmd"].asString();
    if (cmd == "RoomInfo") {
      seed_ = name(packet["seed_name"]);
      return false;
    }
    if (cmd == "ReceivedItems")
      return receive(packet);
    if (cmd == "RoomUpdate" && packet.isMember("checked_locations"))
      return acknowledge(packet["checked_locations"]);
    if (cmd == "Connected")
      configure(packet);
    else if (cmd == "NativeDisconnected" || cmd == "NativeTransport") {
      online_ = synced_ = false;
      if (cmd == "NativeTransport") {
        error_.clear();
        needs_sync_ = false;
      }
    } else if (cmd == "NativeFatal" || cmd == "ConnectionRefused") {
      error_ = cmd == "ConnectionRefused" ? connection_refusal(packet["errors"])
                                         : "AP connection failed. Reconnect to recover";
      online_ = synced_ = false;
    } else
      return false;
  } catch (const std::exception &error) {
    error_ = error.what();
    configured_ = synced_ = online_ = false;
  }
  return true;
}

bool State::owns(Id key) const {
  return ready() && items_.count(key) && owned_.count(key);
}

int State::count(Id key) const {
  return ready() && items_.count(key)
             ? static_cast<int>(std::count(received_.begin(), received_.end(), key))
             : 0;
}

std::int64_t State::shop_cash() const {
  return ready() && !cash_values_.empty() ? std::max<std::int64_t>(0, cash_received_ - cash_spent_)
                                          : -1;
}

bool State::shop_funded(unsigned stage) const {
  return cash_received_ >= shop_budget_ && shop_access_ >= stage - 1;
}

bool State::can_spend_for_challenge(unsigned target) const {
  if (cash_spent_ >= target)
    return true;
  const auto remaining = static_cast<unsigned>(target - cash_spent_);
  const auto wallet = shop_cash();
  if (wallet < remaining)
    return false;
  std::vector<int> prices;
  std::int64_t available_total = 0;
  int highest_price = 0;
  for (const auto &[id, price] : shop_costs_) {
    if (completed(id) || !available(id))
      continue;
    prices.push_back(price);
    available_total += price;
    highest_price = std::max(highest_price, price);
  }
  if (available_total < remaining)
    return false;
  if (wallet >= static_cast<std::int64_t>(remaining) + highest_price - 1)
    return true;
  std::vector<bool> sums(remaining);
  sums[0] = true;
  unsigned largest = 0;
  for (auto price : prices) {
    for (auto subtotal = static_cast<int>(largest); subtotal >= 0; --subtotal) {
      if (!sums[subtotal] || subtotal + price > wallet)
        continue;
      if (static_cast<unsigned>(subtotal + price) >= remaining)
        return true;
      sums[subtotal + price] = true;
    }
    largest = std::min(remaining - 1, largest + static_cast<unsigned>(price));
  }
  return false;
}

std::vector<Id> State::earned_milestones() const {
  std::vector<Id> result;
  if (!earned_.empty())
    for (auto id : milestones_)
      if (can_complete(id))
        result.push_back(id);
  return result;
}

unsigned State::locked_shop_stage(Id key) const {
  if (!ready() || shop_stages_ == 1 || !shop_costs_.count(key))
    return 0;
  const auto stage = locations_.at(key).shop_stage;
  return shop_access_ < stage - 1 ? stage : 0;
}

bool State::available(Id key) const {
  if (const auto shop = shop_costs_.find(key); shop != shop_costs_.end())
    return !locked_shop_stage(key) && shop_cash() >= shop->second;
  const auto found = locations_.find(key);
  if (found != locations_.end())
    return found->second.kind == "shop" || found->second.kind == "challenge"
               ? ready()
               : owns(found->second.access) && owns(found->second.unlock);
  if (challenge_rules_.count(key))
    return ready();
  const auto source = progress_sources_.find(key);
  if (source != progress_sources_.end())
    return owns(source->second.access) && owns(source->second.unlock);
  const auto mission = missions_.find(key);
  return mission != missions_.end() && owns(mission->second.access) && owns(mission->second.unlock);
}

const Location *State::mission(Id key) const {
  const auto found = missions_.find(key);
  return ready() && found != missions_.end() ? &found->second : nullptr;
}

bool State::completed(Id key) const {
  return ready() && locations_.count(key) && (checked_.count(key) || pending_.count(key));
}

bool State::allows_trick(std::uint8_t category, bool special) const {
  Id unlock;
  // ETrickCategory. Special is an additional flag.
  switch (category) {
  case 0:
  case 9:
  case 11:
    unlock = 0;
    break; // None, Ollie, Transfer: basic movement
  case 1:
    unlock = 30120050;
    break;
  case 2:
    unlock = 30120051;
    break;
  case 3:
  case 4:
    unlock = 30120052;
    break; // Grind / Slide
  case 5:
    unlock = 30120054;
    break;
  case 6:
  case 7:
  case 8:
    unlock = 30120053;
    break; // NoseManual / Manual / Flatland
  case 10:
    unlock = 30120055;
    break;
  default:
    return false;
  }
  return (!unlock || owns(unlock)) && (!special || owns(30120056));
}

bool State::allows_wallride() const {
  return owns(30120057);
}

std::vector<LocationView> State::locations() const {
  std::vector<LocationView> result;
  result.reserve(locations_.size());
  std::map<Id, bool> challenge_cache;
  for (const auto &[key, location] : locations_) {
    const bool unlocked = available(key);
    const bool logic =
        unlocked && (challenge_rules_.count(key)
                         ? challenge_in_logic(key, challenge_cache)
                         : (!shop_costs_.count(key) || shop_funded(location.shop_stage)) &&
                               requirements_met(location.requirements));
    result.push_back(
        {location, unlocked, logic, checked_.count(key) != 0, pending_.count(key) != 0});
  }
  return result;
}

bool State::requirements_met(const std::vector<std::vector<Requirement>> &groups) const {
  return std::any_of(groups.begin(), groups.end(), [this](const auto &group) {
    return std::all_of(group.begin(), group.end(), [this](const auto &requirement) {
      return requirement.count == 1 ? owns(requirement.item)
                                    : count(requirement.item) >= requirement.count;
    });
  });
}

bool State::challenge_in_logic(Id key, std::map<Id, bool> &cache) const {
  if (const auto found = cache.find(key); found != cache.end())
    return found->second;
  const auto &rule = challenge_rules_.at(key);
  bool result = requirements_met(rule.requirements) &&
                (!rule.shop_spend || can_spend_for_challenge(rule.shop_spend));
  if (result && !rule.purchase_category.empty()) {
    result = std::any_of(shop_costs_.begin(), shop_costs_.end(), [&](const auto &shop) {
      const auto shop_id = shop.first;
      return locations_.at(shop_id).purchase_category == rule.purchase_category &&
             (earned_.count(shop_id) || (!completed(shop_id) && available(shop_id)));
    });
  }
  if (result) {
    unsigned sources = 0, children = 0;
    for (auto source : rule.sources) {
      if (!cache.count(source))
        cache[source] = requirements_met(progress_sources_.at(source).requirements);
      if (cache.at(source))
        ++sources;
    }
    if (sources < rule.source_count)
      result = false;
    else {
      for (auto child : rule.children)
        if (challenge_in_logic(child, cache))
          ++children;
      result = children >= rule.child_count;
    }
  }
  cache[key] = result;
  return result;
}

bool State::can_complete(Id key) const {
  const auto found = locations_.find(key);
  if (!tracks_progress(key) || earned_.count(key) || pending_.count(key) ||
      (checked_.count(key) && !needs_goal_check(key)))
    return false;
  if (!available(key))
    return false;
  const auto node = challenge_rules_.find(key);
  std::string purchase;
  if (node != challenge_rules_.end()) {
    const auto &rule = node->second;
    if (cash_spent_ < rule.shop_spend ||
        static_cast<unsigned>(std::count_if(
            rule.sources.begin(), rule.sources.end(),
            [this](Id source) { return earned_.count(source) != 0; })) < rule.source_count ||
        static_cast<unsigned>(std::count_if(
            rule.children.begin(), rule.children.end(),
            [this](Id child) { return earned_.count(child) != 0; })) < rule.child_count)
      return false;
    purchase = rule.purchase_category;
  } else if (found != locations_.end() && found->second.kind == "challenge") {
    if (std::any_of(found->second.sources.begin(), found->second.sources.end(), [this](Id source) {
          return locations_.count(source) && !earned_.count(source);
        }))
      return false;
    purchase = found->second.purchase_category;
  }
  if (!purchase.empty() &&
      std::none_of(earned_.begin(), earned_.end(), [this, &purchase](Id source) {
        const auto row = locations_.find(source);
        return row != locations_.end() && row->second.kind == "shop" &&
               row->second.purchase_category == purchase;
      }))
    return false;
  return true;
}

bool State::complete(Id key) {
  if (!can_complete(key))
    return false;
  earned_.insert(key);
  ++progress_revision_;
  if (const auto shop = shop_costs_.find(key); shop != shop_costs_.end())
    cash_spent_ += shop->second;
  if (locations_.count(key) && !checked_.count(key))
    pending_.insert(key);
  return true;
}

void State::restore_pending(const std::set<Id> &checks) {
  require(ready(), "Cannot restore pending checks before synchronization");
  for (const auto key : checks)
    if (locations_.count(key) && !checked_.count(key)) {
      if ((earned_.count(key) || complete(key)) && pending_.insert(key).second)
        ++progress_revision_;
    }
}

void State::restore_earned(const std::set<Id> &checks) {
  require(ready(), "Cannot restore gameplay evidence before synchronization");
  for (const auto id : checks)
    if (tracks_progress(id) && earned_.insert(id).second) {
      ++progress_revision_;
      if (const auto shop = shop_costs_.find(id); shop != shop_costs_.end())
        cash_spent_ += shop->second;
    }
}

bool State::needs_goal_check(Id id) const {
  if (ready() &&
      (challenge_rules_.count(id) || (!locations_.count(id) && progress_sources_.count(id))))
    return !earned_.count(id);
  if (!completed(id) || earned_.count(id))
    return false;
  if (victory_sources_.count(id) && !victory())
    return true;
  const auto dependents = source_dependents_.find(id);
  return dependents != source_dependents_.end() &&
         std::any_of(dependents->second.begin(), dependents->second.end(),
                     [this](Id child) { return !earned_.count(child); });
}

bool State::victory() const {
  return ready() && static_cast<unsigned>(std::count_if(
                        victory_groups_.begin(), victory_groups_.end(), [this](const auto &group) {
                          return static_cast<unsigned>(std::count_if(
                                     group.locations.begin(), group.locations.end(), [this](Id id) {
                                       return earned_.count(id) != 0;
                                     })) >= group.required;
                        })) >= required_groups_;
}

Json::Value State::victory_progress() const {
  Json::Value result;
  result["mode"] = victory_mode_;
  result["required_groups"] = required_groups_;
  result["groups"] = Json::arrayValue;
  for (const auto &group : victory_groups_) {
    Json::Value row;
    row["required"] = group.required;
    row["total"] = static_cast<unsigned>(group.locations.size());
    if (victory_mode_ == "levels" || victory_mode_ == "level_tour")
      row["level"] = locations_.at(group.locations.front()).level;
    row["checked"] =
        static_cast<unsigned>(std::count_if(group.locations.begin(), group.locations.end(),
                                            [this](Id id) { return earned_.count(id) != 0; }));
    result["groups"].append(row);
  }
  return result;
}
} // namespace thps12
