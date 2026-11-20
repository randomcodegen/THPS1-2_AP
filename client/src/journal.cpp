#include "thps12/journal.hpp"
#include <fstream>
#include <stdexcept>
#include <windows.h>

namespace thps12 {
Journal::Journal(const std::filesystem::path &directory) {
  if (!directory.is_absolute())
    throw std::runtime_error("Journal directory must be absolute");
  std::filesystem::create_directories(directory);
  path_ = directory / "pending.json";
  lock_ = CreateFileW((directory / "pending.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                      nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (lock_ == INVALID_HANDLE_VALUE) {
    lock_ = nullptr;
    throw std::runtime_error("AP journal is already in use or inaccessible");
  }
  try {
    data_["schema"] = 1;
    data_["sessions"] = Json::objectValue;
    if (std::filesystem::exists(path_)) {
      if (std::filesystem::file_size(path_) > 4 * 1024 * 1024)
        throw std::runtime_error("AP journal exceeds 4 MiB");
      std::ifstream file(path_, std::ios::binary);
      if (!file)
        throw std::runtime_error("Cannot read AP journal");
      std::string text((std::istreambuf_iterator<char>(file)), {});
      if (file.bad())
        throw std::runtime_error("Cannot read AP journal");
      data_ = parse_json(text);
      if (data_["schema"] != 1 || !data_["sessions"].isObject())
        throw std::runtime_error("Invalid AP journal schema");
      for (const auto &identity : data_["sessions"].getMemberNames())
        load(identity);
      if (data_.isMember("earned")) {
        if (!data_["earned"].isObject())
          throw std::runtime_error("Invalid gameplay journal");
        for (const auto &identity : data_["earned"].getMemberNames())
          load_earned(identity);
      }
      if (data_.isMember("medals")) {
        if (!data_["medals"].isObject())
          throw std::runtime_error("Invalid AP medal journal");
        for (const auto &identity : data_["medals"].getMemberNames())
          load_medals(identity);
      }
      if (data_.isMember("score_bonus")) {
        if (!data_["score_bonus"].isObject())
          throw std::runtime_error("Invalid score-bonus journal");
        for (const auto &identity : data_["score_bonus"].getMemberNames())
          load_score_bonus(identity);
      }
    }
  } catch (...) {
    CloseHandle(lock_);
    lock_ = nullptr;
    throw;
  }
}

Journal::~Journal() {
  if (lock_)
    CloseHandle(lock_);
}

std::set<Id> Journal::load(const std::string &identity) const {
  return load_set("sessions", identity);
}

std::set<Id> Journal::load_medals(const std::string &identity) const {
  return load_set("medals", identity);
}

std::set<Id> Journal::load_set(const char *section, const std::string &identity) const {
  if (identity.empty() || identity.size() > 1024)
    throw std::runtime_error("Invalid journal session identity");
  const auto &sessions = data_[section];
  if (!sessions.isMember(identity))
    return {};
  const auto &entries = sessions[identity];
  if (!entries.isArray() || entries.size() > 4096)
    throw std::runtime_error("Invalid journal pending list");
  std::set<Id> result;
  for (const auto &entry : entries) {
    if (!entry.isInt64() || entry.asInt64() <= 0 || !result.insert(entry.asInt64()).second)
      throw std::runtime_error("Invalid/duplicate journal location");
  }
  return result;
}

void Journal::store(const std::string &identity, const std::set<Id> &pending) {
  store_set("sessions", identity, pending);
}

std::set<Id> Journal::load_earned(const std::string &identity) const {
  return load_set("earned", identity);
}

void Journal::store_progress(const std::string &identity, const std::set<Id> &pending,
                             const std::set<Id> &earned) {
  if (load(identity) == pending && load_earned(identity) == earned)
    return;
  auto next = data_;
  for (const auto &section :
       {std::pair<const char *, const std::set<Id> *>{"sessions", &pending}, {"earned", &earned}}) {
    if (section.second->size() > 4096)
      throw std::runtime_error("Gameplay journal list too large");
    auto &entries = next[section.first][identity];
    entries = Json::arrayValue;
    for (const auto id : *section.second) {
      if (id <= 0)
        throw std::runtime_error("Invalid gameplay journal location");
      entries.append(Json::Int64(id));
    }
  }
  commit(std::move(next));
}

void Journal::store_medals(const std::string &identity, const std::set<Id> &earned) {
  store_set("medals", identity, earned);
}

unsigned Journal::load_score_bonus(const std::string &identity) const {
  if (identity.empty() || identity.size() > 1024)
    throw std::runtime_error("Invalid journal session identity");
  const auto &section = data_["score_bonus"];
  if (!section.isNull() && !section.isObject())
    throw std::runtime_error("Invalid score-bonus journal");
  if (!section.isMember(identity))
    return 0;
  if (!section[identity].isUInt() || section[identity].asUInt() > 65536)
    throw std::runtime_error("Invalid score-bonus count");
  return section[identity].asUInt();
}

void Journal::store_score_bonus(const std::string &identity, unsigned consumed) {
  const auto previous = load_score_bonus(identity);
  if (consumed < previous || consumed > 65536)
    throw std::runtime_error("Invalid score-bonus count");
  if (consumed == previous)
    return;
  auto next = data_;
  next["score_bonus"][identity] = consumed;
  commit(std::move(next));
}

void Journal::store_set(const char *section, const std::string &identity,
                        const std::set<Id> &pending) {
  if (pending.size() > 4096)
    throw std::runtime_error("Journal pending list too large");
  for (auto id : pending)
    if (id <= 0)
      throw std::runtime_error("Invalid journal location");
  if (load_set(section, identity) == pending)
    return;
  auto next = data_;
  auto &entries = next[section][identity];
  entries = Json::arrayValue;
  for (auto id : pending)
    entries.append(Json::Int64(id));
  commit(std::move(next));
}

void Journal::commit(Json::Value next) {
  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";
  const auto text = Json::writeString(writer, next);
  if (text.size() > 4 * 1024 * 1024)
    throw std::runtime_error("AP journal exceeds 4 MiB");
  const auto temporary = path_.parent_path() / "pending.json.tmp";
  HANDLE output = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (output == INVALID_HANDLE_VALUE)
    throw std::runtime_error("Cannot write AP journal");
  DWORD count = 0;
  const bool okay =
      WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) &&
      count == text.size() && FlushFileBuffers(output);
  CloseHandle(output);
  if (!okay || !MoveFileExW(temporary.c_str(), path_.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw std::runtime_error("Cannot commit AP journal. The previous journal was preserved");
  data_ = std::move(next);
}
} // namespace thps12
