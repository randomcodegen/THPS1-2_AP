#include "thps12/options.hpp"
#include "thps12/console.hpp"
#include <algorithm>
#include <array>
#include <chrono>

namespace thps12::options {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0;
Address front_class = 0, pause_class = 0, menu_class = 0, list_function = 0, reset_function = 0;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
std::map<std::string, Address> bindings;
std::chrono::steady_clock::time_point previous_lookup{};

struct Weak {
  Address object = 0;
  std::int32_t index = -1;
  Weak() = default;

  explicit Weak(Address value) : object(value), index(unreal::object_index(value)) {}

  bool live() const {
    return object && unreal::object_index(object) == index &&
           names->is_a(object, "Widget");
  }
};

struct Parent {
  Weak menu, button;
  bool pause;
};

std::vector<Parent> parents;
Weak menu;
std::array<Weak, 2> checkboxes;
std::array<bool, 2> displayed{};
bool title_dirty = true;
std::array<std::uint64_t, 3> cached_text{};

Address function(const char *key) {
  return bindings[profile["options_menu"]["functions"][key].asString()];
}

Address cls(const char *key) {
  return bindings[profile["options_menu"]["classes"][key].asString()];
}

void call(Address object, const char *key, void *params = nullptr) {
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(function(key)), params);
}

bool lookup() {
  if (!bindings.empty())
    return true;
  const auto now = std::chrono::steady_clock::now();
  if (now - previous_lookup < std::chrono::seconds(2))
    return false;
  previous_lookup = now;
  const auto &config = profile["options_menu"];
  if (config.empty())
    return false;
  std::vector<std::string> paths;
  for (const auto &key : config["classes"].getMemberNames())
    paths.push_back(config["classes"][key].asString());
  for (const auto &path : config["properties"].getMemberNames())
    paths.push_back(path);
  for (const auto &key : config["functions"].getMemberNames()) {
    const auto path = config["functions"][key].asString();
    paths.push_back(path);
    for (const auto &name : profile["reflected_contracts"][path]["parameters"].getMemberNames())
      paths.push_back(path + "." + name);
  }
  auto found = names->find_many(objects, paths);
  for (const auto &path : paths)
    if (!found[path])
      return false;
  for (const auto &key : config["classes"].getMemberNames())
    if (!names->is_a(found[config["classes"][key].asString()], "Class"))
      return false;
  for (const auto &path : config["properties"].getMemberNames()) {
    const auto property = found[path];
    const auto &expected = config["properties"][path];
    if (names->object_name(unreal::read<Address>(property + 16)) != expected["class"].asString() ||
        unreal::read<std::uint32_t>(property + 0x44) != expected["offset"].asUInt() ||
        unreal::read<std::int32_t>(property + 0x34) != expected["size"].asInt())
      return false;
    if (expected.isMember("bool_layout"))
      for (unsigned i = 0; i < 4; ++i)
        if (unreal::read<std::uint8_t>(property + 0x70 + i) != expected["bool_layout"][i].asUInt())
          return false;
  }
  for (const auto &key : config["functions"].getMemberNames()) {
    const auto path = config["functions"][key].asString();
    const auto object = found[path];
    const auto &expected = profile["reflected_contracts"][path];
    if (!expected.isObject() ||
        unreal::read<std::uint16_t>(object + 0x9e) != expected["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(object + 0xa0) != expected["return_offset"].asUInt() ||
        (expected.isMember("script_size") &&
         unreal::read<std::uint32_t>(object + 0x60) != expected["script_size"].asUInt()))
      return false;
    for (const auto &name : expected["parameters"].getMemberNames())
      if (unreal::read<std::uint32_t>(found[path + "." + name] + 0x44) !=
          expected["parameters"][name].asUInt())
        return false;
  }
  bindings = std::move(found);
  front_class = cls("front");
  pause_class = cls("pause");
  menu_class = cls("menu");
  list_function = function("list");
  reset_function = function("reset");
  return true;
}

bool visible(Address widget) {
  std::uint8_t result = 0;
  call(widget, "visible", &result);
  return result != 0;
}

Address create(Address owner, const char *type) {
  Address player = 0;
  call(owner, "player", &player);

  struct Create {
    Address context, type, player, result;
  } params{owner, cls(type), player, 0};

  call(owner, "create", &params);
  return names->is_a(params.result, "Widget") ? params.result : 0;
}

void label(Address object, const char *key, const std::wstring &value) {
  struct String {
    const wchar_t *data;
    std::int32_t length, capacity;
  };

  struct Convert {
    String string;
    std::array<std::uint64_t, 3> text;
  } params{{value.c_str(), static_cast<std::int32_t>(value.size() + 1),
            static_cast<std::int32_t>(value.size() + 1)},
           cached_text};

  static_assert(sizeof(Convert) == 40);
  call(object, "convert", &params);
  cached_text = params.text;
  call(object, key, cached_text.data());
}

void remember_menu(Address object) {
  if (menu.object == object && menu.live())
    return;
  menu = Weak(object);
  checkboxes = {};
  title_dirty = true;
}

void add_button(Parent &parent) {
  const auto panel = unreal::read<Address>(parent.menu.object + (parent.pause ? 0x428 : 0x400));
  if (!names->is_a(panel, "VerticalBox"))
    return;
  if (!parent.button.live()) {
    const auto source = unreal::read<Address>(parent.menu.object + (parent.pause ? 0x408 : 0x428));
    if (!names->is_a(source, "Widget_MainMenuButton_C"))
      return;
    const auto button = create(parent.menu.object, "button");
    if (!button || !unreal::set_widget_object(button, L"MenuToLoad", cls("menu"), 0x3b0))
      return;
    if (!unreal::set_widget_bool(button, L"ShowBacking",
                                 unreal::read<std::uint8_t>(source + 0x428) != 0, 0x428))
      return;
    parent.button = Weak(button);
    auto style = unreal::read<std::uint8_t>(source + 0x418);
    call(button, "button_style", &style);
    label(button, "button_text", L"Archipelago");
  }
  Address owner = 0;
  call(parent.button.object, "parent", &owner);
  if (owner != panel) {
    struct Add {
      Address child, result;
    } params{parent.button.object, 0};

    call(panel, "add_button", &params);
    if (params.result) {
      call(parent.button.object, "present");
      if (diagnostic)
        diagnostic("ap_options_button", parent.pause ? "Pause Options" : "Main-menu Options");
    }
  }
}

void update_menu() {
  if (!menu.live() || !visible(menu.object))
    return;
  const auto panel = unreal::read<Address>(menu.object + 0x408);
  const auto header = unreal::read<Address>(menu.object + 0x410);
  if (!names->is_a(panel, "ScrollBox") || !names->is_a(header, "Widget_OptionsMenu_Layout_C"))
    return;
  if (title_dirty) {
    label(header, "menu_text", L"Archipelago");
    title_dirty = false;
  }
  bool added = false;
  for (unsigned i = 0; i < checkboxes.size(); ++i) {
    if (!checkboxes[i].live()) {
      const auto row = create(menu.object, "row");
      if (!row)
        continue;
      label(row, "row_text", i ? L"VV Symbol Markers" : L"Stat Point Markers");

      struct Control {
        Address type, result;
      } control{cls("checkbox"), 0};

      call(row, "control", &control);
      if (!names->is_a(control.result, "Widget_Checkbox_Generic_C"))
        continue;
      const auto checked = static_cast<std::uint8_t>(console::marker_enabled(i != 0));
      auto status = checked;
      call(control.result, "checked", &status);

      struct Add {
        Address child, result;
      } params{row, 0};

      call(panel, "add_row", &params);
      if (!params.result)
        continue;
      checkboxes[i] = Weak(control.result);
      displayed[i] = checked != 0;
      added = true;
    } else {
      const bool checked = unreal::read<std::uint8_t>(checkboxes[i].object + 0x2d0) != 0;
      const bool saved = console::marker_enabled(i != 0);
      if (checked != displayed[i]) {
        console::set_marker_enabled(i != 0, checked);
        displayed[i] = checked;
      } else if (saved != displayed[i]) {
        auto status = static_cast<std::uint8_t>(saved);
        call(checkboxes[i].object, "checked", &status);
        displayed[i] = saved;
      }
    }
  }
  if (added)
    call(menu.object, "focus");
}
} // namespace

