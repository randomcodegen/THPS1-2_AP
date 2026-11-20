#pragma once
#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace thps12::console_text {
struct ConsoleLine {
  std::wstring text;
  std::vector<std::uint32_t> colors; // one color per UTF-16 code unit
  std::uint64_t popup_until = 0;
};

constexpr std::uint64_t kConsolePopupLifetimeMs = 3750; // 3 seconds, then a 750ms fade

inline int ConsolePopupAlpha(std::uint64_t until, std::uint64_t now) {
  if (now >= until)
    return 0;
  return static_cast<int>(255 * std::min<std::uint64_t>(750, until - now) / 750);
}

// Preserve colors through word wrapping linebreaks
inline std::vector<ConsoleLine>
WrapConsoleText(const ConsoleLine &message, float width = 86,
                const std::function<float(std::wstring_view)> &measure = {}) {
  if (message.text.empty())
    return {message};
  std::vector<ConsoleLine> lines;
  for (std::size_t offset = 0; offset < message.text.size();) {
    auto end = offset, space = std::wstring::npos;
    float used = 0;
    while (end < message.text.size() && message.text[end] != L'\n') {
      const auto c = message.text[end];
      const std::size_t units = c >= 0xD800 && c <= 0xDBFF && end + 1 < message.text.size() &&
                                        message.text[end + 1] >= 0xDC00 &&
                                        message.text[end + 1] <= 0xDFFF
                                    ? 2
                                    : 1;
      const auto glyph = std::wstring_view(message.text).substr(end, units);
      const float advance = measure ? measure(glyph) : static_cast<float>(units);
      if (used + advance > width && end > offset)
        break;
      if (c == L' ')
        space = end;
      used += advance;
      end += units;
    }
    if (end < message.text.size() && message.text[end] != L'\n' && message.text[end] != L' ' &&
        space != std::wstring::npos && space > offset)
      end = space;
    const auto count = end - offset;
    lines.push_back({message.text.substr(offset, count),
                     {message.colors.begin() + offset, message.colors.begin() + offset + count},
                     message.popup_until});
    offset += count;
    if (offset < message.text.size() &&
        (message.text[offset] == L'\n' || message.text[offset] == L' '))
      ++offset;
  }
  return lines;
}

class ConsolePopupQueue {
  std::deque<ConsoleLine> waiting_, visible_;

public:
  void Add(const ConsoleLine &line) {
    // flood protection
    if (waiting_.size() < 128)
      waiting_.push_back(line);
  }

  bool empty() const { return waiting_.empty() && visible_.empty(); }

  void Clear() {
    waiting_.clear();
    visible_.clear();
  }

  const std::deque<ConsoleLine> &
  Advance(std::uint64_t now, float width,
          const std::function<float(std::wstring_view)> &measure = {}) {
    while (!visible_.empty() && visible_.front().popup_until <= now)
      visible_.pop_front();
    while (visible_.size() < 4 && !waiting_.empty()) {
      auto rows = WrapConsoleText(waiting_.front(), width, measure);
      waiting_.pop_front();
      for (std::size_t i = rows.size(); i > 1; --i)
        waiting_.push_front(std::move(rows[i - 1]));
      rows.front().popup_until = now + kConsolePopupLifetimeMs;
      visible_.push_back(std::move(rows.front()));
    }
    return visible_;
  }
};

} // namespace thps12::console_text
