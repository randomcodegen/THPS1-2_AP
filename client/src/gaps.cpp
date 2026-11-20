#include "thps12/gaps.hpp"
#include "thps12/markers.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <utility>

namespace thps12::gaps {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0, menu = 0;
std::int32_t menu_index = -1;
Json::Value profile;
std::map<std::string, std::map<std::string, std::vector<const Json::Value *>>> gap_bindings;

struct Progress {
  bool in_logic, checked, pending, goal_pending;
};

bool ready = false;
std::map<std::int64_t, Progress> gap_progress;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
Address visible_fn = 0, parent_fn = 0, text_fn = 0, convert_fn = 0, scroll_fn = 0;
Address set_visibility_fn = 0, get_visibility_fn = 0, color_fn = 0, enabled_fn = 0;
Address bounds_fn = 0, project_fn = 0, line_fn = 0;
Address trace_fn = 0, get_material_fn = 0, set_material_fn = 0, num_materials_fn = 0;
Address create_material_fn = 0, get_vector_fn = 0, set_vector_fn = 0;
Address geometry_fn = 0, size_fn = 0, viewport_fn = 0;
std::string world, selected_asset, selected_name;
bool automatic = false, all_highlights = false, checked_preview = false;
std::vector<std::string> all_targets;
Address active_world = 0;
std::int32_t active_world_index = -1;
bool shortcut_down = false, shortcut_fired = false;
std::uint64_t shortcut_start = 0;
bool properties_valid = false;
std::atomic<bool> menu_visible{false};
std::atomic<bool> shortcut_enabled{false};
std::atomic<WORD> pad_latch{0};

struct Row {
  Address object;
  std::int32_t index;
  std::string name, label;
  bool collapsed = false;
  std::uint8_t previous = 0;
  std::string times;
  bool colored = false, was_enabled = false;
  std::array<std::uint8_t, 3> colors{};
};

Row columns{};

struct Vector {
  float x, y, z;
};

struct Bounds {
  Address component;
  Vector origin, extent;
  float radius;
};

struct Marker {
  Address object;
  std::int32_t index;
  std::string path;
  bool target;
  Vector point;
};

struct Tint {
  Address object;
  std::int32_t index;
  std::string path;
  int slot;
  Address previous, applied;
  std::int32_t previous_index;
};

std::vector<Row> rows;
std::vector<Marker> markers;
std::vector<Tint> tints;

struct ObjectRef {
  Address object;
  std::int32_t index;
  std::string path;
};

struct ParameterSource {
  ObjectRef object;
  std::uint64_t name;
  std::uint8_t association;
};

struct MaterialParameters {
  ObjectRef parent;
  std::vector<ParameterSource> sources;
  std::vector<std::array<std::uint32_t, 2>> values;
  std::vector<Address> expressions;
};

std::map<Address, MaterialParameters> material_parameters;
std::map<std::string, ObjectRef> scene_objects;
std::vector<ObjectRef> scene_actors;

struct GuideWork {
  double restore_ms = 0, index_ms = 0, material_ms = 0;
  unsigned scans = 0, probes = 0;
} guide_work;

double milliseconds(std::chrono::steady_clock::time_point begin) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
      .count();
}

struct Rect {
  float left, top, right, bottom;
  Address row;
  std::int32_t index;
};

std::mutex mouse_mutex;
std::vector<Rect> mouse_rows;
std::size_t cursor = 0;
std::size_t reported_rows = 257;
std::array<std::uint64_t, 3> text_cache{};
std::chrono::steady_clock::time_point last_lookup{};

using unreal::live;
using unreal::valid;

ObjectRef reference(Address object) {
  return {object, unreal::object_index(object), names->path(object)};
}

bool current(const ObjectRef &object) {
  return valid(object.object, object.index) && names->path(object.object) == object.path;
}

void clear_scene() {
  scene_objects.clear();
  scene_actors.clear();
  material_parameters.clear();
}

std::string label(Address text) {
  const auto data = unreal::read<Address>(text);

  struct String {
    Address data;
    std::int32_t length, capacity;
  };

  const auto value = unreal::read<String>(data + 0x28);
  if (!data || value.length < 2 || value.length > value.capacity || value.capacity > 4096)
    return {};
  std::wstring wide(static_cast<std::size_t>(value.length), L'\0');
  if (!unreal::copy(value.data, wide.data(), wide.size() * sizeof(wchar_t)) || wide.back())
    return {};
  wide.pop_back();
  return unreal::utf8(wide);
}

bool visible(Address object) {
  if (!live(object))
    return false;
  std::uint8_t value = 0;
  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(visible_fn), &value);
  return value == 1;
}

Address function(const char *path, std::map<std::string, Address> &resolved) {
  const auto object = resolved[path];
  const auto &expected = profile["reflected_contracts"][path];
  if (!object || !expected.isObject() ||
      unreal::read<std::uint16_t>(object + 0x9e) != expected["parms_size"].asUInt() ||
      unreal::read<std::uint16_t>(object + 0xa0) != expected["return_offset"].asUInt())
    return 0;
  for (const auto &name : expected["parameters"].getMemberNames()) {
    const auto property = resolved[std::string(path) + "." + name];
    if (!property ||
        unreal::read<std::uint32_t>(property + 0x44) != expected["parameters"][name].asUInt())
      return 0;
  }
  return object;
}

