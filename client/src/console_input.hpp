#pragma once
#include "thps12/console.hpp"

namespace thps12::console::detail {
extern Diagnostic diagnostic;
extern bool keypad;
extern int keypad_index;
extern const std::wstring keypad_chars;
extern int scroll;

bool enabled();
bool is_open();
std::wstring input_prompt(std::size_t columns);
bool attach_window();
void poll_input(bool classic);
void message(const std::string &content, bool notify = false);
} // namespace thps12::console::detail
