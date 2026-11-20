#include "thps12/api.h"
#include "thps12/runtime.hpp"
#include <exception>
#include <filesystem>

namespace {
thps12::Runtime runtime;
std::string snapshot, error;

template <class Function> int call(Function function) {
  try {
    function();
    return 1;
  } catch (const std::exception &e) {
    error = e.what();
    return 0;
  } catch (...) {
    error = "Unexpected native client error";
    return 0;
  }
}

std::string json_text(const Json::Value &value) {
  Json::StreamWriterBuilder writer;
  writer["indentation"] = "";
  return Json::writeString(writer, value);
}

Json::Value take_messages() {
  auto messages = runtime.take_messages();
  if (!error.empty()) {
    messages["messages"].append(error);
    error.clear();
  }
  return messages;
}
} // namespace

int thps12_ap_start(const char *server, const char *slot, const char *password) {
  return call(
      [&] { runtime.start(server ? server : "", slot ? slot : "", password ? password : ""); });
}

int thps12_ap_storage(const char *directory) {
  return call([&] {
    runtime.storage(directory && *directory ? std::filesystem::u8path(directory)
                                            : std::filesystem::path{});
  });
}

void thps12_ap_stop() {
  call([] { runtime.stop(); });
}

int thps12_ap_tick() {
  return call([] { runtime.tick(); });
}

int thps12_ap_command(const char *command) {
  return call([&] { runtime.command(command ? command : ""); });
}

int thps12_ap_complete(int64_t location) {
  bool accepted = false;
  if (!call([&] { accepted = runtime.complete(location); }))
    return 0;
  return accepted ? 1 : 0;
}

int thps12_ap_record_medal(int64_t location) {
  bool accepted = false;
  if (!call([&] { accepted = runtime.record_medal(location); }))
    return 0;
  return accepted ? 1 : 0;
}

int thps12_ap_owns(int64_t item) {
  return runtime.owns(item) ? 1 : 0;
}

int thps12_ap_count(int64_t item) {
  return runtime.count(item);
}

int64_t thps12_ap_shop_cash() {
  return runtime.shop_cash();
}

int thps12_ap_available(int64_t location) {
  return runtime.available(location) ? 1 : 0;
}

int thps12_ap_shop_stage_locked(int64_t location) {
  return runtime.shop_stage_locked(location) ? 1 : 0;
}

int thps12_ap_has_location(int64_t location) {
  return runtime.has_location(location) ? 1 : 0;
}

unsigned thps12_ap_pickup_checks() {
  return runtime.pickup_checks();
}

int thps12_ap_tracks_progress(int64_t location) {
  return runtime.tracks_progress(location) ? 1 : 0;
}

int thps12_ap_completed(int64_t location) {
  return runtime.completed(location) ? 1 : 0;
}

int thps12_ap_needs_goal_check(int64_t location) {
  return runtime.needs_goal_check(location) ? 1 : 0;
}

int thps12_ap_ready() {
  return runtime.ready() ? 1 : 0;
}

int thps12_ap_connecting() {
  return runtime.connecting() ? 1 : 0;
}

const char *thps12_ap_identity() {
  return runtime.ready() ? runtime.identity().c_str() : "";
}

const char *thps12_ap_skater() {
  static std::string tag;
  tag = runtime.ready() ? runtime.skater().get("tag", "").asString() : "";
  return tag.c_str();
}

uint8_t thps12_ap_starting_stat(uint8_t stat) {
  if (!runtime.ready() || !runtime.skater().isObject())
    return 0;
  const auto &values = runtime.skater()["starting_stats"];
  return stat < values.size() ? static_cast<uint8_t>(values[stat].asUInt()) : 0;
}

uint32_t thps12_ap_starter_piece(const char *slot) {
  if (!runtime.ready() || !runtime.skater().isObject())
    return 0;
  const auto &outfit = runtime.skater()["starter_pieces"];
  if (!outfit.isObject())
    return 0;
  return slot ? outfit.get(slot, 0).asUInt() : outfit.size();
}

int64_t thps12_ap_starter_reward(uint8_t index) {
  if (!runtime.ready() || !runtime.skater().isObject())
    return 0;
  const auto &rewards = runtime.skater()["starter_rewards"];
  return index < rewards.size() ? rewards[index].asInt64() : 0;
}

int thps12_ap_allows_trick(uint8_t category, int special) {
  if (special != 0 && special != 1)
    return 0;
  return runtime.allows_trick(category, special != 0) ? 1 : 0;
}

int thps12_ap_allows_wallride() {
  return runtime.allows_wallride() ? 1 : 0;
}

int thps12_ap_take_score_bonus(int maximum) {
  int count = 0;
  call([&] { count = runtime.take_score_bonus(maximum); });
  return count;
}

const char *thps12_ap_snapshot() {
  if (!call([] {
        auto data = runtime.view();
        auto messages = take_messages();
        for (const auto *key : {"messages", "rich_messages"}) {
          auto &entries = messages[key];
          data[key] = entries.isNull() ? Json::Value(Json::arrayValue) : std::move(entries);
        }
        snapshot = json_text(data);
      }))
    return "{\"ready\":false,\"error\":\"Snapshot failed\"}";
  return snapshot.c_str();
}

const char *thps12_ap_update_view(uint64_t *revision) {
  if (!revision || *revision == runtime.view_revision())
    return nullptr;
  static std::string view;
  if (!call([] { view = json_text(runtime.view()); }))
    return R"({"ready":false,"error":"Snapshot failed"})";
  *revision = runtime.view_revision();
  return view.c_str();
}

const char *thps12_ap_messages() {
  static std::string result;
  if (!call([] {
        auto messages = take_messages();
        result = messages.isNull() ? std::string{} : json_text(messages);
      }) ||
      result.empty())
    return nullptr;
  return result.c_str();
}

uint64_t thps12_ap_shop_revision() {
  return runtime.shop_revision();
}

const char *thps12_ap_shop_item(int64_t location) {
  static std::string result;
  if (!call([&] { result = json_text(runtime.shop_item(location)); }))
    return "null";
  return result.c_str();
}
