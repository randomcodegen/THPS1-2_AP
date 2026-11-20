#include "thps12/unreal.hpp"
#include <Unreal/Core/HAL/UnrealMemory.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <algorithm>
#include <cstring>
#include <set>
#include <windows.h>

namespace thps12::unreal {
namespace {
using namespace RC::Unreal;

UObject *object_at(std::uintptr_t address) {
  const auto index = object_index(address);
  if (!read<Address>(address) || !valid(address, index))
    return nullptr;
  // reflected fields and retired world objects are not necessarily live UObjects
  const auto item = FUObjectArray::IndexToObject(index);
  auto object = reinterpret_cast<UObject *>(address);
  return item && item->GetUObject() == object &&
                 !item->HasAnyFlags(static_cast<EInternalObjectFlags>(0x30200000))
             ? object
             : nullptr;
}

bool live(UObject *object) {
  return object_at(reinterpret_cast<std::uintptr_t>(object)) != nullptr;
}
} // namespace

std::string Names::object_name(std::uintptr_t address) const {
  if (!object_at(address))
    return {};
  const auto fname = read<std::uint64_t>(address + 0x18);
  return name(static_cast<std::uint32_t>(fname), static_cast<std::uint32_t>(fname >> 32));
}

std::uintptr_t Names::find(std::uintptr_t objects, const std::string &wanted) const {
  const auto matches = find_many(objects, {wanted});
  const auto found = matches.find(wanted);
  return found == matches.end() ? 0 : found->second;
}

std::map<std::string, std::uintptr_t>
Names::find_many(std::uintptr_t, const std::vector<std::string> &paths) const {
  std::map<std::string, std::uintptr_t> result;
  if (paths.empty() || paths.size() > 4096)
    return result;
  const auto less = [](const std::string &a, const std::string &b) {
    return _stricmp(a.c_str(), b.c_str()) < 0;
  };
  std::map<std::string, std::vector<std::string>, decltype(less)> wanted(less);
  std::set<std::string, decltype(less)> leaves(less);
  const std::set<std::string> requested(paths.begin(), paths.end());
  // FName paths are case-insensitive. retain each caller's spelling in the result
  for (const auto &value : requested) {
    wanted[value].push_back(value);
    leaves.insert(value.substr(value.find_last_of('.') + 1));
  }
  RC::Unreal::UObjectGlobals::ForEachUObject([&](UObject *object, int, int) {
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    if (live(object) && leaves.count(object_name(address))) {
      const auto full = path(address);
      if (const auto found = wanted.find(full); found != wanted.end())
        for (const auto &original : found->second)
          result.emplace(original, address);
    }
    return result.size() == requested.size() ? RC::LoopAction::Break : RC::LoopAction::Continue;
  });
  return result;
}

bool Names::is_a(std::uintptr_t address, const std::string &base_class) const {
  const auto object = object_at(address);
  auto cls = object ? object->GetClassPrivate() : nullptr;
  for (unsigned depth = 0; cls && depth < 32; ++depth) {
    if (!live(cls))
      return false;
    if ((pool_ ? object_name(reinterpret_cast<std::uintptr_t>(cls)) : utf8(cls->GetName())) ==
        base_class)
      return true;
    cls = static_cast<RC::Unreal::UClass *>(cls->GetSuperStruct());
  }
  return false;
}

bool set_widget_object(std::uintptr_t widget, const wchar_t *field, std::uintptr_t value,
                       std::uint32_t offset) {
  const Names names(0);
  if (!names.is_a(widget, "Widget") || !object_at(value))
    return false;
  auto object = object_at(widget);
  auto property = object->GetValuePtrByPropertyNameInChain<UObject *>(field);
  if (reinterpret_cast<std::uintptr_t>(property) != widget + offset)
    return false;
  *property = object_at(value);
  return *property != nullptr;
}

bool set_widget_bool(std::uintptr_t widget, const wchar_t *field, bool value,
                     std::uint32_t offset) {
  const Names names(0);
  if (!names.is_a(widget, "Widget"))
    return false;
  auto object = object_at(widget);
  auto property = CastField<FBoolProperty>(object->GetPropertyByNameInChain(field));
  if (!property || property->GetOffset_Internal() != static_cast<std::int32_t>(offset))
    return false;
  property->SetPropertyValueInContainer(object, value);
  return true;
}

bool set_reward_price(std::uintptr_t address, int value) {
  const Names names(0);
  auto object = object_at(address);
  if (!object || !names.is_a(address, "RewardData") || value < 0)
    return false;
  auto property = CastField<FIntProperty>(object->GetPropertyByNameInChain(L"Price"));
  if (!property || property->GetOffset_Internal() != 0x124)
    return false;
  property->SetPropertyValueInContainer(object, value);
  return true;
}

bool release_text_value(std::uintptr_t property, void *value) {
  const Names names(0);
  if (!value || !names.is_a(property, "TextProperty") || read<std::int32_t>(property + 0x34) != 24)
    return false;
  reinterpret_cast<RC::Unreal::FProperty *>(property)->DestroyValue(value);
  std::memset(value, 0, 24);
  return true;
}

void release_array_value(std::uintptr_t property, void *value) {
  reinterpret_cast<RC::Unreal::FProperty *>(property)->DestroyValue(value);
}

void *allocate_array_data(std::size_t size) {
  return RC::Unreal::FMemory::Malloc(size);
}

bool set_float_property(std::uintptr_t address, const wchar_t *field, float value,
                        std::uint32_t offset) {
  auto object = object_at(address);
  if (!object)
    return false;
  auto property = CastField<FFloatProperty>(object->GetPropertyByNameInChain(field));
  if (!property || property->GetOffset_Internal() != static_cast<std::int32_t>(offset))
    return false;
  property->SetPropertyValueInContainer(object, value);
  return true;
}

std::uintptr_t object_property(std::uintptr_t address, const wchar_t *field) {
  const auto object = object_at(address);
  const auto property =
      object ? CastField<FObjectProperty>(object->GetPropertyByNameInChain(field)) : nullptr;
  if (!property || property->GetElementSize() != sizeof(UObject *) || property->GetArrayDim() != 1)
    return 0;
  return read<std::uintptr_t>(address + property->GetOffset_Internal());
}

std::vector<std::uintptr_t> Names::children(std::uintptr_t, std::uintptr_t outer) const {
  std::vector<std::uintptr_t> result;
  if (!object_at(outer))
    return result;
  RC::Unreal::UObjectGlobals::ForEachUObject([&](UObject *object, int, int) {
    if (live(object) && reinterpret_cast<std::uintptr_t>(object->GetOuterPrivate()) == outer)
      result.push_back(reinterpret_cast<std::uintptr_t>(object));
    return result.size() > 4096 ? RC::LoopAction::Break : RC::LoopAction::Continue;
  });
  if (result.size() > 4096)
    return {}; // Map levels exceed 256 direct children
  return result;
}
} // namespace thps12::unreal