bool lookup() {
  if (properties_valid && visible_fn && parent_fn && text_fn && convert_fn && scroll_fn &&
      bounds_fn && project_fn && line_fn && trace_fn && get_material_fn && set_material_fn &&
      num_materials_fn && create_material_fn && get_vector_fn && set_vector_fn && geometry_fn &&
      size_fn && viewport_fn && set_visibility_fn && get_visibility_fn && color_fn && enabled_fn)
    return true;
  const auto now = std::chrono::steady_clock::now();
  if (now - last_lookup < std::chrono::seconds(2))
    return false;
  last_lookup = now;
  const std::pair<const char *, Address *> targets[] = {
      {"/Script/UMG.Widget.IsVisible", &visible_fn},
      {"/Script/UMG.Widget.GetParent", &parent_fn},
      {"/Script/UMG.Widget.SetVisibility", &set_visibility_fn},
      {"/Script/UMG.Widget.GetVisibility", &get_visibility_fn},
      {"/Script/UMG.Widget.SetIsEnabled", &enabled_fn},
      {"/Game/UI/Widgets/Shared/TextStyles/"
       "Widget_Alcatraz_TextBox.Widget_Alcatraz_TextBox_C.SetColor",
       &color_fn},
      {"/Script/UMG.TextBlock.SetText", &text_fn},
      {"/Script/Engine.KismetTextLibrary.Conv_StringToText", &convert_fn},
      {"/Script/UMG.ScrollBox.ScrollWidgetIntoView", &scroll_fn},
      {"/Script/Engine.KismetSystemLibrary.GetComponentBounds", &bounds_fn},
      {"/Script/Engine.Canvas.K2_Project", &project_fn},
      {"/Script/Engine.Canvas.K2_DrawLine", &line_fn},
      {"/Script/Engine.KismetSystemLibrary.LineTraceSingle", &trace_fn},
      {"/Script/Engine.PrimitiveComponent.GetMaterial", &get_material_fn},
      {"/Script/Engine.PrimitiveComponent.SetMaterial", &set_material_fn},
      {"/Script/Engine.PrimitiveComponent.GetNumMaterials", &num_materials_fn},
      {"/Script/Engine.KismetMaterialLibrary.CreateDynamicMaterialInstance", &create_material_fn},
      {"/Script/Engine.MaterialInstanceDynamic.K2_GetVectorParameterValue", &get_vector_fn},
      {"/Script/Engine.MaterialInstanceDynamic.SetVectorParameterValue", &set_vector_fn},
      {"/Script/UMG.Widget.GetCachedGeometry", &geometry_fn},
      {"/Script/UMG.SlateBlueprintLibrary.GetLocalSize", &size_fn},
      {"/Script/UMG.SlateBlueprintLibrary.LocalToViewport", &viewport_fn}};
  std::vector<std::string> paths = profile["gap_ui_properties"].getMemberNames();
  for (const auto &target : targets) {
    paths.emplace_back(target.first);
    for (const auto &parameter :
         profile["reflected_contracts"][target.first]["parameters"].getMemberNames())
      paths.push_back(std::string(target.first) + "." + parameter);
  }
  auto resolved = names->find_many(objects, paths);
  properties_valid = !profile["gap_ui_properties"].empty();
  for (const auto &path : profile["gap_ui_properties"].getMemberNames()) {
    const auto property = resolved[path];
    const auto &expected = profile["gap_ui_properties"][path];
    properties_valid &=
        property && unreal::read<std::uint32_t>(property + 0x44) == expected["offset"].asUInt() &&
        unreal::read<std::int32_t>(property + 0x34) == expected["size"].asInt();
    if (expected.isMember("bool_layout")) {
      std::array<std::uint8_t, 4> layout{};
      properties_valid &= property && unreal::copy(property + 0x70, layout.data(), layout.size());
      for (Json::ArrayIndex i = 0; i < layout.size(); ++i)
        properties_valid &= layout[i] == expected["bool_layout"][i].asUInt();
    }
  }
  for (const auto &target : targets)
    *target.second = function(target.first, resolved);
  return properties_valid && visible_fn && parent_fn && text_fn && convert_fn && scroll_fn &&
         bounds_fn && project_fn && line_fn && trace_fn && get_material_fn && set_material_fn &&
         num_materials_fn && create_material_fn && get_vector_fn && set_vector_fn && geometry_fn &&
         size_fn && viewport_fn && set_visibility_fn && get_visibility_fn && color_fn && enabled_fn;
}

Rect rectangle(Address widget) {
  struct Size {
    std::array<std::uint8_t, 56> geometry;
    float x, y;
  } size{};

  struct Viewport {
    Address context;
    std::array<std::uint8_t, 56> geometry;
    float x, y, pixel_x, pixel_y, viewport_x, viewport_y;
  } point{};

  static_assert(sizeof(Size) == 64 && sizeof(Viewport) == 88);
  if (!live(widget) || !visible(widget))
    return {};
  event(reinterpret_cast<void *>(widget), reinterpret_cast<void *>(geometry_fn),
        size.geometry.data());
  event(reinterpret_cast<void *>(widget), reinterpret_cast<void *>(size_fn), &size);
  if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x <= 0 || size.y <= 0)
    return {};
  point.context = widget;
  point.geometry = size.geometry;
  event(reinterpret_cast<void *>(widget), reinterpret_cast<void *>(viewport_fn), &point);
  Rect result{point.pixel_x, point.pixel_y, 0, 0, widget, unreal::object_index(widget)};
  point.x = size.x;
  point.y = size.y;
  event(reinterpret_cast<void *>(widget), reinterpret_cast<void *>(viewport_fn), &point);
  result.right = point.pixel_x;
  result.bottom = point.pixel_y;
  if (!std::isfinite(result.left) || !std::isfinite(result.top) || !std::isfinite(result.right) ||
      !std::isfinite(result.bottom))
    return {};
  return result;
}

bool contains(const Rect &rect, int x, int y) {
  return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

Address material(Address object, int slot) {
  struct Parameters {
    int slot;
    int padding;
    Address value;
  } parameters{slot, 0, 0};

  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(get_material_fn), &parameters);
  return parameters.value;
}

void set_material(Address object, int slot, Address value) {
  struct Parameters {
    int slot;
    int padding;
    Address value;
  } parameters{slot, 0, value};

  event(reinterpret_cast<void *>(object), reinterpret_cast<void *>(set_material_fn), &parameters);
}

void clear_markers() {
  for (const auto &tint : tints)
    if (valid(tint.object, tint.index) && names->path(tint.object) == tint.path &&
        valid(tint.previous, tint.previous_index) &&
        material(tint.object, tint.slot) == tint.applied)
      set_material(tint.object, tint.slot, tint.previous);
  tints.clear();
  markers.clear();
}

bool finite(const Vector &point) {
  return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}

bool bounds_valid(const Bounds &bounds) {
  return finite(bounds.origin) && finite(bounds.extent) && bounds.extent.x >= 0 &&
         bounds.extent.y >= 0 && bounds.extent.z >= 0 &&
         bounds.extent.x + bounds.extent.y + bounds.extent.z >= 1;
}

