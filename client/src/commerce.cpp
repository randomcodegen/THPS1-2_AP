#include "commerce_internal.hpp"
#include "commerce_catalog.hpp"
#include "thps12/api.h"
#include "thps12/console.hpp"
#include "thps12/state.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <string_view>
#include <windows.h>

namespace thps12::commerce {
namespace detail {
const unreal::Names *names = nullptr;
Json::Value catalog;
Diagnostic diagnostic = nullptr;
bool session = false, verified = false, delivering = false;
Address delivery_reward = 0;
std::map<Address, Binding> shops, challenges, cosmetics;
std::set<std::int64_t> selected_shop, selected_challenges, withheld, candidates;
std::map<std::string, std::int64_t> cash_assets;
std::map<std::int64_t, std::set<std::int64_t>> cash_challenges;
std::set<std::string> blocked_assets, blocked_names;
std::map<std::string, std::int64_t> shop_assets;
} // namespace detail

using namespace detail;

namespace {
Address objects = 0, world = 0;
Address bound_world = 0;
Json::Value profile;
Event event = nullptr;
SaveReady save_ready = nullptr;
void (*free_engine_memory)(void *) = nullptr;

struct ShopLockQuery {
  bool previous = shop_lock_query;

  ShopLockQuery() { shop_lock_query = true; }

  ~ShopLockQuery() { shop_lock_query = previous; }
};

std::string identity;
std::map<std::string, Address> functions;

constexpr std::int64_t creator_challenge = 30300167;
std::chrono::steady_clock::time_point previous{};
std::chrono::steady_clock::time_point previous_ui{}, previous_ui_lookup{};
std::chrono::steady_clock::time_point previous_tile{}, previous_tile_lookup{};
std::map<std::string, Address> ui_functions;
std::map<std::string, Address> tile_functions;
bool updating_ui = false;

struct Refresh {
  Refresh() { updating_ui = true; }

  ~Refresh() { updating_ui = false; }
};

constexpr auto cash_widget_class = "Widget_SkateBucksTextBox_C";
constexpr auto cash_widget_path = "/Game/UI/Widgets/Shared/"
                                  "Widget_SkateBucksTextBox.Widget_SkateBucksTextBox_C";
constexpr unsigned displayed_cash_offset = 0x31c;
Address set_cash_text = 0, refresh_cash_text = 0;
std::chrono::steady_clock::time_point previous_cash_lookup{};

struct CashWidget {
  Address object;
  std::int32_t index;
  bool applied = false;
};

std::vector<CashWidget> cash_widgets;
Address text_property = 0;
Address swatch_texture = 0;

struct Title {
  Address object = 0;
  std::int32_t index = -1;
  bool applied = false;
};

struct CounterText {
  Address object = 0;
  std::int32_t index = -1;
  std::wstring label;
};

struct SlateColor {
  float r, g, b, a;
  std::array<unsigned char, 24> rest{};
};

static_assert(sizeof(SlateColor) == 40);

struct ShopTab {
  std::int32_t index = -1;
  CounterText counter;
};

struct Menu {
  Address object;
  std::int32_t index;
  std::array<Title, 2> titles{};
  Address grid = 0;
  std::string label;
  unsigned color = 0;
  std::map<Address, ShopTab> tabs;
};

std::vector<Menu> menus;
constexpr auto tile_class = "Widget_CustomSkater_ChoosePieceTiled_GridButton_C";

struct ShopTile {
  Address object;
  std::int32_t index;
  Address swatch = 0;
  std::int32_t swatch_index = -1;
  unsigned color = 0;
  std::int64_t location = 0;
  bool available = false;
};

std::vector<ShopTile> shop_tiles;
constexpr auto challenge_tile_class = "Widget_Challenges_SmallTile_C";
constexpr auto challenge_category_class = "Widget_Challenges_HubButton_C";
constexpr auto challenge_subcategory_class = "Widget_Challenges_ListSubCategory_C";
enum class ChallengeMarkerKind { tile, category, subcategory };

struct ChallengeMarker {
  Address object;
  std::int32_t index;
  ChallengeMarkerKind kind;

  struct Layer {
    Address image = 0;
    std::int32_t index = -1;
    bool shown = false;
  };

  std::array<Layer, 2> layers{};
};

std::map<Address, ChallengeMarker> challenge_markers;
std::map<std::string, Address> challenge_marker_functions;
std::chrono::steady_clock::time_point previous_challenge_marker_lookup{};
constexpr auto hub_class = "Menu_Skate_Shop_Hub_C";
constexpr auto hub_card_class = "Widget_Skate_Shop_Hub_Button_C";
constexpr auto shop_header_class = "Widget_SkateShopTabButton_C";
constexpr auto challenge_header_class = "Widget_ChallengesTabButton_C";
enum class ShopCategory { spotlight, boards, apparel, tattoos, logos, create_a_park, count };
constexpr std::array<const char *, static_cast<std::size_t>(ShopCategory::count)> hub_textures{
    "T_Spotlight_Category_Image", "T_Boards_Category_Image", "T_Apparel_Category_Image",
    "T_Tattoos_Category",         "T_Graphics_Category",     "T_CAP_Category_Image"};

struct HubCard {
  Address object;
  std::int32_t index;
  CounterText counter;
};

std::vector<HubCard> hub_cards;
HubCard shop_header{}, challenge_header{};
Address hub = 0, hub_text_property = 0;
std::int32_t hub_index = -1;
std::map<std::string, Address> hub_functions;
std::map<std::string, Address> tab_functions;
std::chrono::steady_clock::time_point previous_hub{}, previous_hub_lookup{};
std::chrono::steady_clock::time_point previous_tab_lookup{};
Address modular_data = 0;
std::chrono::steady_clock::time_point previous_spotlight{};
std::set<std::int64_t> new_spotlight;

struct NativeArray {
  Address data = 0;
  std::int32_t length = 0, capacity = 0;

  bool valid(int limit) const {
    return data && length > 0 && length <= capacity && capacity <= limit;
  }
};

struct HubStock {
  Address piece;
  std::int32_t index;
  std::int64_t id;
  bool chase;
};

std::vector<HubStock> hub_stock;
NativeArray cached_stock;

} // namespace

bool detail::valid(const Binding &binding, const char *cls) {
  return unreal::object_index(binding.object) == binding.index &&
         names->is_a(binding.object, cls);
}

std::string detail::folded(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool detail::shop_view(Address context) {
  if (!names)
    return false;
  const auto path = names->path(context);
  return path.find(".Widget_MenuStack_Skateshop_C_") != std::string::npos ||
         path.find(".Menu_SkateShopCategory_C_") != std::string::npos ||
         path.find(".Menu_Skate_Shop_Hub_C_") != std::string::npos;
}

void detail::call(Address object, const char *key, void *params) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(functions.at(key)), params);
}

namespace {
void ui_call(Address object, const char *key, void *params) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(ui_functions.at(key)), params);
}

CashWidget &track_cash_widget(Address object) {
  const auto index = unreal::object_index(object);
  const auto found =
      std::find_if(cash_widgets.begin(), cash_widgets.end(), [object, index](const auto &widget) {
        return widget.object == object && widget.index == index;
      });
  return found == cash_widgets.end() ? cash_widgets.emplace_back(CashWidget{object, index})
                                     : *found;
}

