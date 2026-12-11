#include "console_input.hpp"
#include "message_text.hpp"
#include "thps12/api.h"
#include "thps12/commerce.hpp"
#include "thps12/console_text.hpp"
#include "thps12/gaps.hpp"
#include "thps12/missions.hpp"
#include "thps12/options.hpp"
#include "thps12/sessions.hpp"
#include "thps12/state.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <windows.h>

namespace thps12::console {
using detail::diagnostic;
using detail::message;

namespace {
using detail::enabled;
using detail::is_open;

const unreal::Names *names = nullptr;
std::uintptr_t objects = 0, font = 0, text_function = 0, background_function = 0,
               background_texture = 0;
std::uintptr_t pause_query = 0, pause_set = 0, paused_world = 0;
std::int32_t paused_world_index = -1;
std::chrono::steady_clock::time_point last_pause_lookup{};
Event process_event = nullptr;
using console_text::ConsoleLine;
using console_text::WrapConsoleText;
std::deque<ConsoleLine> messages;
console_text::ConsolePopupQueue popups;
std::vector<ConsoleLine> wrapped_messages;
bool history_dirty = true;
float history_width = 0;
Json::Value snapshot;
std::uint64_t snapshot_revision = 0;
Json::Value profile;
std::vector<std::wstring> hud_labels;
bool welcome_present = false, welcome_notice = false;
std::uintptr_t pending_welcome = 0, pending_welcome_function = 0;
std::int32_t pending_welcome_index = -1, pending_welcome_function_index = -1,
             pending_welcome_entry = 0;
std::uintptr_t map_menu = 0;
std::int32_t map_menu_index = -1;
std::uintptr_t visible_function = 0, spawn_function = 0, add_child_function = 0,
               set_font_function = 0, set_text_function = 0;
std::uintptr_t set_percent_function = 0;
std::uintptr_t set_enabled_function = 0, set_justification_function = 0;
std::uintptr_t convert_text_function = 0, parent_function = 0, set_visibility_function = 0;
std::uintptr_t text_class = 0;
std::uintptr_t gap_row = 0, gap_tree = 0;
std::int32_t gap_row_index = -1;
std::wstring gap_label;
std::uintptr_t tour_menu = 0;
std::int32_t tour_menu_index = -1;

struct TourRow {
  std::uintptr_t object = 0;
  std::int32_t index = -1;
  std::wstring label;
};

std::array<TourRow, 8> tour_rows{};
std::array<TourRow, 2> tour_location_rows{};
std::array<std::uint64_t, 3> cached_tour_text{};
std::array<std::uint64_t, 3> cached_gap_text{};
bool ui_properties_valid = false;
bool boot_property_valid = false;
std::uintptr_t pending_setup = 0, setup_owner_function = 0, setup_display_function = 0;
std::int32_t pending_setup_index = -1;
std::chrono::steady_clock::time_point last_ui_lookup{};
std::chrono::steady_clock::time_point last_menu_refresh{}, last_lookup{};

using unreal::wide;

ConsoleLine message_line(const Json::Value &value) {
  ConsoleLine line;
  const auto append = [&](const std::string &input_text, std::uint32_t color) {
    auto content = wide(utf8_prefix(input_text, message_text_limit));
    content.resize(std::min(content.size(), message_text_limit - line.text.size()));
    if (!content.empty() && content.back() >= 0xd800 && content.back() <= 0xdbff)
      content.pop_back();
    for (auto &c : content)
      if (c < 32 && c != L'\n')
        c = L' ';
    line.text += content;
    line.colors.insert(line.colors.end(), content.size(), color);
  };
  const auto &parts = value["parts"];
  if (parts.isArray() && parts.size() <= 256)
    for (const auto &part : parts) {
      if (!part["text"].isString())
        continue;
      const auto color = part["color"].isUInt() && part["color"].asUInt() <= 0xffffff
                             ? part["color"].asUInt()
                             : 0xffffff;
      append(part["text"].asString(), color);
    }
  if (line.text.empty() && value["text"].isString())
    append(value["text"].asString(), 0xffffff);
  return line;
}

void add_message(ConsoleLine line, bool notify) {
  if (messages.size() == 300)
    messages.pop_front();
  if (notify && !is_open() && !line.text.empty())
    popups.Add(line);
  messages.push_back(std::move(line));
  history_dirty = true;
}

} // namespace

void detail::message(const std::string &content, bool notify) {
  Json::Value value;
  value["text"] = content;
  add_message(message_line(value), notify);
}

namespace {
void receive_messages(const Json::Value &state) {
  const auto &rich = state["rich_messages"];
  for (Json::ArrayIndex i = 0; i < state["messages"].size(); ++i) {
    const auto &content = state["messages"][i];
    if (!content.isString())
      continue;
    if (rich.isArray() && i < rich.size() && rich[i].isObject() && rich[i]["text"] == content)
      add_message(message_line(rich[i]), rich[i].get("popup", false).asBool());
    else
      message(content.asString());
  }
}

std::uintptr_t text_size_function = 0;

bool lookup() {
  if (font && text_function && background_function && background_texture && text_size_function)
    return true;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_lookup < std::chrono::seconds(2))
    return false;
  last_lookup = now;
  font = names->find(objects, "/Engine/EngineFonts/Roboto.Roboto");
  text_function = names->find(objects, "/Script/Engine.Canvas.K2_DrawText");
  background_function = names->find(objects, "/Script/Engine.Canvas.K2_DrawTexture");
  background_texture =
      names->find(objects, "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture");
  text_size_function = names->find(objects, "/Script/Engine.Canvas.K2_TextSize");
  if (!font || !text_function || !background_function || !background_texture || !text_size_function)
    return false;
  if (unreal::read<std::uint16_t>(text_function + 0x9e) != 104 ||
      unreal::read<std::uint16_t>(background_function + 0x9e) != 72)
    throw std::runtime_error("Unsupported Canvas parameter layout");
  if (unreal::read<std::uint16_t>(text_size_function + 0x9e) != 40 ||
      unreal::read<std::uint16_t>(text_size_function + 0xa0) != 32)
    throw std::runtime_error("Unsupported Canvas text measurement layout");
  return true;
}

struct Vector {
  float x, y;
};

struct Color {
  float r, g, b, a;
};

struct BackgroundParams {
  std::uintptr_t texture;
  Vector position, size, uv_position, uv_size;
  Color color;
  std::uint8_t blend, padding[3];
  float rotation;
  Vector pivot;
};

static_assert(sizeof(BackgroundParams) == 72 && offsetof(BackgroundParams, color) == 40 &&
              offsetof(BackgroundParams, blend) == 56);

struct String {
  const wchar_t *data;
  std::int32_t length, capacity;
};

struct TextParams {
  std::uintptr_t font;
  String text;
  Vector position, scale;
  Color color;
  float kerning;
  Color shadow;
  Vector shadow_offset;
  std::uint8_t center_x, center_y, outlined, padding;
  Color outline;
};

static_assert(sizeof(TextParams) == 104 && offsetof(TextParams, position) == 0x18 &&
              offsetof(TextParams, outlined) == 0x56);

void text(std::uintptr_t canvas, const std::wstring &line, float x, float y, float scale,
          Color color = {1, 1, 1, 1}) {
  TextParams params{};
  params.font = font;
  params.text = {line.c_str(), static_cast<std::int32_t>(line.size() + 1),
                 static_cast<std::int32_t>(line.size() + 1)};
  params.position = {x, y};
  params.scale = {scale, scale};
  params.color = color;
  params.shadow = {0, 0, 0, color.a};
  params.shadow_offset = {1, 1};
  process_event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(text_function), &params);
}