Address tinted_material(Address owner, Address original) {
  Address parent = original;
  std::array<Address, 16> seen{};
  std::vector<std::array<std::uint32_t, 2>> parameters;
  for (std::size_t depth = 0; depth < seen.size() && live(parent); ++depth) {
    if (std::find(seen.begin(), seen.begin() + depth, parent) != seen.begin() + depth)
      return 0;
    seen[depth] = parent;
    const auto cls = names->object_name(unreal::read<Address>(parent + 0x10));
    if (cls == "Material") {
      struct Array {
        Address data;
        std::int32_t length, capacity;
      };

      const auto array = unreal::read<Array>(parent + 0x198);
      if (array.length < 0 || array.length > array.capacity || array.capacity > 4096)
        return 0;
      std::vector<Address> expressions(static_cast<std::size_t>(array.length));
      if (!expressions.empty() &&
          !unreal::copy(array.data, expressions.data(), expressions.size() * sizeof(Address)))
        return 0;
      if (const auto cached = material_parameters.find(parent);
          cached != material_parameters.end()) {
        const auto &stored = cached->second;
        if (current(stored.parent) && expressions == stored.expressions &&
            std::all_of(stored.sources.begin(), stored.sources.end(), [](const auto &source) {
              return current(source.object) &&
                     names->object_name(unreal::read<Address>(source.object.object + 0x10)) ==
                         "MaterialExpressionVectorParameter" &&
                     unreal::read<std::uint64_t>(source.object.object + 0x40) == source.name &&
                     unreal::read<std::uint8_t>(source.object.object + 0x68) == source.association;
            })) {
          parameters = stored.values;
          break;
        }
      }
      MaterialParameters stored{reference(parent), {}, {}, expressions};
      for (auto expression : expressions) {
        if (!live(expression) || unreal::read<Address>(expression + 0x20) != parent ||
            names->object_name(unreal::read<Address>(expression + 0x10)) !=
                "MaterialExpressionVectorParameter")
          continue;
        stored.sources.push_back({reference(expression),
                                  unreal::read<std::uint64_t>(expression + 0x40),
                                  unreal::read<std::uint8_t>(expression + 0x68)});
        if (stored.sources.back().association)
          continue;
        std::array<std::uint32_t, 2> parameter{};
        if (!unreal::copy(expression + 0x40, parameter.data(), sizeof parameter))
          continue;
        const auto name = names->name(parameter[0]);
        const bool metal = names->path(parent) ==
                           "/Game/Environments/THPS1/Warehouse/Materials/masters/"
                           "M_warehouse_metal_master.M_warehouse_metal_master";
        const bool architecture = names->path(parent) ==
                                  "/Game/Environments/Shared/Materials/master/"
                                  "M_arch_master.M_arch_master";
        const bool simple = names->path(parent) == "/Game/Environments/Shared/Materials/master/"
                                                   "M_simple_props_master.M_simple_props_master";
        if ((name == "Albedo Tint" && parameter[1] == 0) ||
            (simple && name == "AlbedoTint" && parameter[1] == 0) ||
            (architecture && parameter[1] == 0 &&
             (name == "Mat A Color Tint" || name == "Mat B Color Tint" ||
              name == "Mat C Color Tint")) ||
            (metal && ((name == "Rust Albedo Tint" && parameter[1] == 0) ||
                       (name == "Param" && (parameter[1] == 0 || parameter[1] == 2)))))
          parameters.push_back(parameter);
      }
      stored.values = parameters;
      material_parameters[parent] = std::move(stored);
      break;
    }
    if (cls != "MaterialInstanceConstant" && cls != "MaterialInstanceDynamic")
      return 0;
    parent = unreal::read<Address>(parent + 0x90);
  }
  if (parameters.empty())
    return 0;

  struct Create {
    Address context, parent;
    std::uint64_t name;
    Address result;
  } create{owner, original, 0, 0};

  event(reinterpret_cast<void *>(owner), reinterpret_cast<void *>(create_material_fn), &create);
  if (!live(create.result) ||
      names->object_name(unreal::read<Address>(create.result + 0x10)) !=
          "MaterialInstanceDynamic" ||
      unreal::read<Address>(create.result + 0x90) != original)
    return 0;

  struct VectorParameter {
    std::array<std::uint32_t, 2> name;
    std::array<float, 4> value;
  };

  std::vector<VectorParameter> values;
  for (const auto &parameter : parameters) {
    VectorParameter value{parameter, {}};
    event(reinterpret_cast<void *>(create.result), reinterpret_cast<void *>(get_vector_fn), &value);
    if (std::any_of(value.value.begin(), value.value.end(),
                    [](float component) { return !std::isfinite(component); }))
      return 0;
    values.push_back(value);
  }
  for (auto &value : values) {
    const float brightness = std::max(0.f, value.value[0] * 0.2126f + value.value[1] * 0.7152f +
                                               value.value[2] * 0.0722f);
    const std::array<float, 3> color{0.3f, 0.75f, 1.5f};
    for (std::size_t i = 0; i < color.size(); ++i)
      value.value[i] = brightness * color[i];
    event(reinterpret_cast<void *>(create.result), reinterpret_cast<void *>(set_vector_fn), &value);
  }
  return create.result;
}

Address traced_surface(const std::array<std::uint8_t, 240> &trace) {
  std::int32_t index = -1, serial = 0;
  std::memcpy(&index, trace.data() + 0x3c + 112, 4);
  std::memcpy(&serial, trace.data() + 0x3c + 116, 4);
  const auto count = unreal::read<std::int32_t>(objects + 20);
  if (index < 0 || index >= count || count > 2000000 || serial <= 0)
    return 0;
  const auto chunks = unreal::read<Address>(objects);
  const auto chunk = unreal::read<Address>(chunks + static_cast<Address>(index / 65536) * 8);
  const auto item = chunk + static_cast<Address>(index % 65536) * 24;
  const auto surface = unreal::read<Address>(item);
  return unreal::read<std::int32_t>(item + 16) == serial &&
                 !(unreal::read<std::uint32_t>(item + 8) & 0x30200000) && valid(surface, index)
             ? surface
             : 0;
}

void tint_surface(Address actor, Address surface, const Bounds &bounds, bool exact = false) {
  const auto index = unreal::object_index(surface);
  if (valid(surface, index) &&
      names->object_name(unreal::read<Address>(surface + 0x10)) == "StaticMeshComponent" &&
      names->path(surface).rfind(world.substr(0, world.find_last_of('/') + 1), 0) == 0 &&
      names->path(surface).find(".PersistentLevel.") != std::string::npos &&
      names->object_name(unreal::read<Address>(unreal::read<Address>(surface + 0x20) + 0x10))
              .rfind("BP_Gap_", 0) != 0 &&
      std::none_of(tints.begin(), tints.end(),
                   [surface](const auto &tint) { return tint.object == surface; })) {
    Bounds physical{surface, {}, {}, 0};
    event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(bounds_fn), &physical);
    int slots = 0;
    event(reinterpret_cast<void *>(surface), reinterpret_cast<void *>(num_materials_fn), &slots);
    if (bounds_valid(physical) &&
        physical.extent.x <= (exact ? 3000.f : std::max(1000.f, bounds.extent.x * 3)) &&
        physical.extent.y <= (exact ? 3000.f : std::max(1000.f, bounds.extent.y * 3)) &&
        slots > 0 && slots <= 32) {
      for (int slot = 0; slot < slots; ++slot) {
        const auto previous = material(surface, slot);
        if (!live(previous))
          continue;
        const auto material_begin = std::chrono::steady_clock::now();
        const auto applied = tinted_material(surface, previous);
        guide_work.material_ms += milliseconds(material_begin);
        if (!applied)
          continue;
        tints.push_back({surface, index, names->path(surface), slot, previous, applied,
                         unreal::object_index(previous)});
        set_material(surface, slot, applied);
      }
      if (diagnostic && !tints.empty() && tints.back().object == surface)
        diagnostic("gap_tint", names->path(surface));
    }
  }
}

