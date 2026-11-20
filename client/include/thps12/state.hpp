#pragma once
#include <cstdint>
#include <json/json.h>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace thps12 {
using Id = std::int64_t;

struct Requirement {
  Id item;
  int count;
};

struct Location {
  Id id, access, unlock;
  std::string level, mission;
  std::vector<std::vector<Requirement>> requirements;
  std::string kind = "mission";
  std::vector<Id> sources;
  std::string purchase_category;
  unsigned shop_stage = 1;
};

struct LocationView {
  const Location &location;
  bool available, in_logic, checked, pending;
};

// owned by the game thread.
// network callbacks only queue packets
class State {
public:
  bool handle(const Json::Value &packet);
  bool owns(Id id) const;
  int count(Id id) const;
  std::int64_t shop_cash() const;
  std::vector<Id> earned_milestones() const;
  unsigned locked_shop_stage(Id location) const;
  bool available(Id location) const;

  bool has_location(Id location) const { return ready() && locations_.count(location) != 0; }

  bool tracks_progress(Id location) const {
    return ready() && (locations_.count(location) || challenge_rules_.count(location) ||
                       progress_sources_.count(location));
  }

  bool completed(Id location) const;

  const std::map<Id, int> &shop_costs() const { return shop_costs_; }

  unsigned pickup_checks() const { return ready() ? pickup_checks_ : 0; }

  std::uint64_t progress_revision() const { return progress_revision_; }

  bool needs_goal_check(Id location) const;
  bool allows_trick(std::uint8_t category, bool special) const;
  bool allows_wallride() const;
  bool complete(Id location);
  bool can_complete(Id location) const;
  void restore_pending(const std::set<Id> &checks);
  void restore_earned(const std::set<Id> &checks);

  const std::set<Id> &earned() const { return earned_; }

  std::vector<LocationView> locations() const;

  bool ready() const { return configured_ && synced_ && error_.empty(); }

  bool online() const { return online_; }

  bool victory() const;
  Json::Value victory_progress() const;
  const Location *mission(Id location) const;

  const std::map<Id, Location> &missions() const { return missions_; }

  bool needs_sync() const { return needs_sync_; }

  const std::string &error() const { return error_; }

  const std::set<Id> &items() const { return items_; }

  const std::set<Id> &pending() const { return pending_; }

  const std::string &identity() const { return identity_; }

  const Json::Value &skater() const { return skater_; }

  const std::set<std::string> &active_levels() const { return active_levels_; }

private:
  void configure(const Json::Value &packet);
  bool receive(const Json::Value &packet);
  bool acknowledge(const Json::Value &checks);
  bool challenge_in_logic(Id id, std::map<Id, bool> &cache) const;
  bool requirements_met(const std::vector<std::vector<Requirement>> &) const;
  bool shop_funded(unsigned stage) const;
  bool can_spend_for_challenge(unsigned target) const;
  std::string seed_, identity_, error_;
  std::set<std::string> active_levels_;
  Json::Value skater_;
  bool configured_ = false, synced_ = false, online_ = false, needs_sync_ = false;

  struct VictoryGroup {
    std::vector<Id> locations;
    unsigned required;
  };

  unsigned required_groups_ = 1;
  std::string victory_mode_ = "objectives";
  std::vector<VictoryGroup> victory_groups_;
  std::set<Id> items_;
  std::map<Id, Location> locations_;
  std::map<Id, Location> missions_;
  std::map<Id, int> shop_costs_;
  std::map<Id, int> cash_values_;
  unsigned shop_stages_ = 1;
  int shop_budget_ = 0;
  unsigned shop_access_ = 0;
  std::int64_t cash_received_ = 0, cash_spent_ = 0;

  struct ChallengeRule {
    std::vector<std::vector<Requirement>> requirements;
    std::vector<Id> sources, children;
    unsigned source_count = 0, child_count = 0;
    std::string purchase_category;
    unsigned shop_spend = 0;
    bool medal_milestone = false;
  };

  std::map<Id, ChallengeRule> challenge_rules_;
  std::map<Id, Location> progress_sources_;
  std::vector<Id> received_;
  std::set<Id> owned_, checked_, pending_, earned_;
  std::set<Id> victory_sources_;
  std::vector<Id> milestones_;
  std::map<Id, std::vector<Id>> source_dependents_;
  unsigned pickup_checks_ = 0;
  std::uint64_t progress_revision_ = 0;
};

Json::Value parse_json(const std::string &text);
} // namespace thps12
