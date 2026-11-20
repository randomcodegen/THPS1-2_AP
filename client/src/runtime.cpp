#include "message_text.hpp"
#include "thps12/runtime.hpp"
#include "Archipelago.h"
#include <algorithm>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace thps12 {
namespace {
constexpr const char *game = "Tony Hawk's Pro Skater 1 + 2";

unsigned item_color(unsigned flags) {
  return flags & 1 ? 0xaf99ef : flags & 2 ? 0x6d8be8 : flags & 4 ? 0xfa8072 : 0x00eeee;
}

Json::Value formatted_message(const AP_Message &message, bool notify) {
  Json::Value value;
  value["text"] = std::string(utf8_prefix(message.text, message_text_limit));
  value["popup"] = notify;
  value["parts"] = Json::arrayValue;
  std::size_t used = 0;
  if (message.messageParts.size() <= 256)
    for (const auto &part : message.messageParts) {
      const auto text = std::string(utf8_prefix(part.text, message_text_limit - used));
      used += text.size();
      unsigned color = 0xffffff;
      if (part.type == AP_PlayerText)
        color = part.player == AP_GetPlayerID() ? 0xee00ee : 0xfafad2;
      if (part.type == AP_ItemText)
        color = item_color(part.flags);
      if (part.type == AP_LocationText)
        color = 0x00ff7f;
#ifdef THPS12_APCPP_RICH_MESSAGE_PARTS
      if (part.type == AP_EntranceText)
        color = 0x6495ed;
      if (part.type == AP_HintStatusText) {
        switch (part.flags) {
        case 0:
          color = 0xffffff;
          break;
        case 10:
          color = 0x6d8be8;
          break;
        case 20:
          color = 0xfa8072;
          break;
        case 30:
          color = 0xaf99ef;
          break;
        case 40:
          color = 0x00ff7f;
          break;
        default:
          color = 0xee0000;
          break;
        }
      }
#endif
      if (!text.empty()) {
        Json::Value span;
        span["text"] = text;
        span["color"] = color;
        value["parts"].append(span);
      }
      if (used == message_text_limit || text.size() < part.text.size())
        break;
    }
  if (value["parts"].empty()) {
    Json::Value span;
    span["text"] = value["text"];
    span["color"] = 0xffffff;
    value["parts"].append(span);
  }
  return value;
}

int medal_rank(const Location &location) {
  if (location.kind != "mission")
    return 0;
  if (location.mission == "bronze_medal")
    return 1;
  if (location.mission == "silver_medal")
    return 2;
  if (location.mission == "gold_medal")
    return 3;
  return 0;
}
} // namespace

void Runtime::storage(const std::filesystem::path &directory) {
  if (started_ && (journal_ || directory.empty() || !ready()))
    throw std::runtime_error("Disconnect before changing AP journal storage");
  invalidate_view();
  if (directory.empty()) {
    journal_.reset();
    journal_identity_.clear();
    return;
  }
  auto journal = std::make_unique<Journal>(directory);
  journal_ = std::move(journal);
  journal_identity_.clear();
}

void Runtime::message(const std::string &text) {
  Json::Value value;
  value["text"] = std::string(utf8_prefix(text, message_text_limit));
  value["popup"] = false;
  queue_message(std::move(value));
}

void Runtime::queue_message(Json::Value value) {
  if (messages_.size() == 100)
    messages_.pop_front();
  messages_.push_back(std::move(value));
}

void Runtime::start(const std::string &server, const std::string &slot,
                    const std::string &password) {
  if (server.empty() || slot.empty() || server.size() > 256 || slot.size() > 256 ||
      password.size() > 256)
    throw std::runtime_error("Server and slot are required (maximum 256 bytes each)");
  stop();
  if (server != server_)
    state_ = State{};
  server_ = server;
  Json::Value transport;
  transport["cmd"] = "NativeTransport";
  state_.handle(transport);
  AP_Init(server.c_str(), game, slot.c_str(), password.c_str());
  started_ = true;
  AP_SetItemClearCallback([] {});
  AP_SetItemRecvCallback([](std::int64_t, int, bool) {});
  AP_SetLocationCheckedCallback([](std::int64_t) {});
  const auto enqueue = [this](std::string packet) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (packets_.size() >= 1024 || queued_bytes_ + packet.size() > 4 * 1024 * 1024) {
      queue_overflow_ = true;
      return;
    }
    queued_bytes_ += packet.size();
    packets_.push_back(std::move(packet));
  };
  AP_SetNativePacketCallback(enqueue);
  AP_SetLocationInfoCallback([enqueue](const std::vector<AP_NetworkItem> &items) {
    Json::Value packet;
    packet["cmd"] = "NativeShopItems";
    packet["locations"] = Json::arrayValue;
    if (items.size() > 4096) {
      packet["cmd"] = "NativeFatal";
    } else
      for (const auto &item : items) {
        Json::Value row;
        row["location"] = Json::Int64(item.location);
        row["item"] = Json::Int64(item.item);
        row["player"] = item.player;
        row["flags"] = item.flags;
        row["name"] = item.itemName.substr(0, 512);
        row["player_name"] = item.playerName.substr(0, 256);
        packet["locations"].append(row);
      }
    Json::Value batch(Json::arrayValue);
    batch.append(packet);
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    enqueue(Json::writeString(writer, batch));
  });