void add_marker(Address actor, Address component, bool target, Vector offset = {}) {
  Bounds bounds{component, {}, {}, 0};
  event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(bounds_fn), &bounds);
  if (!bounds_valid(bounds))
    return;
  if (!finite(offset))
    return;
  Vector point{bounds.origin.x + offset.x, bounds.origin.y + offset.y,
               bounds.origin.z - bounds.extent.z + 60 + offset.z};
  const float first_top = point.z + 600,
              last_top = std::max(first_top, bounds.origin.z + bounds.extent.z + 60);
  Address surface = 0;
  unsigned probes = 0;
  // probe low to high so buried triggers find the skating surface before overhead geometry.
  // only search at most sixteen 6m bands. extends only for confirmed taller areas.
  for (unsigned band = 0; band < 16; ++band) {
    const float top = std::min(first_top + 600 * band, last_top);
    const Vector start{point.x, point.y, top}, end{point.x, point.y, top - 900};
    std::array<std::uint8_t, 240> trace{};
    std::memcpy(trace.data(), &actor, 8);
    std::memcpy(trace.data() + 8, &start, 12);
    std::memcpy(trace.data() + 20, &end, 12);
    trace[0x21] = 1;
    trace[0xc4] = 1;
    surface = 0;
    std::array<Address, 8> ignored{};
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(ignored.size()); ++i) {
      struct Array {
        Address data;
        std::int32_t length, capacity;
      } ignore{reinterpret_cast<Address>(ignored.data()), i,
               static_cast<std::int32_t>(ignored.size())};

      std::memcpy(trace.data() + 40, &ignore, sizeof ignore);
      ++probes;
      event(reinterpret_cast<void *>(actor), reinterpret_cast<void *>(trace_fn), trace.data());
      if (trace[0xec] != 1 || !(trace[0x3c] & 1))
        break;
      surface = traced_surface(trace);
      const auto path = names->path(surface);
      if (!surface || (path.find("_Graffiti.") == std::string::npos &&
                       path.find("_Geo_Decorators.") == std::string::npos &&
                       path.find(".SM_Decal_") == std::string::npos))
        break;
      ignored[i] = unreal::read<Address>(surface + 0x20);
      surface = 0;
      trace[0xec] = 0;
      if (!live(ignored[i]))
        break;
    }
    if (trace[0xec] == 1 && (trace[0x3c] & 1)) {
      Vector impact{};
      std::memcpy(&impact, trace.data() + 0x3c + 28, sizeof impact);
      if (finite(impact)) {
        point = {impact.x, impact.y, impact.z + 60};
        if (surface)
          tint_surface(actor, surface, bounds);
        break;
      }
    }
    if (top >= last_top)
      break;
  }
  guide_work.probes += probes;
  if (diagnostic)
    diagnostic("gap_marker", std::string(target ? "end: " : "start: ") + names->path(component) +
                                 " | point: " + std::to_string(point.x) + "," +
                                 std::to_string(point.y) + "," + std::to_string(point.z) +
                                 " | surface: " + (surface ? names->path(surface) : "none") +
                                 " | probes: " + std::to_string(probes));
  markers.push_back({component, unreal::object_index(component), names->path(component),
                     target, point});
}

void index_bindings() {
  gap_bindings.clear();
  for (const auto &gap : std::as_const(profile)["gaps"])
    gap_bindings[gap["world"].asString()][gap["name"].asString()].push_back(&gap);
}

const std::vector<const Json::Value *> *bindings(const std::string &name) {
  const auto park = gap_bindings.find(world);
  if (park == gap_bindings.end())
    return nullptr;
  const auto found = park->second.find(name);
  return found == park->second.end() ? nullptr : &found->second;
}

const Json::Value *binding(const std::string &name) {
  const auto matches = bindings(name);
  // The gap checklist exposes names only.
  // At least one Skate heaven gap shares the exact same name
  return matches && matches->size() == 1 ? matches->front() : nullptr;
}

const Progress *progress(const Json::Value &gap) {
  const auto found = gap_progress.find(gap["location"].asInt64());
  return found == gap_progress.end() ? nullptr : &found->second;
}

bool in_logic(const Json::Value &gap, bool include_checked = false) {
  const auto location = progress(gap);
  return location && location->in_logic && !location->pending &&
         (include_checked || !location->checked || location->goal_pending);
}

bool listed(const Row &row) {
  const auto matches = bindings(row.name);
  return matches && std::any_of(matches->begin(), matches->end(), [](const Json::Value *gap) {
           const auto location = progress(*gap);
           return location && location->in_logic;
         });
}

void filter_row(Row &row, bool show) {
  if (!valid(row.object, row.index) || !set_visibility_fn || !get_visibility_fn)
    return;
  std::uint8_t visibility = 255;
  event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(get_visibility_fn),
        &visibility);
  if (visibility > 4)
    return;
  if (!show) {
    if (!row.collapsed || visibility != 1)
      row.previous = visibility;
    row.collapsed = true;
    if (visibility != 1) {
      std::uint8_t collapsed = 1;
      event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(set_visibility_fn),
            &collapsed);
    }
  } else if (row.collapsed) {
    if (visibility == 1)
      event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(set_visibility_fn),
            &row.previous);
    row.collapsed = false;
  }
}

