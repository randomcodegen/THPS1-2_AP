#include "thps12/unreal.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <windows.h>

namespace thps12::unreal {
namespace {
constexpr auto object_flags_offset = 8;
constexpr auto object_index_offset = 12;
constexpr std::uint32_t retired_object_flags = 0x60018000;
constexpr std::uint32_t template_object_flags = 0x30;

bool has_live_flags(Address object) noexcept {
  std::uint32_t flags;
  return copy(object + object_flags_offset, &flags, sizeof flags) && !(flags & retired_object_flags);
}

bool zero_byte(std::uintptr_t address) noexcept {
  if (address < 0x10000 || address >= 0x800000000000)
    return false;
  __try {
    *reinterpret_cast<std::uint8_t *>(address) = 0;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
} // namespace

bool copy(std::uintptr_t address, void *destination, std::size_t size) noexcept {
  if (address < 0x10000 || address >= 0x800000000000 || !destination || !size ||
      size > 1024 * 1024 || address + size >= 0x800000000000)
    return false;
  __try {
    std::memcpy(destination, reinterpret_cast<const void *>(address), size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

std::int32_t object_index(Address object) noexcept {
  std::int32_t index;
  return copy(object + object_index_offset, &index, sizeof index) ? index : -1;
}

bool valid(Address object, std::int32_t index) noexcept {
  return index >= 0 && object_index(object) == index && has_live_flags(object);
}

bool live(Address object) noexcept {
  return object_index(object) >= 0 && has_live_flags(object);
}

bool is_template(Address object) noexcept {
  return (read<std::uint32_t>(object + object_flags_offset) & template_object_flags) != 0;
}

std::string utf8(std::wstring_view text) {
  if (text.empty() || text.size() > (std::numeric_limits<int>::max)())
    return {};
  const auto length = static_cast<int>(text.size());
  const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                                       nullptr, 0, nullptr, nullptr);
  if (!size)
    return {};
  std::string result(static_cast<std::size_t>(size), '\0');
  if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, result.data(), size,
                           nullptr, nullptr))
    return {};
  return result;
}

std::wstring wide(std::string_view text) {
  if (text.empty() || text.size() > (std::numeric_limits<int>::max)())
    return {};
  const auto length = static_cast<int>(text.size());
  const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
  if (!size)
    return {};
  std::wstring result(static_cast<std::size_t>(size), L'\0');
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), size))
    return {};
  return result;
}

std::string Names::name(std::uint32_t index, std::uint32_t number) const {
  const auto block = index >> 16;
  const auto current = read<std::uint32_t>(pool_ + 8);
  const auto cursor = read<std::uint32_t>(pool_ + 12);
  if (current >= 8192 || block > current || cursor > 0x20000)
    return {};
  const auto offset = (index & 0xffff) * 2;
  const auto pointer = read<std::uintptr_t>(pool_ + 0x10 + block * 8);
  const auto limit = block == current ? cursor : 0x20000;
  if (!pointer || offset + 2 > limit)
    return {};
  const auto header = read<std::uint16_t>(pointer + offset);
  const auto length = header >> 6;
  const bool wide = (header & 1) != 0;
  if (length <= 0 || length > 1023 || offset + 2 + length * (wide ? 2 : 1) > limit)
    return {};
  if (!wide) {
    std::string text(static_cast<std::size_t>(length), '\0');
    if (!copy(pointer + offset + 2, text.data(), text.size()))
      return {};
    return text + (number ? "_" + std::to_string(number - 1) : "");
  }
  std::wstring text(static_cast<std::size_t>(length), L'\0');
  if (!copy(pointer + offset + 2, text.data(), text.size() * sizeof(wchar_t)))
    return {};
  auto result = utf8(text);
  if (!result.empty() && number)
    result += "_" + std::to_string(number - 1);
  return result;
}

