#pragma once
#include "journal.hpp"
#include "state.hpp"
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>

namespace thps12 {
class Runtime {
public:
  const Json::Value &skater() const { return state_.skater(); }

  void storage(const std::filesystem::path &directory);
  void start(const std::string &server, const std::string &slot, const std::string &password);
  void stop();
  void tick();
  void command(const std::string &text);
  bool complete(Id location);
  bool record_medal(Id location);
  int take_score_bonus(int maximum);

  bool owns(Id item) const { return state_.owns(item); }

  int count(Id item) const { return state_.count(item); }

  std::int64_t shop_cash() const { return state_.shop_cash(); }

  bool available(Id location) const { return state_.available(location); }

  bool shop_stage_locked(Id location) const { return state_.locked_shop_stage(location) != 0; }

  bool has_location(Id location) const { return state_.has_location(location); }

  unsigned pickup_checks() const { return state_.pickup_checks(); }

  bool tracks_progress(Id location) const { return state_.tracks_progress(location); }

  bool completed(Id location) const { return state_.completed(location); }

  bool needs_goal_check(Id location) const { return state_.needs_goal_check(location); }

  bool ready() const { return state_.ready(); }

  bool connecting() const { return started_; }
  const std::string &identity() const { return session_identity_; }

  bool allows_trick(std::uint8_t category, bool special) const {
    return state_.allows_trick(category, special);
  }

  bool allows_wallride() const { return state_.allows_wallride(); }

  const Json::Value &view();
  Json::Value take_messages();

  std::uint64_t view_revision() const { return view_revision_; }

  Json::Value shop_item(Id location) const;

  std::uint64_t shop_revision() const { return shop_revision_; }

private:
  void message(const std::string &text);
  void queue_message(Json::Value value);
  void invalidate_view();
  void sync_journal();
  State state_;
  std::mutex mutex_;
  std::deque<std::string> packets_;
  std::deque<Json::Value> messages_;
  bool started_ = false, was_online_ = false, goal_sent_ = false, sync_requested_ = false;
  bool queue_overflow_ = false;
  std::size_t queued_bytes_ = 0;
  std::string server_;
  std::unique_ptr<Journal> journal_;
  std::string session_identity_, journal_identity_;
  std::optional<std::uint64_t> saved_progress_;
  Json::Value view_;
  std::uint64_t view_revision_ = 1, shop_revision_ = 1;
  std::set<Id> sent_, earned_medals_;
  unsigned score_bonus_consumed_ = 0;
  std::map<Id, Json::Value> shop_items_;
  bool shop_scouted_ = false, data_package_ready_ = false;
  std::chrono::steady_clock::time_point last_scout_{};
};
} // namespace thps12