bool rebuild_markers(std::vector<std::string> paths) {
  const auto begin = std::chrono::steady_clock::now();
  const auto target_count = paths.size();
  guide_work = {};
  clear_markers();
  guide_work.restore_ms = milliseconds(begin);
  const auto finish = [&](bool result) {
    if (diagnostic)
      diagnostic("gap_profile", "targets: " + std::to_string(target_count) +
                                    " | total_ms: " + std::to_string(milliseconds(begin)) +
                                    " | restore_ms: " + std::to_string(guide_work.restore_ms) +
                                    " | index_ms: " + std::to_string(guide_work.index_ms) +
                                    " | material_ms: " + std::to_string(guide_work.material_ms) +
                                    " | registry_scans: " + std::to_string(guide_work.scans) +
                                    " | probes: " + std::to_string(guide_work.probes));
    return result;
  };
  if (paths.empty())
    return finish(false);
  const auto assets = paths;
  auto required = assets;
  std::vector<std::string> levels;
  for (const auto &park : profile["parks"])
    if (park["world"].asString() == world)
      for (const auto &level : park["gap_levels"])
        levels.push_back(level.asString());
  paths.insert(paths.end(), levels.begin(), levels.end());
  std::map<std::string, std::string> explicit_tints;
  std::map<std::string, Json::Value> explicit_markers;
  for (const auto &gap : profile["gaps"])
    if (gap["world"].asString() == world &&
        std::find(assets.begin(), assets.end(), gap["asset"].asString()) != assets.end()) {
      for (const auto &component : gap["tint_components"]) {
        explicit_tints[component.asString()] = gap["asset"].asString();
        paths.push_back(component.asString());
        required.push_back(component.asString());
      }
      if (gap["marker_components"].isArray() && gap["marker_components"].size() == 2) {
        explicit_markers[gap["asset"].asString()] = gap;
        for (const auto &component : gap["marker_components"])
          if (!component.isNull()) {
            paths.push_back(component.asString());
            required.push_back(component.asString());
          }
      }
    }
  for (const auto &cls : profile["gap_geometry_properties"].getMemberNames())
    for (const auto &path : profile["gap_geometry_properties"][cls].getMemberNames())
      paths.push_back(path);
  const auto index_begin = std::chrono::steady_clock::now();
  const bool cached =
      !scene_objects.empty() &&
      std::all_of(scene_objects.begin(), scene_objects.end(),
                  [](const auto &entry) { return current(entry.second); }) &&
      std::all_of(scene_actors.begin(), scene_actors.end(), current) &&
      std::all_of(required.begin(), required.end(),
                  [](const auto &path) { return scene_objects.count(path) != 0; }) &&
      std::all_of(assets.begin(), assets.end(), [](const auto &asset) {
        const auto found = scene_objects.find(asset);
        return found != scene_objects.end() &&
               std::any_of(scene_actors.begin(), scene_actors.end(), [&](const auto &actor) {
                 return unreal::read<Address>(actor.object + 0x260) == found->second.object;
               });
      });
  if (!cached) {
    scene_objects.clear();
    scene_actors.clear();
    // resolve the whole park once so a newly selected gap does not scan every UObject again
    for (const auto &gap : profile["gaps"])
      if (gap["world"].asString() == world) {
        paths.push_back(gap["asset"].asString());
        for (const auto &component : gap["tint_components"])
          paths.push_back(component.asString());
        for (const auto &component : gap["marker_components"])
          if (!component.isNull())
            paths.push_back(component.asString());
      }
    ++guide_work.scans;
    for (const auto &[path, object] : names->find_many(objects, paths))
      if (live(object))
        scene_objects[path] = reference(object);
    for (const auto &path : levels)
      if (const auto found = scene_objects.find(path); found != scene_objects.end()) {
        ++guide_work.scans;
        for (auto actor : names->children(objects, found->second.object)) {
          const auto cls = names->object_name(unreal::read<Address>(actor + 0x10));
          if (live(actor) && (cls == "BP_Gap_Double_C" || cls == "BP_Gap_DoubleMesh_C" ||
                              cls == "BP_Gap_Single_C"))
            scene_actors.push_back(reference(actor));
        }
      }
  }
  guide_work.index_ms = milliseconds(index_begin);
  std::map<std::string, Address> resolved;
  for (const auto &[path, object] : scene_objects)
    resolved[path] = object.object;
  std::set<Address> data;
  std::set<std::pair<Address, bool>> anchored_endpoints;
  for (const auto &asset : assets) {
    const auto object = resolved[asset];
    if (live(object) && names->object_name(unreal::read<Address>(object + 0x10)) == "GapData")
      data.insert(object);
  }
  for (const auto &route : scene_actors) {
    const auto actor = route.object;
    const auto cls = names->object_name(unreal::read<Address>(actor + 0x10));
    if (!live(actor) ||
        (cls != "BP_Gap_Double_C" && cls != "BP_Gap_DoubleMesh_C" && cls != "BP_Gap_Single_C") ||
        !data.count(unreal::read<Address>(actor + 0x260)))
      continue;
    const auto &geometry = profile["gap_geometry_properties"][cls];
    bool geometry_valid = !geometry.empty();
    for (const auto &path : geometry.getMemberNames()) {
      const auto property = resolved[path];
      geometry_valid &=
          property &&
          unreal::read<std::uint32_t>(property + 0x44) == geometry[path]["offset"].asUInt() &&
          unreal::read<std::int32_t>(property + 0x34) == geometry[path]["size"].asInt();
    }
    if (!geometry_valid)
      continue;
    const bool mesh_gap = cls == "BP_Gap_DoubleMesh_C";
    const std::array<std::size_t, 2> offsets = mesh_gap ? std::array<std::size_t, 2>{0x220, 0x228}
                                               : cls == "BP_Gap_Double_C"
                                                   ? std::array<std::size_t, 2>{0x2f0, 0x2e8}
                                                   : std::array<std::size_t, 2>{0x2d8, 0};
    for (std::size_t i = 0; i < offsets.size(); ++i) {
      if (!offsets[i])
        continue;
      const auto component = unreal::read<Address>(actor + offsets[i]);
      if (!live(component) || unreal::read<Address>(component + 0x20) != actor ||
          names->object_name(unreal::read<Address>(component + 0x10)) !=
              (mesh_gap ? "ProceduralMeshComponent" : "StaticMeshComponent"))
        continue;
      const auto anchor = explicit_markers.find(names->path(unreal::read<Address>(actor + 0x260)));
      if (anchor == explicit_markers.end() ||
          anchor->second["marker_components"][static_cast<Json::ArrayIndex>(i)].isNull())
        add_marker(actor, component, i == 1);
      else {
        if (!anchored_endpoints.emplace(unreal::read<Address>(actor + 0x260), i == 1).second)
          continue;
        // wide detector planes can have their midpoint outside the playable area
        const auto physical =
            resolved[anchor->second["marker_components"][static_cast<Json::ArrayIndex>(i)]
                         .asString()];
        const auto owner = unreal::read<Address>(physical + 0x20);
        const auto path = names->path(physical);
        if (!live(physical) || !live(owner) ||
            names->object_name(unreal::read<Address>(physical + 0x10)) != "StaticMeshComponent" ||
            path.rfind(world.substr(0, world.find_last_of('/') + 1), 0) != 0 ||
            path.find(".PersistentLevel.") == std::string::npos ||
            names->object_name(unreal::read<Address>(owner + 0x10)).rfind("BP_Gap_", 0) == 0)
          continue;
        Vector offset{};
        const auto &placement = anchor->second["marker_offsets"];
        if (!placement.isNull()) {
          if (!placement.isArray() || placement.size() != 2)
            continue;
          const auto &value = placement[static_cast<Json::ArrayIndex>(i)];
          if (!value.isArray() || value.size() != 3 ||
              !std::all_of(value.begin(), value.end(),
                           [](const auto &axis) { return axis.isNumeric(); }))
            continue;
          offset = {value[0].asFloat(), value[1].asFloat(), value[2].asFloat()};
          if (!finite(offset) || std::abs(offset.x) > 1000 || std::abs(offset.y) > 1000 ||
              std::abs(offset.z) > 1000)
            continue;
        }
        add_marker(owner, physical, i == 1, offset);
        tint_surface(owner, physical, {}, true);
        if (i == 1 && anchor->second["obstacle_marker"].asBool()) {
          Bounds obstacle{physical, {}, {}, 0};
          event(reinterpret_cast<void *>(owner), reinterpret_cast<void *>(bounds_fn), &obstacle);
          if (bounds_valid(obstacle)) {
            const Vector point{obstacle.origin.x, obstacle.origin.y,
                               obstacle.origin.z + obstacle.extent.z + 60};
            markers.push_back(
                {physical, unreal::object_index(physical), path, false, point});
            if (diagnostic)
              diagnostic("gap_obstacle_marker", path + " | point: " + std::to_string(point.x) +
                                                    "," + std::to_string(point.y) + "," +
                                                    std::to_string(point.z));
          }
        }
      }
    }
  }
  // off-surface trigger planes need verified mesh bindings
  for (const auto &[path, asset] : explicit_tints)
    if (data.count(resolved[asset])) {
      const auto component = resolved[path];
      const auto owner = unreal::read<Address>(component + 0x20);
      if (live(owner))
        tint_surface(owner, component, {}, true);
    }
  return finish(!data.empty());
}