bool cash_ui_lookup() {
  if (names->is_a(set_cash_text, "Function") && names->is_a(refresh_cash_text, "Function"))
    return true;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous_cash_lookup < std::chrono::seconds(2))
    return false;
  previous_cash_lookup = now;
  const std::string root = cash_widget_path;
  const auto set = root + ".SetSkateBucks", refresh = root + ".RefreshSkateBucksTextBox";
  const auto displayed = root + ".DisplayedCurrentSkateBucks";
  const auto value = set + ".SkateBucks", animate = refresh + ".PlayUpdateAnimation";
  const auto found = names->find_many(objects, {set, refresh, displayed, value, animate});
  if (found.size() != 5)
    return false;
  const auto valid_property = [&](const std::string &path, const char *type, unsigned offset,
                                  unsigned size) {
    const auto field = found.at(path);
    return names->object_name(unreal::read<Address>(field + 16)) == type &&
           unreal::read<unsigned>(field + 0x44) == offset &&
           unreal::read<unsigned>(field + 0x34) == size;
  };
  const auto valid_method = [&](const std::string &path, unsigned size, unsigned script_size) {
    const auto fn = found.at(path);
    return names->is_a(fn, "Function") && unreal::read<std::uint16_t>(fn + 0x9e) == size &&
           unreal::read<std::uint16_t>(fn + 0xa0) == 0xffff &&
           unreal::read<unsigned>(fn + 0x60) == script_size;
  };
  if (!valid_method(set, 4, 125) || !valid_method(refresh, 1, 348) ||
      !valid_property(value, "IntProperty", 0, 4) ||
      !valid_property(animate, "BoolProperty", 0, 1) ||
      !valid_property(displayed, "IntProperty", displayed_cash_offset, 4))
    return false;
  set_cash_text = found.at(set);
  refresh_cash_text = found.at(refresh);
  return true;
}

void set_ap_cash(CashWidget &widget, std::int64_t balance) {
  int value = static_cast<int>(std::min<std::int64_t>(balance, std::numeric_limits<int>::max()));
  widget.applied = true;
  if (unreal::read<int>(widget.object + displayed_cash_offset) != value)
    event(reinterpret_cast<void *>(widget.object), reinterpret_cast<void *>(set_cash_text), &value);
}

void update_cash_ui() {
  if (cash_widgets.empty() || !cash_ui_lookup())
    return;
  const auto balance = session ? thps12_ap_shop_cash() : -1;
  Refresh guard;
  for (auto it = cash_widgets.begin(); it != cash_widgets.end();) {
    const auto object = it->object;
    if (unreal::object_index(object) != it->index ||
        !names->is_a(object, cash_widget_class)) {
      it = cash_widgets.erase(it);
      continue;
    }
    if (balance >= 0) {
      set_ap_cash(*it, balance);
    } else if (it->applied) {
      std::uint8_t animate = 0;
      event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(refresh_cash_text),
            &animate);
      it->applied = false;
    }
    ++it;
  }
}

bool ui_lookup(const char *section, std::map<std::string, Address> &resolved,
               std::chrono::steady_clock::time_point &previous_lookup,
               Address *converted_text = nullptr) {
  if (!resolved.empty() && std::all_of(resolved.begin(), resolved.end(), [](const auto &f) {
        return names->is_a(f.second, "Function");
      }))
    return true;
  resolved.clear();
  const auto now = std::chrono::steady_clock::now();
  if (now - previous_lookup < std::chrono::seconds(2))
    return false;
  previous_lookup = now;
  const auto &config = profile[section];
  if (!config.isObject())
    return false;
  std::vector<std::string> paths;
  for (const auto &path : config["properties"].getMemberNames())
    paths.push_back(path);
  for (const auto &key : config["functions"].getMemberNames()) {
    const auto path = config["functions"][key].asString();
    paths.push_back(path);
    for (const auto &parm : profile["reflected_contracts"][path]["parameters"].getMemberNames())
      paths.push_back(path + "." + parm);
  }
  const auto found = names->find_many(objects, paths);
  for (const auto &path : paths)
    if (!found.count(path))
      return false;
  for (const auto &path : config["properties"].getMemberNames()) {
    const auto field = found.at(path);
    const auto &expected = config["properties"][path];
    if (names->object_name(unreal::read<Address>(field + 16)) != expected["class"].asString() ||
        unreal::read<std::uint32_t>(field + 0x44) != expected["offset"].asUInt() ||
        unreal::read<std::uint32_t>(field + 0x34) != expected["size"].asUInt())
      return false;
  }
  std::map<std::string, Address> functions_found;
  for (const auto &key : config["functions"].getMemberNames()) {
    const auto path = config["functions"][key].asString();
    const auto fn = found.at(path);
    const auto &expected = profile["reflected_contracts"][path];
    if (!expected.isObject() ||
        unreal::read<std::uint16_t>(fn + 0x9e) != expected["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(fn + 0xa0) != expected["return_offset"].asUInt() ||
        (expected.isMember("script_size") &&
         unreal::read<std::uint32_t>(fn + 0x60) != expected["script_size"].asUInt()))
      return false;
    for (const auto &parm : expected["parameters"].getMemberNames())
      if (unreal::read<std::uint32_t>(found.at(path + "." + parm) + 0x44) !=
          expected["parameters"][parm].asUInt())
        return false;
    functions_found[key] = fn;
  }
  if (converted_text)
    *converted_text = found.at(config["functions"]["convert"].asString() + ".ReturnValue");
  resolved = std::move(functions_found);
  return true;
}

Address child(Address parent, unsigned offset, const char *cls) {
  const auto value = unreal::read<Address>(parent + offset);
  return names->is_a(value, cls) ? value : 0;
}

std::int64_t piece_location(Address piece) {
  if (!piece)
    return 0;
  const auto rewards = unreal::read<NativeArray>(piece + 0x110);
  if (!rewards.valid(64))
    return 0;
  std::int64_t id = 0;
  for (int i = 0; i < rewards.length; ++i) {
    const auto soft = rewards.data + static_cast<Address>(i) * 40;
    const auto found = shop_assets.find(folded(names->name(
        unreal::read<std::uint32_t>(soft + 16), unreal::read<std::uint32_t>(soft + 20))));
    if (found == shop_assets.end() || !selected_shop.count(found->second))
      continue;
    if (id && id != found->second)
      return 0;
    id = found->second;
  }
  return id;
}

std::int64_t item_location(Address item) {
  return item ? piece_location(child(item, 0x30, "ModularSkaterPiece")) : 0;
}

ShopCategory shop_category(const std::string &asset) {
  if (asset.find("/Rewards/Boards/") != std::string::npos)
    return ShopCategory::boards;
  if (asset.find("/CAS/Tattoos/") != std::string::npos)
    return ShopCategory::tattoos;
  if (asset.find("/CAS/Logos/") != std::string::npos ||
      asset.find("/Rewards/Badges/") != std::string::npos)
    return ShopCategory::logos;
  if (asset.find("/Rewards/ModularPieces/") != std::string::npos)
    return ShopCategory::apparel;
  return ShopCategory::create_a_park;
}

struct ShopCount {
  int checked = 0, available = 0, total = 0;

  void add(bool bought, bool buyable) {
    ++total;
    checked += bought;
    available += !bought && buyable;
  }

  std::wstring label() const {
    return std::to_wstring(checked) + L"/" + std::to_wstring(total) + L" bought | " +
           std::to_wstring(available) + L" available";
  }
};

auto shop_counts(const std::set<std::int64_t> &spotlight_items) {
  std::array<ShopCount, hub_textures.size()> counts{};
  constexpr auto spotlight = static_cast<std::size_t>(ShopCategory::spotlight);
  for (const auto &row : catalog["shop"]) {
    const auto id = row["id"].asInt64();
    if (!selected_shop.count(id))
      continue;
    const auto asset = row["asset"].asString();
    const bool bought = thps12_ap_completed(id);
    const bool unlocked = !thps12_ap_shop_stage_locked(id);
    const auto category = static_cast<std::size_t>(shop_category(asset));
    counts[category].add(bought, unlocked);
    if (spotlight_items.count(id) || asset.find("/Boards/Graphics/Pinnacle/") != std::string::npos)
      counts[spotlight].add(bought, unlocked);
  }
  return counts;
}

void hub_call(Address object, const char *key, void *params) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(hub_functions.at(key)), params);
}

