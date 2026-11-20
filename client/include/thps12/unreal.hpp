#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace thps12 {
using Address = std::uintptr_t;
}

namespace thps12::unreal {
std::string utf8(std::wstring_view text);
std::wstring wide(std::string_view text);

std::int32_t object_index(Address object) noexcept;
bool valid(Address object, std::int32_t index) noexcept;
bool live(Address object) noexcept;
bool is_template(Address object) noexcept;

// reads are isolated behind SEH:
// unloading worlds/GC can invalidate observed objects.
bool copy(std::uintptr_t address, void *destination, std::size_t size) noexcept;
// writes are limited to vanilla output parameters
bool clear_bool_output(std::uintptr_t frame, std::uintptr_t function,
                       std::uint32_t offset) noexcept;
bool remove_activision_movie(std::uintptr_t array, void (*free_string)(void *)) noexcept;
bool set_widget_object(std::uintptr_t widget, const wchar_t *property, std::uintptr_t value,
                       std::uint32_t offset);
bool set_widget_bool(std::uintptr_t widget, const wchar_t *property, bool value,
                     std::uint32_t offset);
bool set_float_property(std::uintptr_t object, const wchar_t *property, float value,
                        std::uint32_t offset);
std::uintptr_t object_property(std::uintptr_t object, const wchar_t *property);
bool set_reward_price(std::uintptr_t reward, int price);
bool release_text_value(std::uintptr_t property, void *value);
void release_array_value(std::uintptr_t property, void *value);
void *allocate_array_data(std::size_t size);

template <class T> T read(std::uintptr_t address) noexcept {
  T value{};
  copy(address, &value, sizeof value);
  return value;
}

class Names {
public:
  explicit Names(std::uintptr_t pool) : pool_(pool) {}

  std::string name(std::uint32_t index, std::uint32_t number = 0) const;
  std::string object_name(std::uintptr_t object) const;
  std::string path(std::uintptr_t object) const;
  std::uintptr_t find(std::uintptr_t objects, const std::string &path) const;
  std::map<std::string, std::uintptr_t> find_many(std::uintptr_t objects,
                                                  const std::vector<std::string> &paths) const;
  bool is_a(std::uintptr_t object, const std::string &base_class) const;
  std::vector<std::uintptr_t> children(std::uintptr_t objects, std::uintptr_t outer) const;

private:
  std::uintptr_t pool_;
};
} // namespace thps12::unreal