#ifdef THPS12_APCPP_RICH_MESSAGE_PARTS
  AP_SetRichMessageParts(true);
#endif
  AP_Start();
  message("Connecting to Archipelago");
}

void Runtime::stop() {
  if (started_)
    AP_Shutdown();
  started_ = was_online_ = goal_sent_ = sync_requested_ = false;
  session_identity_.clear();
  journal_identity_.clear();
  saved_progress_.reset();
  invalidate_view();
  ++shop_revision_;
  data_package_ready_ = false;
  earned_medals_.clear();
  sent_.clear();
  shop_items_.clear();
  shop_scouted_ = false;
  last_scout_ = {};
  std::lock_guard<std::mutex> lock(mutex_);
  packets_.clear();
  queue_overflow_ = false;
  queued_bytes_ = 0;
  Json::Value disconnected;
  disconnected["cmd"] = "NativeDisconnected";
  state_.handle(disconnected);
}

void Runtime::tick() {
  if (!started_)
    return;
  std::deque<std::string> packets;
  bool overflow;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    packets.swap(packets_);
    queued_bytes_ = 0;
    overflow = queue_overflow_;
    queue_overflow_ = false;
  }
  if (overflow) {
    stop();
    message("Packet queue overflow. Reconnect to recover");
    return;
  }
  for (const auto &text : packets) {
    try {
      const auto batch = parse_json(text);
      if (!batch.isArray())
        throw std::runtime_error("Expected AP packet array");
      for (const auto &packet : batch) {
        const auto cmd = packet.get("cmd", "").asString();
        const bool connection_changed =
            cmd == "Connected" || cmd == "NativeDisconnected" || cmd == "NativeTransport";
        if (connection_changed) {
          sent_.clear();
          goal_sent_ = sync_requested_ = false;
          shop_items_.clear();
          shop_scouted_ = data_package_ready_ = false;
          last_scout_ = {};
        }
        if (state_.handle(packet)) {
          invalidate_view();
          if (connection_changed || cmd == "ReceivedItems")
            ++shop_revision_;
        }
        if (!state_.error().empty())
          throw std::runtime_error(state_.error());
        if (cmd == "NativeShopItems" && state_.ready()) {
          if (!packet["locations"].isArray() || packet["locations"].size() > 4096)
            throw std::runtime_error("Invalid shop scout response");
          bool changed = false;
          for (auto row : packet["locations"]) {
            if (!row["location"].isInt64() || !row["item"].isInt64() || !row["player"].isInt() ||
                row["player"].asInt() <= 0 || row["player"].asInt() > 65535 ||
                !row["flags"].isUInt() || row["flags"].asUInt() > 7 || !row["name"].isString() ||
                row["name"].asString().empty() || row["name"].asString().size() > 512 ||
                !row["player_name"].isString() || row["player_name"].asString().size() > 256)
              throw std::runtime_error("Invalid shop scout item");
            const auto id = row["location"].asInt64();
            if (!state_.shop_costs().count(id))
              continue;
            row["color"] = item_color(row["flags"].asUInt());
            if (row["player_name"].asString().empty())
              row["player_name"] = "Player " + std::to_string(row["player"].asInt());
            row["local"] = row["player"].asInt() == AP_GetPlayerID();
            auto &scout = shop_items_[id];
            if (row != scout) {
              scout = std::move(row);
              changed = true;
            }
          }
          if (changed)
            ++shop_revision_;
        }
        if (cmd == "Connected" && state_.online()) {
          Json::Value identity(Json::arrayValue);
          identity.append(server_);
          identity.append(state_.identity());
          Json::StreamWriterBuilder writer;
          writer["indentation"] = "";
          session_identity_ = Json::writeString(writer, identity);
          AP_RequestSync();
        }
      }
    } catch (const std::exception &error) {
      stop();
      message(error.what());
      return;
    }
  }
  if (!data_package_ready_ && state_.ready() &&
      AP_GetDataPackageStatus() == AP_DataPackageSyncStatus::Synced) {
    data_package_ready_ = true;
    invalidate_view();
  }
  if (journal_ && state_.ready()) {
    sync_journal();
    for (const auto medal_id : earned_medals_)
      if (state_.tracks_progress(medal_id) && state_.available(medal_id))
        complete(medal_id);
    for (const auto id : state_.earned_milestones())
      complete(id);
  }
  if (state_.needs_sync() && !sync_requested_) {
    AP_RequestSync();
    sync_requested_ = true;
  }
  if (!state_.needs_sync())
    sync_requested_ = false;
  const bool online = state_.online() && state_.ready() &&
                      AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated;
  if (!online) {
    sent_.clear();
    goal_sent_ = false;
  } else {
    if (!was_online_) {
      message("Archipelago connected and item history synchronized");
      if (state_.skater().isObject())
        message("Seed skater: " + state_.skater()["name"].asString() + " (" +
                state_.skater()["style"].asString() + ")");
    }
    const auto now = std::chrono::steady_clock::now();
    if (!shop_scouted_ || now - last_scout_ >= std::chrono::seconds(5)) {
      std::set<Id> locations;
      for (const auto &shop : state_.shop_costs()) {
        const auto id = shop.first;
        const auto scout = shop_items_.find(id);
        if (!shop_scouted_ ||
            (scout != shop_items_.end() &&
             scout->second["name"].asString().rfind(
                 "Unknown Item" + std::to_string(scout->second["item"].asInt64()) + " from ", 0) ==
                 0))
          locations.insert(id);
      }
      if (!locations.empty())
        AP_SendLocationScouts(locations, 0);
      shop_scouted_ = true;
      last_scout_ = now;
    }
    std::set<Id> checks;
    for (auto key : state_.pending())
      if (!sent_.count(key))
        checks.insert(key);
    if (!checks.empty()) {
      AP_SendItem(checks);
      sent_.insert(checks.begin(), checks.end());
    }
    if (!goal_sent_ && state_.victory()) {
      AP_StoryComplete();
      goal_sent_ = true;
    }
  }
  const bool notify_messages = online && was_online_;
  was_online_ = online;
  while (auto *raw = AP_PopLatestMessage()) {
    std::unique_ptr<AP_Message, decltype(&AP_FreeMessage)> msg(raw, AP_FreeMessage);
    queue_message(
        formatted_message(*msg, notify_messages && msg->type != AP_MessageType::CommandResult));
  }
}