template <std::size_t N>
bool piece_has_category(Address piece, const std::array<std::string_view, N> &categories) {
  constexpr std::string_view prefix = "ModularSkater.DisplayCategories.";
  const auto tags = unreal::read<NativeArray>(piece + 0x90);
  if (!tags.valid(64))
    return false;
  for (int i = 0; i < tags.length; ++i) {
    const auto tag = tags.data + i * 8;
    const auto name =
        names->name(unreal::read<std::uint32_t>(tag), unreal::read<std::uint32_t>(tag + 4));
    if (name.compare(0, prefix.size(), prefix) != 0)
      continue;
    const auto category = std::string_view(name).substr(prefix.size());
    if (std::any_of(categories.begin(), categories.end(), [category](auto root) {
          return category == root ||
                 (category.size() > root.size() && category.substr(0, root.size()) == root &&
                  category[root.size()] == '.');
        }))
      return true;
  }
  return false;
}

void refresh_spotlight(std::chrono::steady_clock::time_point now, Address context) {
  if (!free_engine_memory || now - previous_spotlight < std::chrono::seconds(1))
    return;
  previous_spotlight = now;
  if (!names->is_a(modular_data, "GlobalModularSkaterData"))
    modular_data = names->find(objects, "/Game/Shared/Characters/data/"
                                        "GlobalModularSkaterData.GlobalModularSkaterData");
  if (!names->is_a(modular_data, "GlobalModularSkaterData"))
    return;

  struct Unseen {
    Address context;
    NativeArray pieces;
    int count;
  } unseen{context, {}, 0};

  static_assert(offsetof(Unseen, pieces) == 8 && offsetof(Unseen, count) == 24);
  {
    ShopLockQuery query;
    hub_call(modular_data, "unseen", &unseen);
  }

  struct Release {
    Address data;

    ~Release() {
      if (data)
        free_engine_memory(reinterpret_cast<void *>(data));
    }
  } release{unseen.pieces.data};

  new_spotlight.clear();
  if (!unseen.pieces.valid(8192))
    return;
  constexpr std::array<std::string_view, 12> categories{
      "Board", "BoardGripTape", "BoardLogo", "BoardTrucks", "BoardWear", "Feet.Shoes",
      "Hat",   "Legs",          "Logo",      "Socks",       "Tattoo",    "Torso"};
  for (int i = 0; i < unseen.pieces.length; ++i) {
    const auto piece = unreal::read<Address>(unseen.pieces.data + i * sizeof(Address));
    if (!names->is_a(piece, "ModularSkaterPiece"))
      continue;
    const auto id = piece_location(piece);
    if (id && !new_spotlight.count(id) && piece_has_category(piece, categories))
      new_spotlight.insert(id);
  }
}

void bind_hub_stock() {
  if (!names->is_a(modular_data, "GlobalModularSkaterData"))
    return;
  const auto stock = unreal::read<NativeArray>(modular_data + 0x2f8);
  if (!stock.valid(8192)) {
    cached_stock = {};
    hub_stock.clear();
    return;
  }
  if (stock.data == cached_stock.data && stock.length == cached_stock.length)
    return;
  cached_stock = stock;
  hub_stock.clear();
  constexpr std::array<std::string_view, 4> chase{"Chase.PremiumBoards", "Chase.Board",
                                                  "Chase.Badges", "Chase.Hats"};
  for (int i = 0; i < stock.length; ++i) {
    const auto piece = unreal::read<Address>(stock.data + i * sizeof(Address));
    if (!names->is_a(piece, "ModularSkaterPiece"))
      continue;
    const auto id = piece_location(piece);
    if (!id)
      continue;
    hub_stock.push_back(
        {piece, unreal::object_index(piece), id, piece_has_category(piece, chase)});
  }
}

std::vector<const HubStock *> unlocked_tab_stock() {
  std::vector<const HubStock *> stock;
  for (const auto &entry : hub_stock) {
    if (thps12_ap_completed(entry.id) || thps12_ap_shop_stage_locked(entry.id))
      continue;
    if (names->is_a(entry.piece, "ModularSkaterPiece") &&
        unreal::object_index(entry.piece) == entry.index)
      stock.push_back(&entry);
  }
  return stock;
}

Address create_shop_counter(Address owner, Address anchor, Address source, int size,
                            std::array<float, 4> padding, std::uint8_t horizontal,
                            std::uint8_t vertical, bool outlined = false) {
  if (!anchor || !source)
    return 0;
  Address overlay = 0;
  hub_call(anchor, "parent", &overlay);
  if (!names->is_a(overlay, "Overlay"))
    return 0;
  std::array<std::uint64_t, 11> font{};
  if (!unreal::copy(source + 0x190, font.data(), sizeof font))
    return 0;
  auto *font_data = reinterpret_cast<unsigned char *>(font.data());
  std::memcpy(font_data + 0x48, &size, sizeof size);
  if (outlined) {
    const int outline_size = 2;
    const std::array<float, 4> black{0.f, 0.f, 0.f, 1.f};
    std::memcpy(font_data + 0x10, &outline_size, sizeof outline_size);
    std::memcpy(font_data + 0x20, black.data(), sizeof black);
  }

  struct Spawn {
    Address type, outer, text;
  } spawn{unreal::read<Address>(source + 16), owner, 0};

  hub_call(owner, "spawn", &spawn);
  if (!names->is_a(spawn.text, "TextBlock"))
    return 0;
  hub_call(spawn.text, "font", font.data());
  if (outlined) {
    SlateColor white{1.f, 1.f, 1.f, 1.f};
    hub_call(spawn.text, "color", &white);
  }

  struct Add {
    Address child, slot;
  } add{spawn.text, 0};

  hub_call(overlay, "add", &add);
  if (!names->is_a(add.slot, "OverlaySlot"))
    return 0;
  hub_call(add.slot, "padding", padding.data());
  hub_call(add.slot, "align_x", &horizontal);
  hub_call(add.slot, "align_y", &vertical);
  return spawn.text;
}

bool live_counter(const CounterText &counter) {
  return names->is_a(counter.object, "TextBlock") &&
         unreal::object_index(counter.object) == counter.index;
}

void set_counter(Address owner, CounterText &counter, const std::wstring &label) {
  if (label == counter.label)
    return;
  if (!label.empty()) {
    struct String {
      const wchar_t *data;
      std::int32_t length, capacity;
    };

    const auto length = static_cast<std::int32_t>(label.size() + 1);

    struct Convert {
      String input;
      std::array<std::uint64_t, 3> text{};
    } convert{{label.c_str(), length, length}};

    hub_call(owner, "convert", &convert);
    hub_call(counter.object, "text", convert.text.data());
    unreal::release_text_value(hub_text_property, convert.text.data());
  }
  std::uint8_t visibility = label.empty() ? 1 : 3; // Collapsed or HitTestInvisible
  hub_call(counter.object, "visibility", &visibility);
  counter.label = label;
}