float text_width(std::uintptr_t canvas, const std::wstring &content, float scale) {
  struct Size {
    std::uintptr_t font;
    String text;
    Vector scale, result;
  } params{
      font,
      {content.c_str(), static_cast<int>(content.size() + 1), static_cast<int>(content.size() + 1)},
      {scale, scale},
      {}};

  static_assert(sizeof(Size) == 40 && offsetof(Size, result) == 32);
  process_event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(text_size_function),
                &params);
  return std::isfinite(params.result.x) && params.result.x >= 0 ? params.result.x : 0;
}

void colored_text(std::uintptr_t canvas, const ConsoleLine &line, float x, float y, float scale,
                  float alpha = 1) {
  for (std::size_t first = 0; first < line.text.size();) {
    auto last = first + 1;
    while (last < line.text.size() && line.colors[last] == line.colors[first])
      ++last;
    const auto segment = line.text.substr(first, last - first);
    const auto color = line.colors[first];
    text(canvas, segment, x, y, scale,
         {((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f, (color & 255) / 255.f,
          alpha});
    x += text_width(canvas, segment, scale);
    first = last;
  }
}

using unreal::live;

bool lookup_pause() {
  if (pause_query && pause_set)
    return true;
  if (!names || !process_event)
    return false;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_pause_lookup < std::chrono::seconds(2))
    return false;
  last_pause_lookup = now;
  for (const auto entry : {std::pair<const char *, std::uintptr_t *>{
                               "/Script/Engine.GameplayStatics.IsGamePaused", &pause_query},
                           {"/Script/Engine.GameplayStatics.SetGamePaused", &pause_set}}) {
    const auto function = names->find(objects, entry.first);
    const auto &expected = profile["reflected_contracts"][entry.first];
    bool valid = function && expected.isObject() &&
                 unreal::read<std::uint16_t>(function + 0x9e) == expected["parms_size"].asUInt() &&
                 unreal::read<std::uint16_t>(function + 0xa0) == expected["return_offset"].asUInt();
    for (const auto &parameter : expected["parameters"].getMemberNames()) {
      const auto property = names->find(objects, std::string(entry.first) + "." + parameter);
      valid &= property && unreal::read<std::uint32_t>(property + 0x44) ==
                               expected["parameters"][parameter].asUInt();
    }
    if (valid)
      *entry.second = function;
  }
  return pause_query && pause_set;
}

bool set_pause(std::uintptr_t world, bool value) {
  struct Params {
    std::uintptr_t world;
    std::uint8_t paused, result;
  } params{world, static_cast<std::uint8_t>(value), 0};

  static_assert(offsetof(Params, paused) == 8 && offsetof(Params, result) == 9);
  process_event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(pause_set), &params);
  return params.result != 0;
}

void update_pause(std::uintptr_t world, bool in_level) {
  const bool wanted = is_open() && in_level && enabled();
  if (paused_world && (!wanted || paused_world != world ||
                       unreal::object_index(paused_world) != paused_world_index)) {
    if (names && live(paused_world) &&
        unreal::object_index(paused_world) == paused_world_index &&
        names->is_a(paused_world, "World")) {
      if (!lookup_pause() || !set_pause(paused_world, false))
        return;
      if (diagnostic)
        diagnostic("console_pause", "released");
    }
    paused_world = 0;
    paused_world_index = -1;
  }
  if (!wanted || paused_world || !names || !names->is_a(world, "World") || !lookup_pause())
    return;

  struct Params {
    std::uintptr_t world;
    std::uint8_t result;
  } params{world, 0};

  static_assert(offsetof(Params, result) == 8);
  process_event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(pause_query), &params);
  // keep any existing native-menu pause.
  // only release a pause started by the ap console
  if (!params.result && set_pause(world, true)) {
    paused_world = world;
    paused_world_index = unreal::object_index(world);
    if (diagnostic)
      diagnostic("console_pause", "acquired");
  }
}

bool visible(std::uintptr_t object) {
  if (!live(object))
    return false;
  std::uint8_t result = 0;
  process_event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(visible_function),
                &result);
  return result == 1;
}