void Runtime::invalidate_view() {
  view_ = {};
  ++view_revision_;
}

void Runtime::sync_journal() {
  if (session_identity_.empty())
    throw std::runtime_error("AP session identity is unavailable");
  if (journal_identity_ != session_identity_) {
    const auto &key = session_identity_;
    state_.restore_earned(journal_->load_earned(key));
    state_.restore_pending(journal_->load(key));
    earned_medals_ = journal_->load_medals(key);
    score_bonus_consumed_ = journal_->load_score_bonus(key);
    journal_identity_ = key;
    saved_progress_.reset();
    invalidate_view();
  }
  if (saved_progress_ == state_.progress_revision())
    return;
  journal_->store_progress(journal_identity_, state_.pending(), state_.earned());
  saved_progress_ = state_.progress_revision();
}

bool Runtime::complete(Id location) {
  if (!state_.can_complete(location))
    return false;
  auto candidate = state_;
  const bool accepted = candidate.complete(location);
  if (accepted && journal_) {
    if (journal_identity_.empty())
      throw std::runtime_error("Journal session not initialized");
    journal_->store_progress(journal_identity_, candidate.pending(), candidate.earned());
  }
  if (accepted) {
    state_ = std::move(candidate);
    if (journal_)
      saved_progress_ = state_.progress_revision();
    invalidate_view();
    if (state_.has_location(location))
      message("Location completed: " + std::to_string(location));
  }
  return accepted;
}

bool Runtime::record_medal(Id location) {
  if (!state_.ready() || !journal_ || journal_identity_.empty())
    return false;
  const auto earned = state_.mission(location);
  if (earned && medal_rank(*earned)) {
    auto candidate = earned_medals_;
    for (const auto &entry : state_.missions())
      if (state_.tracks_progress(entry.first) && entry.second.level == earned->level &&
          medal_rank(entry.second) && medal_rank(entry.second) <= medal_rank(*earned))
        candidate.insert(entry.first);
    journal_->store_medals(journal_identity_, candidate);
    earned_medals_ = std::move(candidate);
    return true;
  }
  return false;
}