using TagSet = std::set<std::uint64_t>;

struct ShopTabTags {
  TagSet regular, unseen;
};

ShopTabTags shop_tab_tags(Address header) {
  ShopTabTags result;
  const auto sections = unreal::read<NativeArray>(header + 0x90);
  if (!sections.valid(32))
    return result;
  for (int i = 0; i < sections.length; ++i) {
    const auto section = sections.data + i * 96;
    const auto tags = unreal::read<NativeArray>(section + 0x18);
    if (!tags.valid(64))
      continue;
    auto &target = unreal::read<std::uint8_t>(section + 0x48) ? result.unseen : result.regular;
    for (int j = 0; j < tags.length; ++j)
      target.insert(unreal::read<std::uint64_t>(tags.data + j * 8));
  }
  return result;
}

bool matches_tab_tags(Address piece, const TagSet &tags) {
  if (tags.empty())
    return false;
  // FGameplayTagContainer stores the explicit tags followed by their parents
  for (const auto offset : {0x90, 0xa0}) {
    const auto actual = unreal::read<NativeArray>(piece + offset);
    if (!actual.valid(128))
      continue;
    for (int i = 0; i < actual.length; ++i)
      if (tags.count(unreal::read<std::uint64_t>(actual.data + i * 8)))
        return true;
  }
  return false;
}

std::size_t tab_available(const ShopTabTags &tags, const std::vector<const HubStock *> &stock) {
  std::set<std::int64_t> ids;
  for (const auto entry : stock) {
    if (matches_tab_tags(entry->piece, tags.regular) ||
        (new_spotlight.count(entry->id) && matches_tab_tags(entry->piece, tags.unseen)))
      ids.insert(entry->id);
  }
  return ids.size();
}

void update_shop_tabs(Menu &menu, bool active) {
  if (!ui_lookup("shop_tab_ui", tab_functions, previous_tab_lookup))
    return;
  const auto control = child(menu.object, 0x420, "Widget_CustomSkater_TabControl_C");
  const auto header = control ? child(control, 0x2e8, "Widget_CustomSkater_Header_C") : 0;
  const auto buttons = header ? child(header, 0x240, "HorizontalBox") : 0;
  if (!buttons)
    return;
  const auto call_tab = [&](const char *key, void *params) {
    event(reinterpret_cast<void *>(buttons), reinterpret_cast<void *>(tab_functions.at(key)),
          params);
  };
  std::int32_t count = 0;
  call_tab("children", &count);
  if (count < 0 || count > 32)
    return;
  const auto stock = active ? unlocked_tab_stock() : std::vector<const HubStock *>{};
  std::set<Address> current_tabs;
  for (std::int32_t i = 0; i < count; ++i) {
    struct Child {
      std::int32_t index;
      Address button;
    } args{i, 0};

    call_tab("child", &args);
    const auto button = args.button;
    if (!names->is_a(button, "Widget_GenericTabButton_C"))
      continue;
    const auto data = child(button, 0x390, "CustomSkaterChoosePieceHeaderData");
    if (!data)
      continue;
    current_tabs.insert(button);
    const auto index = unreal::object_index(button);
    auto &tab = menu.tabs[button];
    if (tab.index != index)
      tab = {index, {}};
    auto &counter = tab.counter;
    if (!live_counter(counter)) {
      if (!active)
        continue;
      const auto title = child(button, 0x330, "Widget_Alcatraz_TextBox_C");
      const auto source = title ? child(title, 0x2f0, "TextBlock") : 0;
      const auto border = child(button, 0x320, "Widget_PanelBorder_Image_C");
      const auto text = create_shop_counter(button, border, source, 14, {0, 0, 0, 1}, 2, 3);
      if (!text)
        continue;
      counter = {text, unreal::object_index(text), {}};
    }
    const auto label =
        active ? std::to_wstring(tab_available(shop_tab_tags(data), stock)) + L" Available"
               : std::wstring{};
    set_counter(button, counter, label);
  }
  for (auto it = menu.tabs.begin(); it != menu.tabs.end();) {
    if (!current_tabs.count(it->first))
      it = menu.tabs.erase(it);
    else
      ++it;
  }
}

void update_header_counter(HubCard &header, const std::wstring &label) {
  auto &counter = header.counter;
  if (!live_counter(counter)) {
    if (label.empty())
      return;
    const auto title = child(header.object, 0x330, "Widget_Alcatraz_TextBox_C");
    const auto source = title ? child(title, 0x2f0, "TextBlock") : 0;
    // the title's overlay centers the counter below the text without resizing the header
    const auto text =
        create_shop_counter(header.object, title, source, 16, {10, 0, 30, -19}, 2, 3, true);
    if (!text)
      return;
    counter = {text, unreal::object_index(text), {}};
  }
  set_counter(header.object, counter, label);
}

std::wstring shop_header_count() {
  if (!session || !thps12_ap_ready() || selected_shop.empty())
    return {};
  unsigned checked = 0, unlocked = 0;
  for (auto id : selected_shop) {
    checked += thps12_ap_completed(id) != 0;
    unlocked += !thps12_ap_shop_stage_locked(id);
  }
  return std::to_wstring(checked) + L"/" + std::to_wstring(unlocked) + L" (" +
         std::to_wstring(selected_shop.size()) + L")";
}

void update_shop_hub() {
  if (!names ||
      (hub_cards.empty() && menus.empty() && !shop_header.object && !challenge_header.object) ||
      updating_ui)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous_hub < std::chrono::milliseconds(500))
    return;
  previous_hub = now;
  Refresh guard;
  if (!ui_lookup("shop_hub_ui", hub_functions, previous_hub_lookup, &hub_text_property))
    return;
  const auto visible = [](Address object) {
    std::uint8_t result = 0;
    hub_call(object, "visible", &result);
    return result != 0;
  };
  const bool hub_visible = !hub_cards.empty() && names->is_a(hub, hub_class) &&
                           unreal::object_index(hub) == hub_index && visible(hub);
  const auto header_visible = [&](const HubCard &header, const char *cls) {
    return names->is_a(header.object, cls) &&
           unreal::object_index(header.object) == header.index && visible(header.object);
  };
  const auto category = std::find_if(menus.rbegin(), menus.rend(), [&](const auto &menu) {
    return names->is_a(menu.object, "Menu_SkateShopCategory_C") &&
           unreal::object_index(menu.object) == menu.index && visible(menu.object);
  });
  const bool active = session && thps12_ap_ready() && !selected_shop.empty();
  if (names->object_name(world) == "FrontEnd" && header_visible(shop_header, shop_header_class))
    update_header_counter(shop_header, shop_header_count());
  if (header_visible(challenge_header, challenge_header_class))
    update_header_counter(challenge_header,
                          session ? console::challenge_header_count() : std::wstring{});
  if (!hub_visible && category == menus.rend())
    return;
  const auto context = category != menus.rend() ? category->object : hub;
  if (active) {
    refresh_spotlight(now, context);
    bind_hub_stock();
  }
  if (category != menus.rend())
    update_shop_tabs(*category, active);
  if (!hub_visible)
    return;
  auto spotlight_items = new_spotlight;
  for (const auto &entry : hub_stock)
    if (entry.chase)
      spotlight_items.insert(entry.id);
  const auto counts =
      active ? shop_counts(spotlight_items) : std::array<ShopCount, hub_textures.size()>{};
  for (auto it = hub_cards.begin(); it != hub_cards.end();) {
    if (!names->is_a(it->object, hub_card_class) ||
        unreal::object_index(it->object) != it->index) {
      it = hub_cards.erase(it);
      continue;
    }
    auto &card = *it++;
    const auto texture = names->object_name(child(card.object, 0x390, "Texture2D"));
    const auto card_category = std::find(hub_textures.begin(), hub_textures.end(), texture);
    if (card_category == hub_textures.end())
      continue;
    const auto label =
        active ? counts[card_category - hub_textures.begin()].label() : std::wstring{};
    if (!live_counter(card.counter)) {
      if (label.empty())
        continue;
      const auto border = child(card.object, 0x2c8, "Image");
      const auto source = child(card.object, 0x318, "TextBlock");
      const auto text = create_shop_counter(card.object, border, source, 18, {10, 8, 0, 0}, 1, 1);
      if (!text)
        continue;
      card.counter = {text, unreal::object_index(text), {}};
      if (diagnostic)
        diagnostic("shop_hub_counter", texture);
    }
    set_counter(card.object, card.counter, label);
  }
}