void lookup_ui() {
  if (ui_properties_valid && spawn_function && add_child_function && set_font_function &&
      set_text_function && convert_text_function && parent_function && set_visibility_function &&
      visible_function && text_class && set_percent_function && set_enabled_function &&
      set_justification_function)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_ui_lookup < std::chrono::seconds(2))
    return;
  last_ui_lookup = now;
  ui_properties_valid = !profile["ui_properties"].empty();
  for (const auto &path : profile["ui_properties"].getMemberNames()) {
    const auto property = names->find(objects, path);
    ui_properties_valid &= property &&
                           unreal::read<std::uint32_t>(property + 0x44) ==
                               profile["ui_properties"][path]["offset"].asUInt() &&
                           unreal::read<std::int32_t>(property + 0x34) ==
                               profile["ui_properties"][path]["size"].asInt();
  }
  for (auto entry :
       {std::pair<const char *, std::uintptr_t *>{"/Script/UMG.Widget.IsVisible",
                                                  &visible_function},
        {"/Script/Engine.GameplayStatics.SpawnObject", &spawn_function},
        {"/Script/UMG.VerticalBox.AddChildToVerticalBox", &add_child_function},
        {"/Script/UMG.TextBlock.SetFont", &set_font_function},
        {"/Script/UMG.TextBlock.SetText", &set_text_function},
        {"/Script/Engine.KismetTextLibrary.Conv_StringToText", &convert_text_function},
        {"/Script/UMG.Widget.GetParent", &parent_function},
        {"/Script/UMG.Widget.SetVisibility", &set_visibility_function},
        {"/Script/UMG.ProgressBar.SetPercent", &set_percent_function},
        {"/Script/UMG.Widget.SetIsEnabled", &set_enabled_function},
        {"/Script/UMG.TextLayoutWidget.SetJustification", &set_justification_function}}) {
    const auto function = names->find(objects, entry.first);
    const auto &expected = profile["reflected_contracts"][entry.first];
    bool valid = function && expected.isObject() &&
                 unreal::read<std::uint16_t>(function + 0x9e) == expected["parms_size"].asUInt() &&
                 unreal::read<std::uint16_t>(function + 0xa0) == expected["return_offset"].asUInt();
    for (const auto &parameter : expected["parameters"].getMemberNames()) {
      const auto property = names->find(objects, std::string(entry.first) + "." + parameter);
      valid &= property && unreal::read<std::uint32_t>(property + 0x44) ==
                               expected["parameters"][parameter].asUInt();
    }
    if (valid)
      *entry.second = function;
  }
  text_class = names->find(objects, "/Script/UMG.TextBlock");
}

struct LocationCounts {
  unsigned checked = 0, in_logic = 0, configured = 0;
};

std::map<std::string, std::map<std::string, LocationCounts, std::less<>>> counts_by_level;

void index_location_counts() {
  counts_by_level.clear();
  const Json::Value &data = snapshot;
  for (const auto &row : data["locations"]) {
    auto &level = counts_by_level[row["level"].asString()];
    auto kind = row["kind"].asString();
    if (kind == "stat_point" || kind == "vv_symbol")
      kind = "collectible";
    const auto add = [&](LocationCounts &counts) {
      ++counts.configured;
      counts.checked += row["checked"].asBool() || row["pending"].asBool();
      counts.in_logic += row["available"].asBool() && row["in_logic"].asBool();
    };
    add(level[""]);
    if (!kind.empty())
      add(level[kind]);
  }
}

LocationCounts counts_for(const std::string &level, std::string_view kind) {
  const auto park = counts_by_level.find(level);
  if (park == counts_by_level.end())
    return {};
  const auto counts = park->second.find(kind);
  return counts == park->second.end() ? LocationCounts{} : counts->second;
}

std::wstring location_count(const Json::Value &level, std::string_view kind) {
  LocationCounts counts;
  const auto add = [&](const Json::Value &key) {
    const auto park = counts_for(key.asString(), kind);
    counts.checked += park.checked;
    counts.in_logic += park.in_logic;
    counts.configured += park.configured;
  };
  const auto &selected_levels = level["level"];
  if (selected_levels.isArray()) {
    for (const auto &key : selected_levels)
      add(key);
  } else
    add(selected_levels);
  if (!counts.configured)
    return L"";
  const bool collectibles = kind == "collectible";
  const auto label = kind.empty()          ? L"AP checks: "
                     : collectibles        ? L"AP items: "
                     : kind == "mission"   ? L"AP goals: "
                     : kind == "challenge" ? L"AP challenges: "
                                           : L"AP gaps: ";
  return label + std::to_wstring(counts.checked) + L"/" + std::to_wstring(counts.in_logic) + L" (" +
         std::to_wstring(counts.configured) + L")";
}

void update_hud_counts(const std::string &world, bool classic) {
  hud_labels.clear();
  if (!enabled() || !snapshot["ready"].asBool())
    return;
  Json::Value level;
  if (!classic)
    return;
  for (const auto &park : profile["parks"])
    if (park["world"].asString() == world) {
      level["level"] = park["key"];
      for (const auto kind : {"gap", "mission", "collectible"}) {
        auto label = location_count(level, kind);
        if (!label.empty())
          hud_labels.push_back(std::move(label));
      }
      break;
    }
}

std::wstring symbol_status(const Json::Value &level) {
  for (const auto &location : snapshot["locations"])
    if (location["kind"].asString() == "vv_symbol" && location["level"] == level["level"]) {
      if (location["checked"].asBool() || location["pending"].asBool())
        return L"AP VV symbol: checked";
      if (!location["available"].asBool())
        return L"AP VV symbol: locked";
      return location["in_logic"].asBool() ? L"AP VV symbol: in logic"
                                           : L"AP VV symbol: out of logic";
    }
  return L"";
}

struct TourSummary {
  std::array<std::wstring, 4> labels;
  float percent = 0;
  std::wstring locations;
};

TourSummary tour_counts(unsigned game) {
  if (!snapshot["ready"].asBool())
    return {{L"Connect to Archipelago", L"AP progress unavailable", L"AP Progress: --",
             L"Connect to Archipelago"},
            0,
            {}};
  unsigned total = 0, unlocked = 0, cleared = 0, total_checks = 0, checked = 0;
  const auto &levels = snapshot["active_levels"];
  const auto prefix = "/THPS" + std::to_string(game) + "/";
  Json::Value tour_levels;
  tour_levels["level"] = Json::arrayValue;
  for (const auto &park : profile["parks"]) {
    if (park["world"].asString().find(prefix) == std::string::npos ||
        std::none_of(levels.begin(), levels.end(),
                     [&](const auto &level) { return level == park["key"]; }))
      continue;
    ++total;
    tour_levels["level"].append(park["key"]);
    const bool owned = std::any_of(snapshot["owned_items"].begin(), snapshot["owned_items"].end(),
                                   [&](const auto &item) { return item["id"] == park["access"]; });
    if (owned)
      ++unlocked;
    const auto counts = counts_for(park["key"].asString(), "");
    if (owned && counts.configured && counts.checked == counts.configured)
      ++cleared;
    total_checks += counts.configured;
    checked += counts.checked;
  }
  const auto denominator = L"/" + std::to_wstring(total) + L" Parks ";
  const float percent = total_checks ? static_cast<float>(checked) / total_checks : 0;
  auto locations = location_count(tour_levels, "mission");
  for (const auto kind : {"gap", "collectible"}) {
    const auto label = location_count(tour_levels, kind);
    if (!label.empty())
      locations += (locations.empty() ? L"" : L"\n") + label;
  }
  auto all_checks = location_count(tour_levels, "");
  if (all_checks.empty())
    all_checks = L"AP checks: 0/0 (0)";
  return {
      {std::to_wstring(unlocked) + denominator + L"Unlocked",
       std::to_wstring(cleared) + denominator + L"Cleared",
       L"AP Progress: " + std::to_wstring(total_checks ? checked * 100 / total_checks : 0) + L"%",
       std::move(all_checks)},
      percent,
      locations};
}