int Runtime::take_score_bonus(int maximum) {
  if (maximum <= 0 || maximum > 65536 || !state_.ready() || !journal_ || journal_identity_.empty())
    return 0;
  const auto received = static_cast<unsigned>(state_.count(30120061));
  if (received <= score_bonus_consumed_)
    return 0;
  const auto count = std::min(static_cast<unsigned>(maximum), received - score_bonus_consumed_);
  journal_->store_score_bonus(journal_identity_, score_bonus_consumed_ + count);
  score_bonus_consumed_ += count;
  return static_cast<int>(count);
}

void Runtime::command(const std::string &text) {
  if (text.empty() || text.size() > 1024)
    throw std::runtime_error("Command must be 1-1024 bytes");
  std::istringstream input(text);
  std::string cmd;
  input >> cmd;
  if (cmd == "/help")
    message("/connect <server> <slot>, /disconnect, /status, /sync, "
            "/locations, /items. Other text goes to AP chat");
  else if (cmd == "/disconnect") {
    stop();
    message("Disconnected");
  } else if (cmd == "/connect") {
    std::string server, slot;
    input >> server;
    std::getline(input >> std::ws, slot);
    start(server, slot, "");
  } else if (cmd == "/status") {
    message(state_.ready() && state_.online() ? "Connected and synchronized"
                                              : "Waiting for connection/item history");
    if (const auto cash = shop_cash(); cash >= 0)
      message("AP shop cash: $" + std::to_string(cash));
  } else if (cmd == "/sync") {
    if (started_)
      AP_RequestSync();
  } else if (cmd == "/items") {
    for (auto key : state_.items())
      if (state_.owns(key))
        message(AP_GetItemName(key) +
                (state_.count(key) > 1 ? " x" + std::to_string(state_.count(key)) : ""));
  } else if (cmd == "/locations") {
    for (const auto &view : state_.locations())
      message(std::string(view.checked     ? "[checked] "
                          : view.pending   ? "[pending] "
                          : view.in_logic  ? "[in logic] "
                          : view.available ? "[unlocked] "
                                           : "[locked] ") +
              AP_GetLocationName(view.location.id));
  } else if (started_ && state_.online())
    AP_Say(text);
  else
    message("Connect before sending chat");
}

const Json::Value &Runtime::view() {
  if (!view_.isNull())
    return view_;
  Json::Value result;
  result["ready"] = state_.ready();
  result["online"] = state_.online();
  if (state_.ready())
    result["selected_skater"] = state_.skater();
  result["victory"] = state_.victory();
  result["error"] = state_.error();
  result["persistent_checks"] = journal_ != nullptr;
  result["completion"] = state_.victory_progress();
  result["active_levels"] = Json::arrayValue;
  for (const auto &level : state_.active_levels())
    result["active_levels"].append(level);
  result["locations"] = Json::arrayValue;
  for (const auto &view : state_.locations()) {
    Json::Value row;
    row["id"] = Json::Int64(view.location.id);
    row["name"] = AP_GetLocationName(view.location.id);
    row["level"] = view.location.level;
    row["mission"] = view.location.mission;
    row["kind"] = view.location.kind;
    row["available"] = view.available;
    row["in_logic"] = view.in_logic;
    row["checked"] = view.checked;
    row["pending"] = view.pending;
    row["goal_pending"] = state_.needs_goal_check(view.location.id);
    result["locations"].append(row);
  }
  result["owned_items"] = Json::arrayValue;
  for (auto key : state_.items())
    if (state_.owns(key)) {
      Json::Value item;
      item["id"] = Json::Int64(key);
      item["name"] = AP_GetItemName(key);
      item["count"] = state_.count(key);
      result["owned_items"].append(item);
    }
  view_ = std::move(result);
  return view_;
}

Json::Value Runtime::take_messages() {
  Json::Value result;
  if (messages_.empty())
    return result;
  result["messages"] = Json::arrayValue;
  result["rich_messages"] = Json::arrayValue;
  for (const auto &entry : messages_) {
    result["messages"].append(entry["text"]);
    result["rich_messages"].append(entry);
  }
  messages_.clear();
  return result;
}

Json::Value Runtime::shop_item(Id location) const {
  const auto found = shop_items_.find(location);
  Json::Value result = state_.ready() && found != shop_items_.end() ? found->second : Json::Value{};
  if (const auto stage = state_.locked_shop_stage(location))
    result["locked_stage"] = stage;
  return result;
}
} // namespace thps12