std::int64_t focused_location(Address menu) {
  const auto page = child(menu, 0x5b0, "Widget_EditSkater_ChoosePieceTiled_PageTemplate_C");
  if (!page)
    return 0;
  const auto tiled = child(page, 0x2b8, "Widget_CustomSkater_ChoosePieceTiled_C");
  if (!tiled)
    return 0;
  const auto grid = child(tiled, 0x328, "Widget_CustomSkater_ChoosePieceTiled_Grid_C");
  if (!grid)
    return 0;
  return item_location(child(grid, 0x2c0, "ModularPieceTileViewItem"));
}

unsigned reward_color(const Json::Value &scout) {
  return scout["flags"].asUInt() & 1 ? 0xaf80ef : scout["color"].asUInt();
}

unsigned swatch_color(unsigned flags) {
  if (flags & 1)
    return 0x8e32db;
  if (flags & 2)
    return 0x4069c7;
  if (flags & 4)
    return 0xc64d42;
  return 0x00a5b5;
}

void tile_call(Address object, const char *key, void *params) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(tile_functions.at(key)), params);
}

Address create_swatch(Address tile, Address source, Address overlay, bool right = false,
                      bool outline = false) {
  if (!source || !overlay)
    return 0;

  struct Spawn {
    Address type, outer, image;
  } spawn{unreal::read<Address>(source + 16), tile, 0};

  tile_call(tile, "spawn", &spawn);
  if (!names->is_a(spawn.image, "Image"))
    return 0;

  struct Brush {
    Address texture;
    std::uint8_t match_size;
  } brush{swatch_texture, 0};

  tile_call(spawn.image, "brush", &brush);
  const float side = outline ? 13.f : 11.f;
  std::array<float, 2> size{side, side};
  tile_call(spawn.image, "size", size.data());

  struct Add {
    Address child, slot;
  } add{spawn.image, 0};

  tile_call(overlay, "add", &add);
  if (!names->is_a(add.slot, "OverlaySlot"))
    return 0;
  // leave room for the tracking icon at the right edge of challenge tiles
  const float inset = outline ? 5.f : 6.f;
  std::array<float, 4> padding = right ? std::array<float, 4>{0, inset, inset + 20, 0}
                                       : std::array<float, 4>{inset, inset, 0, 0};
  tile_call(add.slot, "padding", padding.data());
  std::uint8_t horizontal = right ? 3 : 1, top = 1;
  tile_call(add.slot, "align_x", &horizontal);
  tile_call(add.slot, "align_y", &top);
  return spawn.image;
}

void hide_native_shop_level(Address tile) {
  if (tile_functions.empty())
    return;
  if (const auto label = child(tile, 0x3d8, "Widget")) {
    std::uint8_t collapsed = 1;
    tile_call(label, "visibility", &collapsed);
  }
}

const Json::Value &shop_preview(std::int64_t id) {
  static std::map<std::int64_t, Json::Value> previews;
  static std::uint64_t revision = 0;
  const auto current = thps12_ap_shop_revision();
  if (current != revision) {
    previews.clear();
    revision = current;
  }
  const auto found = previews.find(id);
  if (found != previews.end())
    return found->second;
  return previews.emplace(id, parse_json(thps12_ap_shop_item(id))).first->second;
}

void update_tile_swatches(bool immediate = false) {
  if (shop_tiles.empty() || updating_ui)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (!immediate && now - previous_tile < std::chrono::milliseconds(100))
    return;
  previous_tile = now;
  Refresh guard;
  if (!ui_lookup("shop_tile_ui", tile_functions, previous_tile_lookup))
    return;
  if (!names->is_a(swatch_texture, "Texture2D"))
    swatch_texture =
        names->find(objects, "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture");
  if (!names->is_a(swatch_texture, "Texture2D"))
    return;
  for (auto it = shop_tiles.begin(); it != shop_tiles.end();) {
    auto &tile = *it;
    if (unreal::object_index(tile.object) != tile.index ||
        !names->is_a(tile.object, tile_class)) {
      it = shop_tiles.erase(it);
      continue;
    }
    ++it;
    const auto id =
        session ? item_location(child(tile.object, 0x598, "ModularPieceTileViewItem")) : 0;
    const bool available = id && thps12_ap_available(id) && !thps12_ap_completed(id);
    if (id && (id != tile.location || available != tile.available)) {
      tile_call(tile.object, "status", nullptr);
      hide_native_shop_level(tile.object);
    }
    tile.location = id;
    tile.available = available;
    const auto &scout = id ? shop_preview(id) : Json::Value::nullSingleton();
    const auto color =
        scout.isObject() && scout["name"].isString() ? swatch_color(scout["flags"].asUInt()) : 0;
    if (tile.swatch && (unreal::object_index(tile.swatch) != tile.swatch_index ||
                        !names->is_a(tile.swatch, "Image"))) {
      tile.swatch = 0;
      tile.color = 0;
    }
    if (color == tile.color)
      continue;
    if (!tile.swatch) {
      tile.swatch = create_swatch(tile.object, child(tile.object, 0x360, "Image"),
                                  child(tile.object, 0x390, "Overlay"));
      if (!tile.swatch)
        continue;
      tile.swatch_index = unreal::object_index(tile.swatch);
    }
    if (color) {
      const auto linear = [color](unsigned shift) {
        const auto channel = ((color >> shift) & 255) / 255.f;
        return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
      };
      std::array<float, 4> tint{linear(16), linear(8), linear(0), 1.f};
      tile_call(tile.swatch, "color", tint.data());
    }
    std::uint8_t visibility = color ? 3 : 1; // HitTestInvisible or Collapsed
    tile_call(tile.swatch, "visibility", &visibility);
    tile.color = color;
  }
}

bool challenge_is_available(Address challenge, const std::set<std::int64_t> &available) {
  const auto binding = challenges.find(challenge);
  return binding != challenges.end() && available.count(binding->second.id) &&
         valid(binding->second, "ChallengeData");
}

bool challenge_list_available(Address array, const std::set<std::int64_t> &available) {
  const auto list = unreal::read<NativeArray>(array);
  if (!list.valid(8192))
    return false;
  for (int i = 0; i < list.length; ++i) {
    if (challenge_is_available(unreal::read<Address>(list.data + i * sizeof(Address)), available))
      return true;
  }
  return false;
}

