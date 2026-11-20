#pragma once
#include "state.hpp"
#include <filesystem>

namespace thps12 {
class Journal {
public:
  explicit Journal(const std::filesystem::path &directory);
  ~Journal();
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;
  std::set<Id> load(const std::string &identity) const;
  void store(const std::string &identity, const std::set<Id> &pending);
  std::set<Id> load_earned(const std::string &identity) const;
  void store_progress(const std::string &identity, const std::set<Id> &pending,
                      const std::set<Id> &earned);
  std::set<Id> load_medals(const std::string &identity) const;
  void store_medals(const std::string &identity, const std::set<Id> &earned);
  unsigned load_score_bonus(const std::string &identity) const;
  void store_score_bonus(const std::string &identity, unsigned consumed);

private:
  std::set<Id> load_set(const char *section, const std::string &identity) const;
  void store_set(const char *section, const std::string &identity, const std::set<Id> &entries);
  void commit(Json::Value next);
  std::filesystem::path path_;
  void *lock_ = nullptr;
  Json::Value data_;
};
} // namespace thps12