void update_tours() {
  if (!enabled() || !live(tour_menu) ||
      unreal::object_index(tour_menu) != tour_menu_index)
    return;
  lookup_ui();
  if (!ui_properties_valid || !convert_text_function || !set_text_function || !visible_function ||
      !visible(tour_menu))
    return;
  const auto ranked = unreal::read<std::uintptr_t>(tour_menu + 0x418);
  if (names->is_a(ranked, "Widget_TourButton_C") && set_enabled_function &&
      set_visibility_function) {
    std::uint8_t disabled = 0, collapsed = 1;
    process_event(reinterpret_cast<void *>(ranked), reinterpret_cast<void *>(set_enabled_function),
                  &disabled);
    process_event(reinterpret_cast<void *>(ranked),
                  reinterpret_cast<void *>(set_visibility_function), &collapsed);
  }
  for (unsigned game = 1; game <= 2; ++game) {
    const auto card = unreal::read<std::uintptr_t>(tour_menu + (game == 1 ? 0x420 : 0x428));
    if (!names->is_a(card, "Widget_TourButton_C") || !visible(card))
      continue;
    const auto summary = tour_counts(game);
    const auto &labels = summary.labels;
    // Unlocked is the small Parks Complete row
    // Completion is the large percentage bar
    const std::array<unsigned, 4> offsets{0x318, 0x310, 0x300, 0x308};
    for (unsigned line = 0; line < labels.size(); ++line) {
      const auto wrapper = unreal::read<std::uintptr_t>(card + offsets[line]);
      if (!names->is_a(wrapper, "Widget_Alcatraz_TextBox_C"))
        continue;
      const auto text = unreal::read<std::uintptr_t>(wrapper + 0x2f0);
      if (!names->is_a(text, "TextBlock"))
        continue;
      auto &row = tour_rows[(game - 1) * 4 + line];
      const auto index = unreal::object_index(text);
      if (row.object == text && row.index == index && row.label == labels[line])
        continue;

      struct Convert {
        String input;
        std::array<std::uint64_t, 3> text;
      } convert{{labels[line].c_str(), static_cast<std::int32_t>(labels[line].size() + 1),
                 static_cast<std::int32_t>(labels[line].size() + 1)},
                cached_tour_text};

      process_event(reinterpret_cast<void *>(tour_menu),
                    reinterpret_cast<void *>(convert_text_function), &convert);
      cached_tour_text = convert.text;
      process_event(reinterpret_cast<void *>(text), reinterpret_cast<void *>(set_text_function),
                    cached_tour_text.data());
      row = {text, index, labels[line]};
    }
    const auto progress = unreal::read<std::uintptr_t>(card + 0x2f8);
    const auto bar = names->is_a(progress, "Widget_ProgressBar_Generic_C")
                         ? unreal::read<std::uintptr_t>(progress + 0x2c8)
                         : 0;
    if (set_percent_function && names->is_a(bar, "ProgressBar")) {
      float percent = summary.percent;
      process_event(reinterpret_cast<void *>(bar), reinterpret_cast<void *>(set_percent_function),
                    &percent);
    }
    const auto wrapper = unreal::read<std::uintptr_t>(card + 0x310);
    if (!names->is_a(wrapper, "Widget_Alcatraz_TextBox_C") || !parent_function || !spawn_function ||
        !add_child_function || !set_font_function || !set_justification_function ||
        !set_visibility_function || !text_class)
      continue;
    std::uintptr_t parent = 0;
    process_event(reinterpret_cast<void *>(wrapper), reinterpret_cast<void *>(parent_function),
                  &parent);
    if (!names->is_a(parent, "VerticalBox"))
      continue;
    auto &row = tour_location_rows[game - 1];
    if (!live(row.object) || unreal::object_index(row.object) != row.index) {
      if (summary.locations.empty())
        continue;
      const auto source = unreal::read<std::uintptr_t>(wrapper + 0x2f0);
      if (!names->is_a(source, "TextBlock"))
        continue;
      std::array<std::uint64_t, 11> font_info{};
      if (!unreal::copy(source + 0x190, font_info.data(), sizeof font_info))
        continue;
      const auto tree = unreal::read<std::uintptr_t>(card + 0x1b0);
      if (!live(tree))
        continue;

      struct Spawn {
        std::uintptr_t cls, outer, result;
      } spawn{text_class, tree, 0};

      process_event(reinterpret_cast<void *>(card), reinterpret_cast<void *>(spawn_function),
                    &spawn);
      if (!live(spawn.result))
        continue;
      row = {spawn.result, unreal::object_index(spawn.result), {}};
      process_event(reinterpret_cast<void *>(row.object),
                    reinterpret_cast<void *>(set_font_function), font_info.data());
      std::uint8_t center = 1;
      process_event(reinterpret_cast<void *>(row.object),
                    reinterpret_cast<void *>(set_justification_function), &center);
    }
    std::uintptr_t attached = 0;
    process_event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(parent_function),
                  &attached);
    if (attached != parent) {
      struct Child {
        std::uintptr_t content, slot;
      } child{row.object, 0};

      process_event(reinterpret_cast<void *>(parent), reinterpret_cast<void *>(add_child_function),
                    &child);
      if (!child.slot)
        continue;
    }
    if (row.label != summary.locations) {
      struct Convert {
        String input;
        std::array<std::uint64_t, 3> text;
      } convert{{summary.locations.c_str(), static_cast<std::int32_t>(summary.locations.size() + 1),
                 static_cast<std::int32_t>(summary.locations.size() + 1)},
                cached_tour_text};

      process_event(reinterpret_cast<void *>(card), reinterpret_cast<void *>(convert_text_function),
                    &convert);
      cached_tour_text = convert.text;
      process_event(reinterpret_cast<void *>(row.object),
                    reinterpret_cast<void *>(set_text_function), cached_tour_text.data());
      row.label = summary.locations;
    }
    std::uint8_t visibility = summary.locations.empty() ? 1 : 0;
    process_event(reinterpret_cast<void *>(row.object),
                  reinterpret_cast<void *>(set_visibility_function), &visibility);
  }
}