bool challenge_marker_available(const ChallengeMarker &marker,
                                const std::set<std::int64_t> &available) {
  if (available.empty())
    return false;
  if (marker.kind == ChallengeMarkerKind::tile)
    return challenge_is_available(child(marker.object, 0x3e8, "ChallengeData"), available);
  if (marker.kind == ChallengeMarkerKind::subcategory)
    return challenge_list_available(marker.object + 0x3b8, available);
  const auto subcategories = unreal::read<NativeArray>(marker.object + 0x3e0 + 0x58);
  if (!subcategories.valid(256))
    return false;
  for (int i = 0; i < subcategories.length; ++i) {
    if (challenge_list_available(subcategories.data + i * 0x70 + 0x58, available))
      return true;
  }
  return false;
}

void restore_title(Title &title) {
  if (!title.applied || unreal::object_index(title.object) != title.index ||
      !names->is_a(title.object, "Widget_Alcatraz_TextBox_C")) {
    title.applied = false;
    return;
  }
  const auto text = child(title.object, 0x2f0, "TextBlock");
  if (text) {
    auto original = unreal::read<std::array<std::uint64_t, 3>>(title.object + 0x2f8);
    ui_call(text, "text", original.data());
    auto color = unreal::read<std::uint8_t>(title.object + 0x315);
    ui_call(title.object, "restore_color", &color);
  }
  title.applied = false;
}