void refresh_rows();

void highlight(const Json::Value *gap) {
  const auto asset = gap ? (*gap)["asset"].asString() : std::string{};
  checked_preview = gap && !in_logic(*gap) && in_logic(*gap, true);
  if (!all_highlights && asset == selected_asset) {
    refresh_rows();
    return;
  }
  all_highlights = false;
  all_targets.clear();
  selected_asset = asset;
  selected_name = gap ? (*gap)["name"].asString() : std::string{};
  if (!rebuild_markers(gap ? std::vector<std::string>{asset} : std::vector<std::string>{})) {
    selected_asset.clear();
    selected_name.clear();
    checked_preview = false;
  }
  refresh_rows();
  if (diagnostic)
    diagnostic("gap_highlight", selected_name + " | endpoints: " + std::to_string(markers.size()) +
                                    " | tint slots: " + std::to_string(tints.size()));
}

void refresh_all() {
  std::vector<std::string> targets;
  for (const auto &gap : profile["gaps"])
    if (gap["world"].asString() == world && in_logic(gap))
      targets.push_back(gap["asset"].asString());
  if (targets == all_targets)
    return;
  all_targets = std::move(targets);
  rebuild_markers(all_targets);
  refresh_rows();
}

void toggle_all() {
  const bool enabled = !all_highlights;
  highlight(nullptr);
  automatic = false;
  all_highlights = enabled;
  if (enabled)
    refresh_all();
  refresh_rows();
  if (diagnostic)
    diagnostic("gap_all", enabled ? "Enabled" : "Disabled");
}

void row_text(Row &row, const std::string &value, bool times = false) {
  auto &cached = times ? row.times : row.label;
  if (cached == value || !text_fn || !convert_fn)
    return;
  const auto wrapper = unreal::read<Address>(row.object + (times ? 0x2d8 : 0x2c8)),
             text = unreal::read<Address>(wrapper + 0x2f0);
  if (!live(wrapper) || !live(text))
    return;
  const auto wide = unreal::wide(value);
  if (wide.empty())
    return;
  const auto length = static_cast<std::int32_t>(wide.size());

  struct Convert {
    const wchar_t *data;
    std::int32_t length, capacity;
    std::array<std::uint64_t, 3> text;
  } convert{wide.c_str(), length + 1, length + 1, text_cache};

  static_assert(sizeof(Convert) == 40);
  event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(convert_fn), &convert);
  text_cache = convert.text;
  event(reinterpret_cast<void *>(text), reinterpret_cast<void *>(text_fn), text_cache.data());
  cached = value;
}

void row_style(Row &row, int color) {
  if (!color_fn || !enabled_fn || (color < 0 && !row.colored))
    return;
  const std::array<Address, 3> widgets{unreal::read<Address>(row.object + 0x2c8),
                                       unreal::read<Address>(row.object + 0x2d0),
                                       unreal::read<Address>(row.object + 0x2d8)};
  if (std::any_of(widgets.begin(), widgets.end(), [](Address widget) { return !live(widget); }))
    return;
  if (!row.colored) {
    row.was_enabled = (unreal::read<std::uint8_t>(row.object + 0xb4) & 4) != 0;
    for (std::size_t i = 0; i < widgets.size(); ++i)
      row.colors[i] = unreal::read<std::uint8_t>(widgets[i] + 0x315);
  }
  std::uint8_t enabled = color < 0 ? row.was_enabled : color == 3;
  if (((unreal::read<std::uint8_t>(row.object + 0xb4) & 4) != 0) != (enabled != 0))
    event(reinterpret_cast<void *>(row.object), reinterpret_cast<void *>(enabled_fn), &enabled);
  for (std::size_t i = 0; i < widgets.size(); ++i) {
    auto value = color < 0 ? row.colors[i] : static_cast<std::uint8_t>(color);
    if (unreal::read<std::uint8_t>(widgets[i] + 0x315) != value)
      event(reinterpret_cast<void *>(widgets[i]), reinterpret_cast<void *>(color_fn), &value);
  }
  row.colored = color >= 0;
}

void restore_row(Row &row) {
  row_style(row, -1);
  filter_row(row, true);
  if (!row.label.empty())
    row_text(row, row.name);
  if (!row.times.empty())
    row_text(row, label(row.object + 0x320), true);
}

std::string check_status(const Json::Value *gap) {
  if (!gap)
    return "Ambiguous";
  const auto location = progress(*gap);
  if (!location)
    return "Not in seed";
  if (location->checked)
    return "Checked";
  return location->pending ? "Pending" : "Unchecked";
}

void refresh_rows() {
  for (std::size_t i = 0; i < rows.size(); ++i) {
    auto &row = rows[i];
    if (!valid(row.object, row.index))
      continue;
    const auto gap = binding(row.name);
    const bool active =
        !row.collapsed && gap &&
        (all_highlights ? in_logic(*gap) : (*gap)["asset"].asString() == selected_asset);
    row_text(row, std::string(i == cursor && !row.collapsed ? "> " : "") + (active ? "* " : "") +
                      row.name);
    if (!row.collapsed && listed(row)) {
      const auto status = check_status(gap);
      row_text(row, status, true);
      if (gap)
        row_style(row, status == "Checked" || status == "Pending" ? 3 : 4);
    }
  }
}