void update_gaps() {
  if (!enabled() || !live(map_menu) ||
      unreal::object_index(map_menu) != map_menu_index)
    return;
  lookup_ui();
  if (!ui_properties_valid || !spawn_function || !add_child_function || !set_font_function ||
      !set_text_function || !convert_text_function || !parent_function ||
      !set_visibility_function || !visible_function || !text_class)
    return;
  const auto panel = unreal::read<std::uintptr_t>(map_menu + 0x440);
  const auto stats = unreal::read<std::uintptr_t>(panel + 0x298);
  const auto collectibles = unreal::read<std::uintptr_t>(stats + 0x2f0);
  const auto anchor = unreal::read<std::uintptr_t>(collectibles + 0x238);
  if (!visible(map_menu) || !visible(panel) || !visible(stats) || !visible(anchor))
    return;
  const auto asset = names->path(unreal::read<std::uintptr_t>(stats + 0x300));
  const auto found =
      std::find_if(profile["gap_levels"].begin(), profile["gap_levels"].end(),
                   [&asset](const auto &level) { return level["asset"].asString() == asset; });
  auto label = found == profile["gap_levels"].end() ? L"" : location_count(*found, "mission");
  if (found != profile["gap_levels"].end()) {
    const auto gaps = location_count(*found, "gap");
    if (!gaps.empty())
      label += (label.empty() ? L"" : L"\n") + gaps;
    const auto symbol = symbol_status(*found);
    if (!symbol.empty())
      label += (label.empty() ? L"" : L"\n") + symbol;
  }
  const bool row_live = live(gap_row) && unreal::object_index(gap_row) == gap_row_index;
  if (label.empty()) {
    if (row_live) {
      std::uint8_t collapsed = 1;
      process_event(reinterpret_cast<void *>(gap_row),
                    reinterpret_cast<void *>(set_visibility_function), &collapsed);
    }
    return;
  }
  const auto tree = unreal::read<std::uintptr_t>(map_menu + 0x1b0);
  if (!live(tree))
    return;
  if (!row_live || gap_tree != tree) {
    const auto wrapper = unreal::read<std::uintptr_t>(panel + 0x280);
    const auto source = unreal::read<std::uintptr_t>(wrapper + 0x2f0);
    if (!live(wrapper) || !live(source) ||
        names->object_name(unreal::read<std::uintptr_t>(source + 0x10)) != "TextBlock")
      return;
    std::array<std::uint64_t, 11> font_info{};
    if (!unreal::copy(source + 0x190, font_info.data(), sizeof font_info))
      return;

    struct Spawn {
      std::uintptr_t cls, outer, result;
    } spawn{text_class, tree, 0};

    // both verified static thunks ignore their context object
    process_event(reinterpret_cast<void *>(map_menu), reinterpret_cast<void *>(spawn_function),
                  &spawn);
    if (!live(spawn.result))
      return;
    gap_row = spawn.result;
    gap_row_index = unreal::object_index(gap_row);
    gap_tree = tree;
    gap_label.clear();
    process_event(reinterpret_cast<void *>(gap_row), reinterpret_cast<void *>(set_font_function),
                  font_info.data());
    if (diagnostic)
      diagnostic("gap_panel",
                 "Created native gap row with menu paragraph font: " + names->path(source));
  }
  std::uintptr_t parent = 0;
  process_event(reinterpret_cast<void *>(gap_row), reinterpret_cast<void *>(parent_function),
                &parent);
  if (parent != anchor) {
    struct Child {
      std::uintptr_t content, slot;
    } child{gap_row, 0};

    process_event(reinterpret_cast<void *>(anchor), reinterpret_cast<void *>(add_child_function),
                  &child);
    if (!child.slot)
      return;
  }
  if (label != gap_label) {
    struct Convert {
      String input;
      std::array<std::uint64_t, 3> text;
    } convert{{label.c_str(), static_cast<std::int32_t>(label.size() + 1),
               static_cast<std::int32_t>(label.size() + 1)},
              cached_gap_text};

    static_assert(sizeof(Convert) == 40 && offsetof(Convert, text) == 16);
    process_event(reinterpret_cast<void *>(map_menu),
                  reinterpret_cast<void *>(convert_text_function), &convert);
    cached_gap_text = convert.text;
    process_event(reinterpret_cast<void *>(gap_row), reinterpret_cast<void *>(set_text_function),
                  cached_gap_text.data());
    gap_label = label;
  }
  std::uint8_t shown = 0;
  process_event(reinterpret_cast<void *>(gap_row),
                reinterpret_cast<void *>(set_visibility_function), &shown);
}

