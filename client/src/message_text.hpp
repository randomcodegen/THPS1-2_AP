#pragma once
#include <algorithm>
#include <string_view>

namespace thps12 {
inline constexpr std::size_t message_text_limit = 4096;

inline std::string_view utf8_prefix(std::string_view text, std::size_t limit) {
  auto end = std::min(text.size(), limit);
  // back up to the start of a character if the cut falls inside it
  if (end < text.size())
    while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
      --end;
  return text.substr(0, end);
}
} // namespace thps12