void initialize(const unreal::Names *lookup, Address array, const Json::Value &build, Event invoke,
                Diagnostic trace) {
  names = lookup;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = trace;
}

void observe(Address object, Address function) {
  const auto type_class = unreal::read<Address>(object + 16);
  if (!bindings.empty() && type_class != front_class && type_class != pause_class &&
      type_class != menu_class)
    return;
  if (!names || !names->is_a(object, "Widget") ||
      names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return;
  const auto type = names->object_name(unreal::read<Address>(object + 16));
  if (type == "Menu_Options_Base_C") {
    remember_menu(object);
    if (names->object_name(function) == "Show")
      title_dirty = true;
  } else if (type == "Menu_FrontEnd_Options_C" || type == "Menu_Pause_Options_C") {
    if (std::none_of(parents.begin(), parents.end(), [object](const auto &parent) {
          return parent.menu.object == object && parent.menu.live();
        }))
      parents.push_back({Weak(object), Weak(), type == "Menu_Pause_Options_C"});
  }
}

bool block_list(Address object, Address function) {
  if (!bindings.empty() && function != list_function && function != reset_function)
    return false;
  const auto name = names ? names->object_name(function) : std::string{};
  if (name != "CreateListWidgets" && name != "ResetToDefaults")
    return false;
  if (!names || !names->is_a(object, "Widget") ||
      names->object_name(unreal::read<Address>(object + 16)) != "Menu_Options_Base_C" ||
      names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return false;
  const auto &expected = profile["reflected_contracts"][names->path(function)];
  if (!expected.isObject() || expected["parms_size"].asUInt() != 0 ||
      unreal::read<std::uint16_t>(function + 0x9e) != 0 ||
      unreal::read<std::uint16_t>(function + 0xa0) != expected["return_offset"].asUInt() ||
      unreal::read<std::uint32_t>(function + 0x60) != expected["script_size"].asUInt())
    return false;
  remember_menu(object);
  if (name == "CreateListWidgets" && lookup() && !unreal::read<Address>(object + 0x420)) {
    // the inherited focus routine reads MenuData.InitialFocusIndex also for custom lists
    struct Spawn {
      Address type, outer, result;
    } params{cls("data"), object, 0};

    call(object, "spawn", &params);
    if (names->is_a(params.result, "OptionsMenuData"))
      unreal::set_widget_object(object, L"MenuData", params.result, 0x420);
  }
  if (name == "ResetToDefaults") {
    console::set_marker_enabled(false, false);
    console::set_marker_enabled(true, false);
  }
  return true;
}

void tick() {
  if (!lookup())
    return;
  parents.erase(std::remove_if(parents.begin(), parents.end(),
                               [](const auto &parent) { return !parent.menu.live(); }),
                parents.end());
  if (parents.empty() && !menu.live())
    return;
  for (auto &parent : parents)
    if (visible(parent.menu.object))
      add_button(parent);
  update_menu();
}
} // namespace thps12::options