void choose_next(bool advance = false) {
  auto start = cursor;
  if (advance)
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const auto gap = binding(rows[i].name);
      if (gap && (*gap)["asset"].asString() == selected_asset) {
        start = (i + 1) % rows.size();
        break;
      }
    }
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const auto next = (start + i) % rows.size();
    const auto gap = binding(rows[next].name);
    if (gap && in_logic(*gap)) {
      cursor = next;
      highlight(gap);
      return;
    }
  }
  const auto &gaps = profile["gaps"];
  Json::ArrayIndex first = 0;
  if (advance)
    for (Json::ArrayIndex i = 0; i < gaps.size(); ++i)
      if (gaps[i]["asset"].asString() == selected_asset) {
        first = (i + 1) % gaps.size();
        break;
      }
  for (Json::ArrayIndex i = 0; i < gaps.size(); ++i) {
    const auto &gap = gaps[(first + i) % gaps.size()];
    if (gap["world"].asString() == world && in_logic(gap)) {
      highlight(&gap);
      return;
    }
  }
  highlight(nullptr);
}
} // namespace

void initialize(const unreal::Names *lookup_names, Address array, const Json::Value &build,
                Event invoke, Diagnostic report) {
  names = lookup_names;
  objects = array;
  profile = build;
  index_bindings();
  event = invoke;
  diagnostic = report;
  checked_preview = false;
  clear_scene();
}

void observe(Address object, Address function_ptr) {
  const auto cls = names->object_name(unreal::read<Address>(object + 0x10));
  if (cls != "Menu_Gap_Checklist_C" && cls != "Widget_Gap_Checklist_Item_C")
    return;
  if (names->path(object).rfind("/Engine/Transient.", 0) != 0)
    return;
  if (cls == "Menu_Gap_Checklist_C") {
    if (names->object_name(function_ptr) == "Destruct") {
      if (menu == object)
        menu = 0;
      return;
    }
    menu = object;
    menu_index = unreal::object_index(object);
  } else if (cls == "Widget_Gap_Checklist_Item_C") {
    const auto name = label(object + 0x308);
    if (name.empty())
      return;
    if (rows.size() < 256 && std::none_of(rows.begin(), rows.end(), [object](const auto &row) {
          return row.object == object;
        }))
      rows.push_back({object, unreal::object_index(object), name, {}});
  }
}

void update_progress(const Json::Value &snapshot) {
  gap_progress.clear();
  ready = snapshot["ready"].asBool();
  if (!ready)
    return;
  for (const auto &row : snapshot["locations"])
    if (row["kind"].asString() == "gap")
      gap_progress.emplace(row["id"].asInt64(),
                           Progress{row["available"].asBool() && row["in_logic"].asBool(),
                                    row["checked"].asBool(), row["pending"].asBool(),
                                    row["goal_pending"].asBool()});
}

void tick(bool isolated, const std::string &current_world, Address world_object) {
  {
    std::lock_guard<std::mutex> lock(mouse_mutex);
    mouse_rows.clear();
  }
  const auto world_index = unreal::object_index(world_object);
  if (current_world != world || world_object != active_world || world_index != active_world_index) {
    active_world = world_object;
    active_world_index = world_index;
    cancel_shortcut();
    all_targets.clear();
    clear_scene();
    shortcut_enabled.store(false);
    for (auto &row : rows)
      if (valid(row.object, row.index))
        restore_row(row);
    if (valid(columns.object, columns.index))
      restore_row(columns);
    columns = {};
    clear_markers();
    rows.clear();
    selected_asset.clear();
    selected_name.clear();
    checked_preview = false;
    cursor = 0;
    world = current_world;
  }
  if (!isolated || !lookup()) {
    shortcut_enabled.store(false);
    cancel_shortcut();
    all_targets.clear();
    clear_scene();
    menu_visible.store(false);
    clear_markers();
    selected_asset.clear();
    selected_name.clear();
    checked_preview = false;
    for (auto &row : rows)
      if (valid(row.object, row.index))
        restore_row(row);
    if (valid(columns.object, columns.index))
      restore_row(columns);
    return;
  }
  shortcut_enabled.store(
      ready && std::any_of(profile["parks"].begin(), profile["parks"].end(),
                           [](const auto &park) { return park["world"].asString() == world; }));
  const bool shown = valid(menu, menu_index) && visible(menu);
  menu_visible.store(shown);
  if (!ready) {
    cancel_shortcut();
    all_targets.clear();
    clear_markers();
    clear_scene();
    selected_asset.clear();
    selected_name.clear();
    checked_preview = false;
  }
  if (all_highlights && shortcut_enabled.load())
    refresh_all();
  const auto selected = binding(selected_name);
  if (selected && in_logic(*selected))
    checked_preview = false;
  if (!all_highlights && (!selected || !in_logic(*selected, !automatic && checked_preview))) {
    if (automatic)
      choose_next();
    else if (!selected_asset.empty())
      highlight(nullptr);
  }
  if (!shown)
    return;
  const auto header = unreal::read<Address>(menu + 0x3f8);
  if (live(header) &&
      names->object_name(unreal::read<Address>(header + 0x10)) == "Widget_Gap_Checklist_Item_C") {
    const auto index = unreal::object_index(header);
    if (header != columns.object || index != columns.index) {
      if (valid(columns.object, columns.index))
        restore_row(columns);
      columns = {header, index, label(header + 0x308), {}};
    }
    row_text(columns, "AP Check", true);
  }
  const auto wrapper = unreal::read<Address>(menu + 0x400),
             scroll = unreal::read<Address>(wrapper + 0x2c0);
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [scroll](auto &row) {
                              if (!valid(row.object, row.index))
                                return true;
                              Address parent = 0;
                              event(reinterpret_cast<void *>(row.object),
                                    reinterpret_cast<void *>(parent_fn), &parent);
                              if (live(scroll) && parent == scroll)
                                return false;
                              restore_row(row);
                              return true;
                            }),
             rows.end());
  for (auto &row : rows) {
    filter_row(row, listed(row));
    if (row.collapsed) {
      row_style(row, -1);
      row_text(row, row.name);
      if (!row.times.empty())
        row_text(row, label(row.object + 0x320), true);
    }
  }
  if (!selected_name.empty() && std::none_of(rows.begin(), rows.end(), [](const auto &row) {
        return !row.collapsed && row.name == selected_name;
      }))
    highlight(nullptr);
  if (rows.size() != reported_rows) {
    reported_rows = rows.size();
    if (diagnostic)
      diagnostic("gap_menu", "Selectable rows: " + std::to_string(reported_rows));
  }
  if (rows.empty()) {
    menu_visible.store(false);
    return;
  }
  cursor = std::min(cursor, rows.size() - 1);
  if (rows[cursor].collapsed) {
    const auto first =
        std::find_if(rows.begin(), rows.end(), [](const auto &row) { return !row.collapsed; });
    if (first == rows.end()) {
      menu_visible.store(false);
      return;
    }
    cursor = static_cast<std::size_t>(first - rows.begin());
  }
  refresh_rows();
  const auto clip = rectangle(scroll);
  std::vector<Rect> clickable;
  for (const auto &row : rows) {
    if (row.collapsed)
      continue;
    auto rect = rectangle(row.object);
    rect.left = std::max(rect.left, clip.left);
    rect.top = std::max(rect.top, clip.top);
    rect.right = std::min(rect.right, clip.right);
    rect.bottom = std::min(rect.bottom, clip.bottom);
    if (rect.right > rect.left && rect.bottom > rect.top)
      clickable.push_back(rect);
  }
  {
    std::lock_guard<std::mutex> lock(mouse_mutex);
    mouse_rows = std::move(clickable);
  }
}