bool write_boot_list(std::uintptr_t array, std::uintptr_t data, const std::uintptr_t *kept,
                     int previous, int count) noexcept {
  __try {
    if (*reinterpret_cast<std::uintptr_t *>(array) != data ||
        *reinterpret_cast<int *>(array + 8) != previous ||
        *reinterpret_cast<int *>(array + 12) < previous)
      return false;
    std::memcpy(reinterpret_cast<void *>(data), kept,
                static_cast<std::size_t>(count) * sizeof(std::uintptr_t));
    std::memset(reinterpret_cast<void *>(data + count * sizeof(std::uintptr_t)), 0,
                static_cast<std::size_t>(previous - count) * sizeof(std::uintptr_t));
    *reinterpret_cast<int *>(array + 8) = count;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
} // namespace

void initialize(const unreal::Names *pool, std::uintptr_t array, const Json::Value &build,
                Event event, Diagnostic report) {
  options::initialize(pool, array, build, event, report);
  names = pool;
  objects = array;
  profile = build;
  process_event = event;
  diagnostic = report;
  gaps::initialize(pool, array, build, event, report);
}

void skip_boot_setup(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                     bool script) {
  if (!enabled() || !thps12_ap_ready() || !names || !live(object) ||
      names->object_name(unreal::read<std::uintptr_t>(object + 16)) != "MenuStack_BootFlow_C" ||
      names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return;
  const auto path = names->path(function);
  const auto &rule = profile["boot_setup_functions"][path];
  const auto &expected = profile["reflected_contracts"][path];
  if (!rule.isObject() || !expected.isObject() ||
      unreal::read<std::uint16_t>(function + 0x9e) != expected["parms_size"].asUInt() ||
      unreal::read<std::uint16_t>(function + 0xa0) != 65535 ||
      unreal::read<std::int32_t>(function + 0x60) != rule["script_size"].asInt())
    return;
  if (rule.isMember("entry")) {
    if (script && unreal::read<std::uintptr_t>(parameters + 0x10) != function)
      return;
    const auto locals = script ? unreal::read<std::uintptr_t>(parameters + 0x28) : parameters;
    if (!locals || unreal::read<std::int32_t>(locals) != rule["entry"].asInt())
      return;
  }
  const auto &boot_property = profile["boot_setup_property"];
  const auto offset = boot_property["offset"].asUInt();
  if (!boot_property_valid) {
    const auto property = names->find(objects, boot_property["path"].asString());
    boot_property_valid =
        offset && property &&
        names->object_name(unreal::read<std::uintptr_t>(property + 16)) == "ArrayProperty" &&
        unreal::read<std::uint32_t>(property + 0x44) == offset &&
        unreal::read<std::int32_t>(property + 0x34) == 16;
  }
  if (!boot_property_valid)
    return;

  struct Array {
    std::uintptr_t data;
    int count, capacity;
  } list{};

  if (!unreal::copy(object + offset, &list, sizeof list) || list.count <= 0 ||
      list.count > list.capacity || list.capacity > 64)
    return;
  std::array<std::uintptr_t, 64> classes{}, kept{};
  if (!unreal::copy(list.data, classes.data(),
                    static_cast<std::size_t>(list.count) * sizeof(std::uintptr_t)))
    return;
  int count = 0;
  for (int i = 0; i < list.count; ++i) {
    if (!live(classes[i]))
      return;
    const auto cls = names->path(classes[i]);
    const auto &screens = profile["boot_setup_screens"];
    if (std::none_of(screens.begin(), screens.end(),
                     [&cls](const auto &screen) { return screen.asString() == cls; }))
      kept[count++] = classes[i];
  }
  // remove repeated setup screens
  if (count != list.count &&
      write_boot_list(object + offset, list.data, kept.data(), list.count, count) && diagnostic)
    diagnostic("boot_setup_skipped", std::to_string(list.count - count));
}

void advance_boot_setup() {
  if (!pending_setup || !enabled() || !thps12_ap_ready())
    return;
  if (!live(pending_setup) ||
      unreal::object_index(pending_setup) != pending_setup_index) {
    pending_setup = 0;
    return;
  }
  if (!setup_owner_function || !setup_display_function) {
    const auto owner = names->find(objects, "/Script/VVUI.MenuWidget.GetOwningMenuStackWidget");
    const auto display =
        names->find(objects, "/Game/UI/Bootflow/MenuStack_BootFlow.MenuStack_BootFlow_C.Event "
                             "Display Screen");
    if (!owner || unreal::read<std::uint16_t>(owner + 0x9e) != 8 ||
        unreal::read<std::uint16_t>(owner + 0xa0) != 0 || !display ||
        unreal::read<std::uint16_t>(display + 0x9e) != 0 ||
        unreal::read<std::uint16_t>(display + 0xa0) != 65535)
      return;
    setup_owner_function = owner;
    setup_display_function = display;
  }
  std::uintptr_t owner = 0;
  process_event(reinterpret_cast<void *>(pending_setup),
                reinterpret_cast<void *>(setup_owner_function), &owner);
  if (!owner)
    return;
  pending_setup = 0;
  if (!live(owner) ||
      names->object_name(unreal::read<std::uintptr_t>(owner + 16)) != "MenuStack_BootFlow_C")
    return;
  const auto before = unreal::read<int>(owner + 0x3a0);
  skip_boot_setup(owner, setup_display_function, 0, false);
  if (unreal::read<int>(owner + 0x3a0) < before)
    process_event(reinterpret_cast<void *>(owner), reinterpret_cast<void *>(setup_display_function),
                  nullptr);
}

void observe(std::uintptr_t object, std::uintptr_t function) {
  gaps::observe(object, function);
  if (names && enabled() && live(object)) {
    const auto cls = names->object_name(unreal::read<std::uintptr_t>(object + 16));
    if (cls == "Menu_TourSelect_C" && names->path(object).rfind("/Engine/Transient.", 0) == 0) {
      if (tour_menu != object || tour_menu_index != unreal::object_index(object)) {
        tour_rows = {};
        tour_location_rows = {};
      }
      tour_menu = object;
      tour_menu_index = unreal::object_index(object);
      if (names->object_name(function) == "Destruct")
        tour_menu = 0;
    }
    if (cls == "Widget_TourButton_C" && names->object_name(function) == "SetTourProgression")
      for (auto &row : tour_rows)
        row.label.clear();
  }
  if (enabled())
    options::observe(object, function);
  if (names && enabled() && live(object)) {
    const auto name = names->object_name(function);
    if ((name == "Construct" || name == "Show") &&
        names->path(object).rfind("/Engine/Transient.", 0) == 0) {
      const auto cls = names->path(unreal::read<std::uintptr_t>(object + 16));
      const auto &screens = profile["boot_setup_screens"];
      if (std::any_of(screens.begin(), screens.end(),
                      [&cls](const auto &screen) { return cls == screen.asString(); })) {
        pending_setup = object;
        pending_setup_index = unreal::object_index(object);
      }
    }
  }
  if (names &&
      names->object_name(unreal::read<std::uintptr_t>(object + 0x10)) == "Menu_WelcomeScreen_C" &&
      names->path(object).rfind("/Engine/Transient.", 0) == 0) {
    const auto name = names->object_name(function);
    welcome_present = name != "Hide" && name != "Destruct";
  }
  if (!names ||
      names->object_name(unreal::read<std::uintptr_t>(object + 0x10)) != "Menu_MapSelect_C" ||
      names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return;
  if (names->object_name(function) == "Destruct") {
    if (map_menu == object)
      map_menu = 0;
    return;
  }
  map_menu = object;
  map_menu_index = unreal::object_index(object);
}

bool block_welcome(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                   bool script) {
  if (!enabled() || thps12_ap_ready()) {
    welcome_notice = false;
    return false;
  }
  if (!names || !live(object))
    return false;
  const auto widget = names->object_name(unreal::read<std::uintptr_t>(object + 0x10));
  const bool intermission = widget == "Widget_AutoSaveIconWarning_C";
  if ((!intermission && widget != "Menu_WelcomeScreen_C") ||
      names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return false;
  const auto path = names->path(function);
  const auto &gate = profile["welcome_gate_functions"][path];
  if (!gate.isObject())
    return false;
  const auto &contract = profile["reflected_contracts"][path];
  if (!contract.isObject() ||
      unreal::read<std::uint16_t>(function + 0x9e) != contract["parms_size"].asUInt() ||
      unreal::read<std::uint16_t>(function + 0xa0) != 65535 ||
      (gate.isMember("script_size") &&
       unreal::read<std::int32_t>(function + 0x60) != gate["script_size"].asInt()))
    return false;
  if (gate.isMember("entries")) {
    if (script && unreal::read<std::uintptr_t>(parameters + 0x10) != function)
      return false;
    const auto locals = script ? unreal::read<std::uintptr_t>(parameters + 0x28) : parameters;
    if (!locals)
      return false;
    const auto entry = unreal::read<std::int32_t>(locals);
    if (std::none_of(gate["entries"].begin(), gate["entries"].end(),
                     [entry](const auto &value) { return value.asInt() == entry; }))
      return false;
  }
  welcome_present = true;
  if (!pending_welcome) {
    pending_welcome = object;
    pending_welcome_function = function;
    pending_welcome_index = unreal::object_index(object);
    pending_welcome_function_index = unreal::object_index(function);
    const auto locals = script ? unreal::read<std::uintptr_t>(parameters + 0x28) : parameters;
    pending_welcome_entry = gate.isMember("entries") ? unreal::read<std::int32_t>(locals) : 0;
  }
  if (!welcome_notice) {
    welcome_notice = true;
    message("Connect to Archipelago before continuing. Open the console with "
            "F10. Set /server and /slot, then /connect.");
    if (diagnostic)
      diagnostic(intermission ? "intermission_held" : "welcome_blocked", path);
  }
  return true;
}

bool startup_held() {
  return pending_welcome != 0;
}

void release_welcome() {
  if (!pending_welcome || !thps12_ap_ready())
    return;
  const auto object = pending_welcome, function = pending_welcome_function;
  pending_welcome = 0;
  if (!live(object) || !live(function) ||
      unreal::object_index(object) != pending_welcome_index ||
      unreal::object_index(function) != pending_welcome_function_index)
    return;
  if (diagnostic)
    diagnostic("welcome_released", names->path(function));
  process_event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(function),
                &pending_welcome_entry);
}

bool block_options(std::uintptr_t object, std::uintptr_t function) {
  return enabled() && options::block_list(object, function);
}

bool block_tour_event(std::uintptr_t object, std::uintptr_t function, std::uintptr_t parameters,
                      bool script) {
  if (!enabled() || !names || !ui_properties_valid || !live(tour_menu) ||
      unreal::object_index(tour_menu) != tour_menu_index ||
      !names->is_a(object, "Widget_TourButton_C"))
    return false;
  if (object != unreal::read<std::uintptr_t>(tour_menu + 0x418))
    return false;
  const auto &rule = profile["ranked_menu_functions"][names->path(function)];
  if (!rule.isObject() ||
      unreal::read<std::uint16_t>(function + 0x9e) != rule["parms_size"].asUInt() ||
      unreal::read<std::uint16_t>(function + 0xa0) != 65535 ||
      unreal::read<std::uint32_t>(function + 0x60) != rule["script_size"].asUInt())
    return false;
  if (rule.isMember("entry")) {
    const auto locals = script ? unreal::read<std::uintptr_t>(parameters + 0x28) : parameters;
    if (!locals || unreal::read<int>(locals) != rule["entry"].asInt())
      return false;
  }
  return true;
}

void notify(const std::string &text) {
  message(text, true);
}

void tick(std::uintptr_t world_object, const std::string &world, bool classic) {
  release_welcome();
  advance_boot_setup();
  if (!detail::attach_window())
    return;
  const auto view = thps12_ap_update_view(&snapshot_revision);
  if (view) {
    snapshot = parse_json(view);
    index_location_counts();
    gaps::update_progress(snapshot);
  }
  if (const auto messages_json = thps12_ap_messages())
    receive_messages(parse_json(messages_json));
  detail::poll_input(classic);
  update_pause(world_object, std::any_of(profile["parks"].begin(), profile["parks"].end(),
                                         [&world](const auto &park) {
                                           return park["world"].asString() == world;
                                         }));
  const auto now = std::chrono::steady_clock::now();
  if (view || now - last_menu_refresh >= std::chrono::milliseconds(100)) {
    last_menu_refresh = now;
    commerce::update_challenge_markers(snapshot);
    update_hud_counts(world, classic);
    update_gaps();
    update_tours();
    if (enabled())
      options::tick();
    gaps::tick(enabled() && classic, world, world_object);
  }
}

std::wstring challenge_header_count() {
  if (!enabled() || !snapshot["ready"].asBool())
    return {};
  Json::Value menu;
  menu["level"] = "menu";
  constexpr std::wstring_view prefix = L"AP challenges: ";
  auto label = location_count(menu, "challenge");
  if (!label.empty())
    label.erase(0, prefix.size());
  return label;
}

std::wstring completion_caption() {
  const auto &completion = snapshot["completion"];
  if (!snapshot["ready"].asBool() || !completion["groups"].isArray() ||
      completion["groups"].empty())
    return {};
  unsigned checked = 0, required = completion["required_groups"].asUInt();
  if (completion["groups"].size() == 1) {
    checked = completion["groups"][0]["checked"].asUInt();
    required = completion["groups"][0]["required"].asUInt();
  } else
    for (const auto &group : completion["groups"])
      if (group["checked"].asUInt() >= group["required"].asUInt())
        ++checked;
  auto mode = completion["mode"].asString();
  std::replace(mode.begin(), mode.end(), '_', ' ');
  return L"Goal: " + wide(mode) + L" " + std::to_wstring(std::min(checked, required)) + L"/" +
         std::to_wstring(required);
}

bool draw(std::uintptr_t canvas) {
  using detail::keypad;
  using detail::keypad_chars;
  using detail::keypad_index;
  using detail::scroll;

  const auto width = unreal::read<std::int32_t>(canvas + 0x40),
             height = unreal::read<std::int32_t>(canvas + 0x44);
  if (!canvas || width < 320 || height < 240 || width > 16384 || height > 16384 || !lookup())
    return false;
  if (!is_open()) {
    gaps::draw(canvas);
    if (enabled())
      missions::draw_pickups(canvas, marker_enabled(false), marker_enabled(true));
  }
  const auto scale = std::clamp(static_cast<float>(height) / 900.0f, 0.65f, 1.5f);
  const float spacing = 23 * scale;
  // leave the game's bottom accept/back prompts and notifications clear
  const float bottom = static_cast<float>(height) - std::max(80.f, 90.f * scale);
  const auto columns = static_cast<std::size_t>(
      std::max(24, static_cast<int>(static_cast<float>(width) / (11 * scale)) - 5));
  const bool restart_required = enabled() && !sessions::notice().empty();
  constexpr auto restart_caption = L"AP save ready. Relaunch the game from your launcher.";
  static std::map<std::wstring, float> glyph_widths;
  static float measured_scale = 0;
  if (measured_scale != scale || glyph_widths.size() > 4096) {
    glyph_widths.clear();
    measured_scale = scale;
    history_dirty = true;
  }
  const auto measure = [&](std::wstring_view glyph) {
    const std::wstring key(glyph);
    const auto found = glyph_widths.find(key);
    if (found != glyph_widths.end())
      return found->second;
    return glyph_widths.emplace(key, text_width(canvas, key, scale)).first->second;
  };
  if (!is_open()) {
    const auto guidance = gaps::caption();
    const auto completion = completion_caption();
    const auto count_rows = static_cast<float>(hud_labels.size());
    text(canvas,
         restart_required ? restart_caption
         : welcome_present && enabled() && !thps12_ap_ready()
             ? L"Connect to Archipelago to continue | F10 console | /server, "
               L"/slot, /connect"
         : guidance.empty()
             ? (!enabled() ? L"AP inactive: restart with Launch AP "
                                        L"Test.cmd | F10 console"
                : completion.empty()  ? L"AP test profile | F10 / Back+Start opens console"
                                      : completion + L" | F10 console")
             : wide(guidance),
         20, bottom - (2 + count_rows) * spacing, scale);
    float count_y = bottom - (1 + count_rows) * spacing;
    for (const auto &label : hud_labels) {
      text(canvas, label, 20, count_y, scale);
      count_y += spacing;
    }
    const auto now = GetTickCount64();
    const float popup_width = std::min(static_cast<float>(width) - 40, 720.f * scale);
    const auto &visible_popups = popups.Advance(now, popup_width, measure);
    float popup_y = bottom - (4 + count_rows + static_cast<float>(visible_popups.size())) * spacing;
    for (const auto &line : visible_popups) {
      const float alpha = console_text::ConsolePopupAlpha(line.popup_until, now) / 255.f;
      BackgroundParams popup{background_texture,
                             {14, popup_y - 3 * scale},
                             {popup_width + 12, spacing},
                             {0, 0},
                             {1, 1},
                             {0.02f, 0.02f, 0.04f, alpha * 0.65f},
                             2,
                             {},
                             0,
                             {0, 0}};
      process_event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(background_function),
                    &popup);
      colored_text(canvas, line, 20, popup_y, scale, alpha);
      popup_y += spacing;
    }
    return true;
  }
  popups.Clear();
  BackgroundParams background{background_texture,
                              {10, 10},
                              {static_cast<float>(width) - 20, bottom - 20},
                              {0, 0},
                              {1, 1},
                              {0.02f, 0.02f, 0.04f, 0.60f},
                              2,
                              {},
                              0,
                              {0, 0}};
  process_event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(background_function),
                &background);
  float y = 18;
  text(canvas,
       restart_required
           ? restart_caption
           : wide(std::string("Archipelago diagnostics | ") +
                  (snapshot.get("ready", false).asBool() ? "synchronized"
                                                         : "disconnected / awaiting history") +
                  " | Tab completes | Ctrl+V pastes | Esc closes"),
       20, y, scale);
  y += spacing * 2;
  if (snapshot["selected_skater"].isObject()) {
    text(canvas,
         wide("Seed skater: " + snapshot["selected_skater"]["name"].asString() + " (" +
              snapshot["selected_skater"]["style"].asString() + ")"),
         20, y, scale);
    y += spacing;
  }
  if (const auto completion = completion_caption(); !completion.empty()) {
    text(canvas, completion, 20, y, scale);
    y += spacing;
  }
  const float available_width = static_cast<float>(width) - 40;
  if (history_dirty || history_width != available_width) {
    wrapped_messages.clear();
    for (const auto &entry : messages)
      for (auto &row : WrapConsoleText(entry, available_width, measure))
        wrapped_messages.push_back(std::move(row));
    history_dirty = false;
    history_width = available_width;
  }
  const auto &lines = wrapped_messages;
  const auto rows =
      std::max(1, static_cast<int>((bottom - y - (keypad ? 10 : 2) * spacing) / spacing));
  const int max_scroll = std::max(0, static_cast<int>(lines.size()) - rows);
  scroll = std::clamp(scroll, 0, max_scroll);
  const auto start = max_scroll - scroll;
  for (int i = start; i < static_cast<int>(lines.size()) && i < start + rows; ++i) {
    colored_text(canvas, lines[static_cast<std::size_t>(i)], 20, y, scale);
    y += spacing;
  }
  if (keypad) {
    float key_y = bottom - 9 * spacing;
    text(canvas,
         L"D-pad selects | A types | Y deletes | Start sends | X/B hides "
         L"keyboard",
         20, key_y, scale);
    key_y += spacing;
    for (std::size_t row = 0; row * 16 < keypad_chars.size(); ++row) {
      std::wstring line;
      for (std::size_t col = 0; col < 16 && row * 16 + col < keypad_chars.size(); ++col) {
        const auto index = row * 16 + col;
        const auto letter = keypad_chars[index] == L' ' ? L'\u2423' : keypad_chars[index];
        line += index == static_cast<std::size_t>(keypad_index) ? L"[" : L" ";
        line += letter;
        line += index == static_cast<std::size_t>(keypad_index) ? L"] " : L"  ";
      }
      text(canvas, line, 20, key_y, scale);
      key_y += spacing;
    }
  }
  text(canvas, detail::input_prompt(columns), 20, bottom - spacing - 10, scale);
  return true;
}
} // namespace thps12::console