std::string Names::path(std::uintptr_t object) const {
  std::vector<std::uintptr_t> seen;
  std::string result;
  while (object && seen.size() < 32) {
    for (const auto previous : seen)
      if (previous == object)
        return {};
    seen.push_back(object);
    const auto part = object_name(object);
    if (part.empty())
      return {};
    result = part + (result.empty() ? "" : "." + result);
    std::uintptr_t outer = 0;
    if (!copy(object + 0x20, &outer, sizeof outer))
      return {};
    object = outer;
  }
  return object ? std::string{} : result;
}

bool clear_bool_output(std::uintptr_t frame, std::uintptr_t function,
                       std::uint32_t offset) noexcept {
  if (read<std::uintptr_t>(frame + 0x10) != function ||
      offset >= read<std::uint16_t>(function + 0x9e))
    return false;
  const auto locals = read<std::uintptr_t>(frame + 0x28);
  if (!locals)
    return false;
  auto out = read<std::uintptr_t>(frame + 0x70);
  std::array<std::uintptr_t, 32> seen{};
  std::array<std::uintptr_t, 33> outputs{};
  outputs[0] = locals + offset;
  std::size_t output_count = 1;
  std::size_t count = 0;
  while (out) {
    if (count == seen.size() ||
        std::find(seen.begin(), seen.begin() + count, out) != seen.begin() + count)
      return false;
    seen[count++] = out;

    struct Out {
      std::uintptr_t property, address, next;
    } record{};

    if (!copy(out, &record, sizeof record))
      return false;
    const auto property = record.property;
    if (property && read<std::uintptr_t>(property + 0x20) == function &&
        read<std::uint32_t>(property + 0x44) == offset) {
      if (read<std::int32_t>(property + 0x34) != 1 ||
          read<std::uint32_t>(property + 0x70) != 0xff010001 ||
          !(read<std::uint64_t>(property + 0x38) & 0x100) || !record.address)
        return false;
      outputs[output_count++] = record.address;
    }
    out = record.next;
  }
  // validate the complete chain before changing any output
  for (std::size_t i = 0; i < output_count; ++i) {
    std::uint8_t value = 0;
    if (!copy(outputs[i], &value, sizeof value))
      return false;
  }
  for (std::size_t i = 0; i < output_count; ++i)
    if (!zero_byte(outputs[i]))
      return false;
  return true;
}

bool remove_activision_movie(std::uintptr_t array, void (*free_string)(void *)) noexcept {
  struct String {
    std::uintptr_t data;
    std::int32_t length, capacity;
  };

  String header{};
  if (!free_string || !copy(array, &header, sizeof header) || header.length <= 0 ||
      header.length > header.capacity || header.capacity > 32)
    return false;
  std::array<String, 32> strings{};
  if (!copy(header.data, strings.data(), static_cast<std::size_t>(header.length) * sizeof(String)))
    return false;
  constexpr wchar_t movie[] = L"ATVI_logo_1080p_30fps";
  std::array<bool, 32> remove{};
  int count = 0;
  for (int i = 0; i < header.length; ++i) {
    const auto &string = strings[i];
    if (string.length < 0 || string.length > string.capacity || string.capacity > 1024)
      return false;
    if (!string.length)
      continue;
    std::array<wchar_t, 1024> text{};
    if (!copy(string.data, text.data(),
              static_cast<std::size_t>(string.length) * sizeof(wchar_t)) ||
        text[string.length - 1])
      return false;
    if (string.length == static_cast<int>(std::size(movie)) &&
        !std::memcmp(text.data(), movie, sizeof movie)) {
      remove[i] = true;
      ++count;
    }
  }
  if (!count)
    return false;
  std::array<String, 32> filtered{};
  int kept = 0;
  for (int i = 0; i < header.length; ++i)
    if (!remove[i])
      filtered[kept++] = strings[i];
  // the engine owns this output array.
  // retain allocation and free removed strings with its allocator
  __try {
    std::memcpy(reinterpret_cast<void *>(header.data), filtered.data(),
                static_cast<std::size_t>(header.length) * sizeof(String));
    *reinterpret_cast<std::int32_t *>(array + 8) = kept;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
  for (int i = 0; i < header.length; ++i)
    if (remove[i])
      free_string(reinterpret_cast<void *>(strings[i].data));
  return true;
}
} // namespace thps12::unreal