void draw(Address canvas) {
  if (menu_visible.load() || !live(canvas) || !project_fn || !line_fn)
    return;
  for (const auto &marker : markers) {
    if (marker.target || !valid(marker.object, marker.index) ||
        names->path(marker.object) != marker.path)
      continue;
    markers::cross(canvas, {marker.point.x, marker.point.y, marker.point.z}, {0.2f, 0.65f, 1, 1},
                   event, project_fn, line_fn);
  }
}

bool captures_key(WPARAM value) {
  return (value == VK_F8 && shortcut_enabled.load()) ||
         (menu_visible.load() &&
          (value == VK_UP || value == VK_DOWN || value == VK_RETURN || value == 'A'));
}

bool captures_mouse(int x, int y) {
  if (!menu_visible.load())
    return false;
  std::lock_guard<std::mutex> lock(mouse_mutex);
  return std::any_of(mouse_rows.begin(), mouse_rows.end(),
                     [x, y](const auto &rect) { return contains(rect, x, y); });
}

bool hover(int x, int y) {
  if (!menu_visible.load() || !valid(menu, menu_index))
    return false;
  Address clicked = 0;
  std::int32_t index = -1;
  {
    std::lock_guard<std::mutex> lock(mouse_mutex);
    for (const auto &rect : mouse_rows)
      if (contains(rect, x, y)) {
        clicked = rect.row;
        index = rect.index;
        break;
      }
  }
  if (!valid(clicked, index))
    return false;
  for (std::size_t i = 0; i < rows.size(); ++i)
    if (!rows[i].collapsed && rows[i].object == clicked && rows[i].index == index) {
      if (cursor != i) {
        cursor = i;
        refresh_rows();
        if (diagnostic)
          diagnostic("gap_selection", rows[i].name + " | mouse hover");
      }
      return true;
    }
  return false;
}

void mouse(int x, int y) {
  if (!hover(x, y))
    return;
  automatic = false;
  const auto gap = binding(rows[cursor].name);
  highlight(gap && in_logic(*gap, true) ? gap : nullptr);
}

void key(WPARAM value) {
  if (value == VK_F8 && shortcut_enabled.load()) {
    automatic = true;
    choose_next(true);
    if (diagnostic)
      diagnostic("gap_auto",
                 "Next target: " + (selected_name.empty() ? "none in logic" : selected_name));
    return;
  }
  if (!captures_key(value) || rows.empty() ||
      std::none_of(rows.begin(), rows.end(), [](const auto &row) { return !row.collapsed; }))
    return;
  if (value == VK_UP || value == VK_DOWN) {
    do {
      cursor = (cursor + rows.size() + (value == VK_UP ? rows.size() - 1 : 1)) % rows.size();
    } while (rows[cursor].collapsed);
    refresh_rows();
    if (diagnostic)
      diagnostic("gap_selection", rows[cursor].name);
    const auto wrapper = unreal::read<Address>(menu + 0x400),
               scroll = unreal::read<Address>(wrapper + 0x2c0);
    if (live(wrapper) && live(scroll)) {
      std::array<std::uint8_t, 16> parameters{};
      const auto row = rows[cursor].object;
      std::memcpy(parameters.data(), &row, sizeof row);
      parameters[8] = 1;
      parameters[9] = 2;
      event(reinterpret_cast<void *>(scroll), reinterpret_cast<void *>(scroll_fn),
            parameters.data());
    }
  } else if (value == 'A') {
    automatic = !automatic;
    if (diagnostic)
      diagnostic("gap_auto", automatic ? "Enabled" : "Disabled");
    if (automatic)
      choose_next();
  } else {
    automatic = false;
    const auto gap = binding(rows[cursor].name);
    highlight(gap && in_logic(*gap, true) && (*gap)["asset"].asString() != selected_asset
                  ? gap
                  : nullptr);
  }
}

WORD mask_pad(WORD buttons) {
  constexpr WORD relevant = 0x0001 | 0x0002 | 0x1000 | 0x8000;
  constexpr WORD shoulders = 0x0100 | 0x0200;
  const WORD held = static_cast<WORD>(pad_latch.load() & buttons);
  const WORD shortcut =
      shortcut_enabled.load() && (buttons & shoulders) == shoulders ? shoulders : 0;
  const WORD masked =
      static_cast<WORD>(held | shortcut | (menu_visible.load() ? buttons & relevant : 0));
  pad_latch.store(masked);
  return static_cast<WORD>(buttons & ~masked);
}

void pad(WORD pressed) {
  if (pressed & 0x0001)
    key(VK_UP);
  if (pressed & 0x0002)
    key(VK_DOWN);
  if (pressed & 0x1000)
    key(VK_RETURN);
  if (pressed & 0x8000)
    key('A');
}

void cancel_shortcut() {
  shortcut_down = false;
  shortcut_fired = false;
}

void shortcut(bool down, std::uint64_t now_ms) {
  if (!shortcut_enabled.load()) {
    cancel_shortcut();
    return;
  }
  if (down && !shortcut_down) {
    shortcut_down = true;
    shortcut_fired = false;
    shortcut_start = now_ms;
  }
  if (shortcut_down && !shortcut_fired && now_ms - shortcut_start >= 1500) {
    toggle_all();
    shortcut_fired = true;
  }
  if (!down && shortcut_down) {
    if (!shortcut_fired)
      key(VK_F8);
    cancel_shortcut();
  }
}

std::string caption() {
  if (all_highlights && shortcut_enabled.load())
    return "All gaps: " + std::to_string(all_targets.size()) +
           " | * active | Hold F8 / LB+RB 1.5s: off | Tap: auto";
  const auto target =
      selected_name.empty()
          ? (automatic ? "Auto gaps: no unchecked gaps in logic" : "Highlighted gap: none")
          : std::string(automatic ? "Auto gap: " : "Highlighted gap: ") + selected_name +
                (checked_preview ? " (checked)" : "");
  if (menu_visible.load())
    return target + " | auto " + (automatic ? "ON" : "OFF") +
           " | > browse, * active | Click / Enter: mark | A / Pad Y: auto";
  if (automatic && shortcut_enabled.load() && selected_name.empty())
    return target;
  return selected_name.empty() ? "" : target;
}
} // namespace thps12::gaps
