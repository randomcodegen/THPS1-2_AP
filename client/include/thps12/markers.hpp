#pragma once
#include <cmath>
#include <cstdint>
#include <initializer_list>

namespace thps12::markers {
struct Position {
  float x, y, z;
};

struct Color {
  float r, g, b, a;
};

using Event = void (*)(void *, void *, void *);

inline void cross(std::uintptr_t canvas, Position position, Color color, Event event,
                  std::uintptr_t project, std::uintptr_t draw_line) {
  struct Project {
    Position world, screen;
  } point{position, {}};

  struct Point {
    float x, y;
  };

  struct Line {
    Point from, to;
    float thickness;
    Color color;
  };

  static_assert(sizeof(Project) == 24 && sizeof(Line) == 36);
  if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
    return;
  event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(project), &point);
  if (!std::isfinite(point.screen.x) || !std::isfinite(point.screen.y) ||
      !std::isfinite(point.screen.z) || point.screen.z <= 0 || std::abs(point.screen.x) > 100000 ||
      std::abs(point.screen.y) > 100000)
    return;
  for (const float thickness : {5.f, 2.f})
    for (const bool vertical : {false, true}) {
      const float dx = vertical ? 0 : 10.f, dy = vertical ? 10.f : 0;
      Line line{{point.screen.x - dx, point.screen.y - dy},
                {point.screen.x + dx, point.screen.y + dy},
                thickness,
                thickness == 5.f ? Color{0, 0, 0, 1} : color};
      event(reinterpret_cast<void *>(canvas), reinterpret_cast<void *>(draw_line), &line);
    }
}
} // namespace thps12::markers