void update_ui(bool immediate = false) {
  if (!names || menus.empty() || updating_ui)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (!immediate && now - previous_ui < std::chrono::milliseconds(100))
    return;
  Refresh refresh;
  previous_ui = now;
  if (!ui_lookup("shop_ui", ui_functions, previous_ui_lookup, &text_property))
    return;
  for (auto it = menus.begin(); it != menus.end();) {
    if (unreal::object_index(it->object) != it->index ||
        !names->is_a(it->object, "Menu_SkateShopCategory_C")) {
      it = menus.erase(it);
      continue;
    }
    auto &menu = *it++;
    std::uint8_t visible = 0;
    ui_call(menu.object, "visible", &visible);
    const auto id = session && visible ? focused_location(menu.object) : 0;
    if (!id) {
      for (auto &title : menu.titles)
        restore_title(title);
      menu.label.clear();
      continue;
    }
    const auto preview = child(menu.object, 0x408, "Widget_ItemPreview_C");
    const auto page =
        child(menu.object, 0x5b0, "Widget_EditSkater_ChoosePieceTiled_PageTemplate_C");
    const auto tiled = page ? child(page, 0x2b8, "Widget_CustomSkater_ChoosePieceTiled_C") : 0;
    menu.grid = tiled ? child(tiled, 0x328, "Widget_CustomSkater_ChoosePieceTiled_Grid_C") : 0;
    const std::array<Address, 2> titles{
        preview ? child(preview, 0x320, "Widget_Alcatraz_TextBox_C") : 0,
        tiled ? child(tiled, 0x2e0, "Widget_Alcatraz_TextBox_C") : 0};
    const auto &scout = shop_preview(id);
    std::string label = "AP item (scouting...)";
    unsigned color = 0xffffff;
    if (scout.isObject() && scout["name"].isString()) {
      label = scout["name"].asString();
      color = reward_color(scout);
      if (!scout["local"].asBool())
        label += " (" + scout["player_name"].asString() + ")";
    }
    if (scout.isObject() && scout["locked_stage"].isUInt())
      label = "Shop stage " + std::to_string(scout["locked_stage"].asUInt()) + " locked | " + label;
    auto wide = unreal::wide(label);
    if (wide.empty())
      wide = L"AP item";

    struct String {
      const wchar_t *data;
      std::int32_t length, capacity;
    };

    struct Convert {
      String input;
      std::array<std::uint64_t, 3> value{};
    } convert{{wide.c_str(), static_cast<std::int32_t>(wide.size() + 1),
               static_cast<std::int32_t>(wide.size() + 1)}};

    ui_call(menu.object, "convert", &convert);

    struct Release {
      Address property;
      void *value;

      ~Release() { unreal::release_text_value(property, value); }
    } release{text_property, convert.value.data()};

    SlateColor tint{((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f,
                    (color & 255) / 255.f, 1.f};
    bool applied = false;
    for (std::size_t i = 0; i < titles.size(); ++i) {
      auto &title = menu.titles[i];
      if (title.object != titles[i])
        restore_title(title);
      const auto text = titles[i] ? child(titles[i], 0x2f0, "TextBlock") : 0;
      if (!text)
        continue;
      title.object = titles[i];
      title.index = unreal::object_index(title.object);
      ui_call(text, "text", convert.value.data());
      ui_call(text, "color", &tint);
      const auto ellipsis = child(title.object, 0x2e8, "TextBlock");
      if (ellipsis)
        ui_call(ellipsis, "color", &tint);
      title.applied = applied = true;
    }
    if (!applied)
      continue;
    if (menu.label != label || menu.color != color) {
      menu.label = label;
      menu.color = color;
      if (diagnostic)
        diagnostic("shop_item_label",
                   std::to_string(id) + " " + label + " rgb=" + std::to_string(color));
    }
  }
}

} // namespace

bool detail::loaded_profile(Address context) {
  struct Profile {
    Address context, result;
  } params{context, 0};

  call(context, "profile", &params);
  return names->is_a(params.result, "AlcatrazPlayerProfile") && save_ready &&
         save_ready(reinterpret_cast<void *>(params.result));
}

namespace {
bool needs_creator() {
  return selected_challenges.count(creator_challenge) &&
         thps12_ap_needs_goal_check(creator_challenge) && !candidates.count(creator_challenge);
}

void record_creator() {
  const auto binding = std::find_if(challenges.begin(), challenges.end(), [](const auto &entry) {
    return entry.second.id == creator_challenge;
  });
  if (binding == challenges.end() || !valid(binding->second, "ScriptedChallengeData"))
    return;

  struct Context {
    Address world, result;
  } controller{world, 0}, system{world, 0};

  call(world, "primary_controller", &controller);
  const auto player = unreal::read<Address>(controller.result + 0x220);
  if (!names->is_a(player, "AlcatrazPlayerState"))
    return;
  call(world, "challenge_system", &system);
  if (!names->is_a(system.result, "ChallengeSystem"))
    return;

  struct Complete {
    Address challenge;
    std::uint8_t result;
  } complete{binding->first, 0};

  call(system.result, "complete", &complete);
  if (!complete.result) {
    struct Scripted {
      Address challenge, player;
    } scripted{binding->first, player};

    call(system.result, "complete_scripted", &scripted);
    call(system.result, "complete", &complete);
  }
  if (complete.result)
    candidates.insert(creator_challenge);
}

bool lookup() {
  if (verified)
    return true;
  std::vector<std::string> paths;
  for (const auto &key : profile["commerce_functions"].getMemberNames()) {
    const auto path = profile["commerce_functions"][key].asString();
    paths.push_back(path);
    for (const auto &parm : profile["reflected_contracts"][path]["parameters"].getMemberNames())
      paths.push_back(path + "." + parm);
  }
  const auto found = names->find_many(objects, paths);
  for (const auto &path : paths)
    if (!found.count(path))
      return false;
  for (const auto &key : profile["commerce_functions"].getMemberNames()) {
    const auto path = profile["commerce_functions"][key].asString();
    const auto fn = found.at(path);
    const auto &contract = profile["reflected_contracts"][path];
    if (unreal::read<std::uint16_t>(fn + 0x9e) != contract["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(fn + 0xa0) != contract["return_offset"].asUInt())
      return false;
    for (const auto &parm : contract["parameters"].getMemberNames())
      if (unreal::read<std::uint32_t>(found.at(path + "." + parm) + 0x44) !=
          contract["parameters"][parm].asUInt())
        return false;
    functions[key] = fn;
  }
  verified = true;
  return true;
}

void bind() {
  std::vector<std::string> paths;
  for (const auto &row : catalog["cosmetics"])
    paths.push_back(row["asset"].asString());
  for (const auto &row : catalog["challenges"])
    if (selected_challenges.count(row["id"].asInt64()))
      paths.push_back(row["asset"].asString());
  const auto found = names->find_many(objects, paths);
  cosmetics.clear();
  shops.clear();
  challenges.clear();
  const auto add = [&](const auto &rows, auto &target, const char *cls) {
    for (const auto &row : rows) {
      const auto it = found.find(row["asset"].asString());
      if (it == found.end() || !names->is_a(it->second, cls))
        continue;
      target.emplace(it->second,
                     Binding{row["id"].asInt64(), it->second,
                             unreal::object_index(it->second),
                             row.get("price", 0).asInt(),
                             !row["native_sources"].empty() || !row["native_children"].empty() ||
                                 !row["purchase_category"].asString().empty()});
    }
  };
  add(catalog["cosmetics"], cosmetics, "RewardData");
  add(catalog["shop"], shops, "RewardData");
  add(catalog["challenges"], challenges, "ChallengeData");
}
} // namespace

void initialize(const unreal::Names *lookup_names, Address array, const Json::Value &build,
                Event invoke, Diagnostic trace, SaveReady ready, void (*release)(void *)) {
  names = lookup_names;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = trace;
  save_ready = ready;
  free_engine_memory = release;
  catalog = parse_json(commerce_catalog_json);
  cash_assets.clear();
  for (const auto &row : catalog["cash_rewards"])
    cash_assets.emplace(folded(row["asset"].asString()), row["id"].asInt64());
  shop_assets.clear();
  for (const auto &row : catalog["shop"])
    shop_assets[folded(row["asset"].asString())] = row["id"].asInt64();
  blocked_assets.clear();
  blocked_names.clear();
  for (const auto &reward : catalog["blocked_rewards"]) {
    const auto path = folded(reward["asset"].asString());
    blocked_assets.insert(path);
    blocked_names.insert(path.substr(path.find_last_of('.') + 1));
  }
}

void tick(bool isolated, Address context, bool custom_ready) {
  session = isolated;
  world = context;
  update_cash_ui();
  const bool ready = isolated && thps12_ap_ready() && names;
  const std::string_view current = ready ? thps12_ap_identity() : "";
  if (ready && current != identity) {
    identity = current;
    selected_shop.clear();
    selected_challenges.clear();
    withheld.clear();
    candidates.clear();
    cash_challenges.clear();
    new_spotlight.clear();
    previous_spotlight = {};
    cached_stock = {};
    hub_stock.clear();
    for (const auto &row : catalog["shop"])
      if (thps12_ap_has_location(row["id"].asInt64())) {
        selected_shop.insert(row["id"].asInt64());
        withheld.insert(row["reward"].asInt64());
      }
    for (const auto &row : catalog["challenges"])
      if (!row.isMember("shop_spend") && thps12_ap_tracks_progress(row["id"].asInt64())) {
        const auto id = row["id"].asInt64();
        selected_challenges.insert(id);
        if (thps12_ap_has_location(id)) {
          for (const auto &reward : row["rewards"])
            withheld.insert(reward.asInt64());
          if (thps12_ap_shop_cash() >= 0)
            for (const auto &reward : row["cash_rewards"])
              cash_challenges[id].insert(reward.asInt64());
        }
      }
    previous = {};
  }
  static std::uint64_t preview_revision = 0;
  const auto revision = thps12_ap_shop_revision();
  const bool changed = revision != preview_revision;
  preview_revision = revision;
  update_ui(changed);
  update_tile_swatches(changed);
  if (changed)
    previous_hub = {};
  update_shop_hub();
  if (!ready)
    return;
  // retry in small batches until unblocked
  unsigned recorded = 0;
  bool advanced = true;
  while (advanced && recorded < 8) {
    advanced = false;
    for (auto it = candidates.begin(); it != candidates.end() && recorded < 8;) {
      if ((thps12_ap_completed(*it) || !thps12_ap_has_location(*it)) &&
          !thps12_ap_needs_goal_check(*it))
        it = candidates.erase(it);
      else if (thps12_ap_complete(*it)) {
        it = candidates.erase(it);
        advanced = true;
        ++recorded;
      } else
        ++it;
    }
  }
  if (selected_shop.empty() && selected_challenges.empty() &&
      std::none_of(catalog["cosmetics"].begin(), catalog["cosmetics"].end(),
                   [](const auto &r) { return thps12_ap_owns(r["id"].asInt64()) != 0; }))
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous < std::chrono::seconds(2))
    return;
  previous = now;
  if (!lookup())
    return;
  if (bound_world != world || cosmetics.empty() || challenges.size() < selected_challenges.size() ||
      std::any_of(cosmetics.begin(), cosmetics.end(),
                  [](const auto &entry) { return !valid(entry.second, "RewardData"); })) {
    bind();
    bound_world = world;
  }
  if (!loaded_profile(world))
    return;
  if (custom_ready && needs_creator() && names->object_name(world) == "FrontEnd")
    record_creator();
  int delivered = 0;
  std::set<std::int64_t> starter_rewards;
  if (!custom_ready)
    for (std::uint8_t i = 0; i < 64; ++i) {
      const auto reward = thps12_ap_starter_reward(i);
      if (!reward)
        break;
      starter_rewards.insert(reward);
    }
  for (const auto &[address, binding] : cosmetics) {
    const bool starter_reward = starter_rewards.count(binding.id) != 0;
    if (delivered >= 8 && !starter_reward)
      continue;
    if (!thps12_ap_owns(binding.id) || !valid(binding, "RewardData"))
      continue;

    struct Awarded {
      Address context;
      std::uint8_t result;
    } owned{world, 0};

    call(address, "awarded", &owned);
    if (owned.result)
      continue;
    const auto price = unreal::read<int>(address + 0x124);
    if (price < 0 || price > 1000000 || !unreal::set_reward_price(address, 0))
      continue;

    struct Delivery {
      Address object;
      int price;

      ~Delivery() {
        delivering = false;
        delivery_reward = 0;
        unreal::set_reward_price(object, price);
      }
    } delivery{address, price};

    delivering = true;
    delivery_reward = address;

    struct GrantParams {
      Address context;
      std::uint8_t result;
    } grant_params{world, 2};

    call(address, "grant", &grant_params);
    if (!grant_params.result && diagnostic)
      diagnostic("cosmetic_delivered", std::to_string(binding.id));
    if (!starter_reward && ++delivered >= 8 && starter_rewards.empty())
      break;
  }
}

bool starter_rewards_ready(Address context) {
  if (!thps12_ap_starter_reward(0))
    return true;
  if (!session || context != world || !functions.count("awarded"))
    return false;
  for (std::uint8_t i = 0; i < 64; ++i) {
    const auto reward = thps12_ap_starter_reward(i);
    if (!reward)
      break;
    const auto found =
        std::find_if(cosmetics.begin(), cosmetics.end(),
                     [reward](const auto &entry) { return entry.second.id == reward; });
    if (found == cosmetics.end() || !thps12_ap_owns(reward) || !valid(found->second, "RewardData"))
      return false;

    struct Awarded {
      Address context;
      std::uint8_t result;
    } owned{context, 0};

    call(found->first, "awarded", &owned);
    if (!owned.result)
      return false;
  }
  return true;
}

bool override_cash_refresh(Address object, Address function) {
  if (!session || updating_ui || !function || function != refresh_cash_text ||
      !names->is_a(object, cash_widget_class) || unreal::is_template(object))
    return false;
  const auto balance = thps12_ap_shop_cash();
  if (balance < 0)
    return false;
  // vanilla cash refresh animates toward the career's current cash
  // which can differ from the AP wallet
  Refresh guard;
  set_ap_cash(track_cash_widget(object), balance);
  return true;
}

void observe(Address object, Address function) {
  if (!names || updating_ui)
    return;
  const auto cls = session ? names->object_name(unreal::read<Address>(object + 16)) : std::string{};
  if (cls == challenge_tile_class || cls == challenge_category_class ||
      cls == challenge_subcategory_class) {
    if (unreal::is_template(object))
      return;
    const auto index = unreal::object_index(object);
    const auto found = challenge_markers.find(object);
    if (found == challenge_markers.end() || found->second.index != index) {
      const auto kind = cls == challenge_tile_class       ? ChallengeMarkerKind::tile
                        : cls == challenge_category_class ? ChallengeMarkerKind::category
                                                          : ChallengeMarkerKind::subcategory;
      challenge_markers.insert_or_assign(object, ChallengeMarker{object, index, kind});
    }
    return;
  }
  if (cls == hub_class || cls == hub_card_class || cls == shop_header_class ||
      cls == challenge_header_class) {
    if (unreal::is_template(object))
      return;
    const auto index = unreal::object_index(object);
    if (cls == hub_class) {
      hub = object;
      hub_index = index;
    } else if (cls == shop_header_class || cls == challenge_header_class) {
      auto &header = cls == shop_header_class ? shop_header : challenge_header;
      if (header.object != object || header.index != index)
        header = {object, index, {}};
    } else if (std::none_of(hub_cards.begin(), hub_cards.end(), [object, index](const auto &card) {
                 return card.object == object && card.index == index;
               }))
      hub_cards.push_back({object, index, {}});
    return;
  }
  if (cls == tile_class && !unreal::is_template(object)) {
    const auto index = unreal::object_index(object);
    const auto tile =
        std::find_if(shop_tiles.begin(), shop_tiles.end(), [object, index](const auto &tile) {
          return tile.object == object && tile.index == index;
        });
    if (tile == shop_tiles.end()) {
      if (shop_view(object)) {
        shop_tiles.push_back({object, index});
        previous_tile = {};
      }
    } else if (thps12_ap_ready() && names->object_name(function) == "UpdateStatusVisuals") {
      const auto id = item_location(child(object, 0x598, "ModularPieceTileViewItem"));
      if (id)
        hide_native_shop_level(object);
      if (id != tile->location)
        previous_tile = {};
    }
  }
  if (cls == cash_widget_class && !unreal::is_template(object)) {
    track_cash_widget(object);
    return;
  }
  if (names->is_a(object, "Menu_SkateShopCategory_C") && !unreal::is_template(object)) {
    const auto index = unreal::object_index(object);
    if (menus.size() < 16 &&
        std::none_of(menus.begin(), menus.end(), [object, index](const auto &menu) {
          return menu.object == object && menu.index == index;
        }))
      menus.push_back({object, index});
  }
  if (!session || !function || std::none_of(menus.begin(), menus.end(), [object](const auto &menu) {
        return menu.object == object || menu.grid == object ||
               std::any_of(menu.titles.begin(), menu.titles.end(),
                           [object](const auto &title) { return title.object == object; });
      }))
    return;
  const auto method = names->object_name(function);
  // selection writes must be replaced before Slate paints, not on the next tick
  if (method == "SetLastSelectedItem" || method == "UpdateItemDisplay" || method == "SetText" ||
      method == "UpdateColor")
    update_ui(true);
}

void update_challenge_markers(const Json::Value &snapshot) {
  if (!names || updating_ui || challenge_markers.empty())
    return;
  const bool active = session && snapshot["ready"].asBool();
  const auto now = std::chrono::steady_clock::now();
  Refresh guard;
  if (!ui_lookup("challenge_marker_ui", challenge_marker_functions,
                 previous_challenge_marker_lookup) ||
      !ui_lookup("shop_tile_ui", tile_functions, previous_tile_lookup))
    return;
  if (!names->is_a(swatch_texture, "Texture2D"))
    swatch_texture =
        names->find(objects, "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture");
  if (!names->is_a(swatch_texture, "Texture2D"))
    return;
  std::set<std::int64_t> available;
  if (active)
    for (const auto &row : snapshot["locations"]) {
      if (row["kind"].asString() == "challenge" && row["in_logic"].asBool() &&
          !row["checked"].asBool() && !row["pending"].asBool())
        available.insert(row["id"].asInt64());
    }
  for (auto it = challenge_markers.begin(); it != challenge_markers.end();) {
    auto &marker = it->second;
    if (!names->is_a(marker.object, "Widget") ||
        unreal::object_index(marker.object) != marker.index) {
      it = challenge_markers.erase(it);
      continue;
    }
    ++it;
    const auto show = challenge_marker_available(marker, available);
    for (auto &layer : marker.layers)
      if (layer.image && (!names->is_a(layer.image, "Image") ||
                          unreal::object_index(layer.image) != layer.index))
        layer = {};
    if (show && (!marker.layers.front().image || !marker.layers.back().image)) {
      const auto source = child(marker.object,
                                marker.kind == ChallengeMarkerKind::tile       ? 0x308
                                : marker.kind == ChallengeMarkerKind::category ? 0x2d8
                                                                               : 0x2e0,
                                "Image");
      auto overlay =
          marker.kind == ChallengeMarkerKind::tile ? child(marker.object, 0x348, "Overlay") : 0;
      if (marker.kind != ChallengeMarkerKind::tile) {
        auto widget = source;
        for (int depth = 0; widget && widget != marker.object && depth < 16; ++depth) {
          Address parent = 0;
          event(reinterpret_cast<void *>(widget),
                reinterpret_cast<void *>(challenge_marker_functions.at("parent")), &parent);
          if (!parent || parent == widget)
            break;
          if (names->is_a(parent, "Overlay"))
            overlay = parent;
          widget = parent;
        }
      }
      const bool tile = marker.kind == ChallengeMarkerKind::tile;
      if (!names->is_a(overlay, "Overlay"))
        continue;
      for (auto &layer : marker.layers) {
        if (layer.image)
          continue;
        const bool outline = &layer == &marker.layers.front();
        layer.image = create_swatch(marker.object, source, overlay, tile, outline);
        if (!layer.image)
          break;
        layer.index = unreal::object_index(layer.image);
        float angle = 45.f;
        event(reinterpret_cast<void *>(layer.image),
              reinterpret_cast<void *>(challenge_marker_functions.at("angle")), &angle);
        const float color = outline ? 0.f : 1.f;
        std::array<float, 4> tint{color, color, color, 1.f};
        tile_call(layer.image, "color", tint.data());
        std::uint8_t collapsed = 1;
        tile_call(layer.image, "visibility", &collapsed);
      }
    }
    const bool visible = show && marker.layers.back().image;
    for (auto &layer : marker.layers) {
      if (!layer.image || layer.shown == visible)
        continue;
      std::uint8_t visibility = visible ? 3 : 1;
      tile_call(layer.image, "visibility", &visibility);
      layer.shown = visible;
    }
  }
}

} // namespace thps12::commerce
